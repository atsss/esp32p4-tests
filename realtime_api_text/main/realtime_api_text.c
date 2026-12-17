/*
 * Talk to the OpenAI Realtime API over a WebSocket using text only.
 *
 * Flow:
 *   connect -> server sends session.created
 *   -> we send session.update (text output only)
 *   -> server sends session.updated
 *   -> we send conversation.item.create (a user message) and response.create
 *   -> server streams response.output_text.delta ... response.done
 *
 * The WebSocket task only parses incoming events and posts small codes to a
 * queue; this app_main task does all the sending.
 *
 * Wi-Fi: on-board ESP32-C6 via esp_hosted / esp_wifi_remote (see wifi_connect).
 * Wi-Fi credentials come from the git-ignored main/wifi_credentials.h.
 *
 * The OpenAI API key is NOT built into the firmware. It is read at run time from
 * the read-only "creds" NVS partition, which tools/provision.sh writes per
 * device. For convenience during development, an optional git-ignored
 * main/openai_credentials.h is used as a fallback when the partition has no key.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_websocket_client.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#error "Missing main/wifi_credentials.h: copy wifi_credentials.h.example and fill it in"
#endif

/* Optional development fallback; see the note at the top of this file. */
#if __has_include("openai_credentials.h")
#include "openai_credentials.h"
#endif

static const char *TAG = "REALTIME_TEXT";

/* Model names change over time; check the OpenAI docs if the server rejects this one. */
#define REALTIME_MODEL     "gpt-realtime-2.1"
#define REALTIME_URI       "wss://api.openai.com/v1/realtime?model=" REALTIME_MODEL
#define CREDS_PARTITION    "creds"
#define CREDS_NAMESPACE    "device"
#define CREDS_KEY_NAME     "openai_key"
#define API_KEY_MAX_LEN    256
#define USER_PROMPT        "Say hello to the ESP32-P4 board in one short sentence."
#define INSTRUCTIONS       "You are a friendly voice assistant running on a small microcontroller. Keep answers short."

#define MAX_EVENT_BYTES    (48 * 1024)   /* larger events are dropped */
#define MAX_RETRY          5
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

/* -------------------------------------------------------------- API key */

static char s_api_key[API_KEY_MAX_LEN];
static char s_auth_header[API_KEY_MAX_LEN + 32];

/* True if the string looks like a real key and not the template placeholder. */
static bool key_is_usable(const char *key)
{
    return key && strlen(key) >= 10 && strncmp(key, "sk-REPLACE", 10) != 0;
}

/* Load the API key into s_api_key. Returns the source name, or NULL if none. */
static const char *load_api_key(void)
{
    esp_err_t err = nvs_flash_init_partition(CREDS_PARTITION);
    if (err == ESP_OK) {
        nvs_handle_t h;
        err = nvs_open_from_partition(CREDS_PARTITION, CREDS_NAMESPACE, NVS_READONLY, &h);
        if (err == ESP_OK) {
            size_t len = sizeof(s_api_key);
            err = nvs_get_str(h, CREDS_KEY_NAME, s_api_key, &len);
            nvs_close(h);
            if (err == ESP_OK && key_is_usable(s_api_key)) {
                return "\"" CREDS_PARTITION "\" partition";
            }
        }
    }
    ESP_LOGW(TAG, "No API key in the \"" CREDS_PARTITION "\" partition (%s)", esp_err_to_name(err));

#ifdef OPENAI_API_KEY
    if (key_is_usable(OPENAI_API_KEY)) {
        strlcpy(s_api_key, OPENAI_API_KEY, sizeof(s_api_key));
        return "openai_credentials.h (development fallback)";
    }
#endif
    s_api_key[0] = '\0';
    return NULL;
}

/* ---------------------------------------------------------------- Wi-Fi */

static EventGroupHandle_t s_wifi_events;
static int s_retries;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d)", d->reason);
        if (s_retries < MAX_RETRY) {
            s_retries++;
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&e->ip_info.ip));
        s_retries = 0;
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static bool wifi_connect(void)
{
    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL, NULL));

    wifi_config_t wifi_cfg = { 0 };
    strlcpy((char *)wifi_cfg.sta.ssid, WIFI_SSID, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, WIFI_PASSWORD, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_LOGI(TAG, "Connecting to SSID \"%s\" ...", WIFI_SSID);
    ESP_ERROR_CHECK(esp_wifi_start());

    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, portMAX_DELAY);
    return bits & WIFI_CONNECTED_BIT;
}

/* -------------------------------------------------------- Realtime events */

typedef enum {
    EV_CONNECTED,
    EV_DISCONNECTED,
    EV_SESSION_CREATED,
    EV_SESSION_UPDATED,
    EV_RESPONSE_DONE,
    EV_ERROR,
} app_event_t;

static QueueHandle_t s_queue;

static void post(app_event_t ev)
{
    xQueueSend(s_queue, &ev, 0);
}

/* Handle one complete JSON event from the server. */
static void handle_server_event(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        ESP_LOGW(TAG, "Could not parse server event");
        return;
    }
    const cJSON *type_item = cJSON_GetObjectItemCaseSensitive(root, "type");
    const char *type = cJSON_IsString(type_item) ? type_item->valuestring : "";

    if (strcmp(type, "session.created") == 0) {
        ESP_LOGI(TAG, "<- session.created");
        post(EV_SESSION_CREATED);
    } else if (strcmp(type, "session.updated") == 0) {
        ESP_LOGI(TAG, "<- session.updated");
        post(EV_SESSION_UPDATED);
    } else if (strcmp(type, "response.output_text.delta") == 0) {
        const cJSON *delta = cJSON_GetObjectItemCaseSensitive(root, "delta");
        if (cJSON_IsString(delta)) {
            printf("%s", delta->valuestring);   /* stream the reply as it arrives */
            fflush(stdout);
        }
    } else if (strcmp(type, "response.output_text.done") == 0) {
        printf("\n");
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "text");
        if (cJSON_IsString(text)) {
            ESP_LOGI(TAG, "<- full reply: %s", text->valuestring);
        }
    } else if (strcmp(type, "response.done") == 0) {
        const cJSON *resp = cJSON_GetObjectItemCaseSensitive(root, "response");
        const cJSON *status = resp ? cJSON_GetObjectItemCaseSensitive(resp, "status") : NULL;
        ESP_LOGI(TAG, "<- response.done (status: %s)",
                 cJSON_IsString(status) ? status->valuestring : "?");
        post(EV_RESPONSE_DONE);
    } else if (strcmp(type, "error") == 0) {
        const cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
        const cJSON *msg = err ? cJSON_GetObjectItemCaseSensitive(err, "message") : NULL;
        const cJSON *code = err ? cJSON_GetObjectItemCaseSensitive(err, "code") : NULL;
        ESP_LOGE(TAG, "<- error: %s (code: %s)",
                 cJSON_IsString(msg) ? msg->valuestring : "?",
                 cJSON_IsString(code) ? code->valuestring : "?");
        post(EV_ERROR);
    } else {
        ESP_LOGI(TAG, "<- %s", type);   /* everything else: just log the name */
    }
    cJSON_Delete(root);
}

/* Large events arrive in fragments; collect them until the message is complete. */
static char *s_msg;
static int s_msg_len;

static void ws_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    esp_websocket_event_data_t *ev = event_data;

    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "WebSocket connected");
        post(EV_CONNECTED);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "WebSocket disconnected");
        post(EV_DISCONNECTED);
        break;
    case WEBSOCKET_EVENT_DATA:
        if (ev->op_code != 0x1) {   /* only text frames carry JSON events */
            break;
        }
        if (ev->payload_len > MAX_EVENT_BYTES) {
            if (ev->payload_offset == 0) {
                ESP_LOGW(TAG, "Dropping %d byte event (limit %d)", ev->payload_len, MAX_EVENT_BYTES);
            }
            break;
        }
        if (ev->payload_offset == 0) {
            free(s_msg);
            s_msg = malloc(ev->payload_len + 1);
            s_msg_len = 0;
        }
        if (!s_msg || ev->payload_offset != s_msg_len) {
            break;   /* out of memory or a missed fragment */
        }
        memcpy(s_msg + s_msg_len, ev->data_ptr, ev->data_len);
        s_msg_len += ev->data_len;
        if (s_msg_len == ev->payload_len) {
            s_msg[s_msg_len] = '\0';
            handle_server_event(s_msg);
            free(s_msg);
            s_msg = NULL;
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGE(TAG, "WebSocket error (see the lines above for the cause)");
        break;
    default:
        break;
    }
}

static void send_json(esp_websocket_client_handle_t client, cJSON *obj, const char *label)
{
    char *s = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!s) {
        return;
    }
    ESP_LOGI(TAG, "-> %s", label);
    esp_websocket_client_send_text(client, s, strlen(s), pdMS_TO_TICKS(5000));
    free(s);
}

static void send_session_update(esp_websocket_client_handle_t client)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "session.update");
    cJSON *session = cJSON_AddObjectToObject(root, "session");
    cJSON_AddStringToObject(session, "type", "realtime");
    cJSON *modalities = cJSON_AddArrayToObject(session, "output_modalities");
    cJSON_AddItemToArray(modalities, cJSON_CreateString("text"));
    cJSON_AddStringToObject(session, "instructions", INSTRUCTIONS);
    send_json(client, root, "session.update (text output only)");
}

static void send_user_message(esp_websocket_client_handle_t client, const char *text)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "conversation.item.create");
    cJSON *item = cJSON_AddObjectToObject(root, "item");
    cJSON_AddStringToObject(item, "type", "message");
    cJSON_AddStringToObject(item, "role", "user");
    cJSON *content = cJSON_AddArrayToObject(item, "content");
    cJSON *part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "type", "input_text");
    cJSON_AddStringToObject(part, "text", text);
    cJSON_AddItemToArray(content, part);
    ESP_LOGI(TAG, "user says: %s", text);
    send_json(client, root, "conversation.item.create");

    root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "response.create");
    cJSON *response = cJSON_AddObjectToObject(root, "response");
    cJSON *modalities = cJSON_AddArrayToObject(response, "output_modalities");
    cJSON_AddItemToArray(modalities, cJSON_CreateString("text"));
    send_json(client, root, "response.create");
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    const char *key_source = load_api_key();
    if (!key_source) {
        ESP_LOGE(TAG, "No API key. Provision one with tools/provision.sh (see the README).");
        return;
    }
    /* Log the source and only the last 4 characters, enough to tell keys apart. */
    size_t key_len = strlen(s_api_key);
    ESP_LOGI(TAG, "API key loaded from %s (%u chars, ends with ...%s)", key_source,
             (unsigned)key_len, s_api_key + key_len - 4);

    if (!wifi_connect()) {
        ESP_LOGE(TAG, "Failed to connect to Wi-Fi SSID \"%s\"", WIFI_SSID);
        return;
    }

    s_queue = xQueueCreate(16, sizeof(app_event_t));
    assert(s_queue);

    snprintf(s_auth_header, sizeof(s_auth_header), "Authorization: Bearer %s\r\n", s_api_key);
    esp_websocket_client_config_t ws_cfg = {
        .uri = REALTIME_URI,
        .headers = s_auth_header,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .reconnect_timeout_ms = 3000,
        .network_timeout_ms = 10000,
        .ping_interval_sec = 20,
    };
    esp_websocket_client_handle_t client = esp_websocket_client_init(&ws_cfg);
    assert(client);
    /* The client keeps its own copy of the headers, so wipe ours. */
    memset(s_auth_header, 0, sizeof(s_auth_header));
    memset(s_api_key, 0, sizeof(s_api_key));
    ESP_ERROR_CHECK(esp_websocket_register_events(client, WEBSOCKET_EVENT_ANY, ws_event, NULL));
    ESP_LOGI(TAG, "Connecting to %s", REALTIME_URI);
    ESP_ERROR_CHECK(esp_websocket_client_start(client));

    bool answered = false;
    while (true) {
        app_event_t ev;
        xQueueReceive(s_queue, &ev, portMAX_DELAY);
        switch (ev) {
        case EV_SESSION_CREATED:
            send_session_update(client);
            break;
        case EV_SESSION_UPDATED:
            if (!answered) {
                send_user_message(client, USER_PROMPT);
            }
            break;
        case EV_RESPONSE_DONE:
            answered = true;
            ESP_LOGI(TAG, "Done. The connection stays open; reset the board to run again.");
            break;
        case EV_ERROR:
            ESP_LOGE(TAG, "The server reported an error (see above)");
            break;
        case EV_CONNECTED:
        case EV_DISCONNECTED:
            break;
        }
    }
}
