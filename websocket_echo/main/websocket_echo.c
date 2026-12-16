/*
 * Connect to Wi-Fi, open a TLS WebSocket to a public echo server, send
 * messages and log what comes back, with the round-trip time.
 *
 * Wi-Fi comes from the on-board ESP32-C6 through esp_hosted / esp_wifi_remote
 * (same as the wifi_connect project). Credentials come from
 * main/wifi_credentials.h, which is not committed.
 *
 * The server URI below is the only server-specific setting. Anything that
 * echoes WebSocket frames works.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#error "Missing main/wifi_credentials.h: copy wifi_credentials.h.example and fill it in"
#endif

static const char *TAG = "WS_ECHO";

#define WS_URI             "wss://echo.websocket.org"
#define SEND_INTERVAL_MS   3000
#define BINARY_EVERY_N     4      /* every Nth message is a binary frame */
#define MAX_RETRY          5
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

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

/* ------------------------------------------------------------ WebSocket */

static volatile int64_t s_sent_at_us;   /* time the last message was sent */

static void ws_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    esp_websocket_event_data_t *ev = event_data;

    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "WebSocket connected to %s", WS_URI);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "WebSocket disconnected (the client will reconnect automatically)");
        break;
    case WEBSOCKET_EVENT_DATA:
        /* op_code: 0x1 text, 0x2 binary, 0x8 close, 0x9 ping, 0xA pong */
        if (ev->op_code == 0x1 || ev->op_code == 0x2) {
            /* Large messages can arrive in several events; only handle the
             * first fragment here since this demo's messages are tiny. */
            if (ev->payload_offset == 0) {
                if (ev->op_code == 0x1) {
                    long rtt_ms = (long)((esp_timer_get_time() - s_sent_at_us) / 1000);
                    ESP_LOGI(TAG, "<- text   (%d bytes): %.*s  [~%ld ms since last send]",
                             ev->data_len, ev->data_len, (char *)ev->data_ptr, rtt_ms);
                } else {
                    ESP_LOGI(TAG, "<- binary (%d bytes)", ev->data_len);
                    ESP_LOG_BUFFER_HEX(TAG, ev->data_ptr, ev->data_len);
                }
            }
        } else if (ev->op_code == 0x8) {
            ESP_LOGI(TAG, "<- close frame");
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGE(TAG, "WebSocket error");
        break;
    default:
        break;
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    if (!wifi_connect()) {
        ESP_LOGE(TAG, "Failed to connect to Wi-Fi SSID \"%s\"", WIFI_SSID);
        return;
    }

    esp_websocket_client_config_t ws_cfg = {
        .uri = WS_URI,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .reconnect_timeout_ms = 3000,
        .network_timeout_ms = 10000,
        .ping_interval_sec = 10,
    };
    esp_websocket_client_handle_t client = esp_websocket_client_init(&ws_cfg);
    assert(client);
    ESP_ERROR_CHECK(esp_websocket_register_events(client, WEBSOCKET_EVENT_ANY, ws_event, NULL));
    ESP_ERROR_CHECK(esp_websocket_client_start(client));

    int seq = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(SEND_INTERVAL_MS));
        if (!esp_websocket_client_is_connected(client)) {
            ESP_LOGW(TAG, "Not connected yet, waiting...");
            continue;
        }
        seq++;
        s_sent_at_us = esp_timer_get_time();

        if (seq % BINARY_EVERY_N == 0) {
            const uint8_t bin[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01, 0x02, 0x03 };
            ESP_LOGI(TAG, "-> binary (%d bytes)", (int)sizeof(bin));
            esp_websocket_client_send_bin(client, (const char *)bin, sizeof(bin), pdMS_TO_TICKS(5000));
        } else {
            char msg[48];
            int len = snprintf(msg, sizeof(msg), "hello from esp32-p4 #%d", seq);
            ESP_LOGI(TAG, "-> text   (%d bytes): %s", len, msg);
            esp_websocket_client_send_text(client, msg, len, pdMS_TO_TICKS(5000));
        }
    }
}
