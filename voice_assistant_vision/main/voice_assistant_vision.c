/*
 * Voice assistant with vision for the ESP32-P4-Function-EV-Board.
 *
 *   say "Hi, ESP"  ->  the camera takes a picture  ->  ask about it  ->  the OpenAI
 *   Realtime API answers out loud ("What can you see now?")
 *
 * voice_assistant plus the camera: the wake word starts a turn and the picture is taken at
 * that moment, so the questions are about what the camera sees when you call it. Everything
 * from the earlier steps in one program:
 *   - wake word detection + noise suppression + acoustic echo cancellation (esp-sr AFE)
 *   - a spoken conversation with the OpenAI Realtime API over a WebSocket
 *   - resampling between the AFE's 16 kHz and the API's 24 kHz
 *   - a camera picture (SC2336 -> PPA scale -> hardware JPEG) sent as an input_image
 *
 * Audio path (16 kHz everywhere on the board, 24 kHz only on the network):
 *
 *   mic + echo reference --> AFE (AEC, NS, AGC, wake word) --> upload task
 *        (ES8311, stereo)          wake word -> state machine      16k -> 24k, base64,
 *                                                                  input_audio_buffer.append
 *   speaker <-- playback task <-- ring buffer <-- 24k -> 16k <-- response.output_audio.delta
 *
 * Echo cancellation: the ES8311 can loop what it is playing back into the right
 * slot of its microphone stream (ADC left + DAC right; esp_codec_dev enables this).
 * The codec is therefore read as stereo, left = microphone, right = exact copy of
 * the speaker signal, time-aligned. esp-sr's AEC takes that as its reference
 * ("MR" input format), so the board can hear you while it talks (barge-in) and
 * does not trigger its own wake word.
 *
 * State machine (the logic is in vision_turn.c, covered by host unit tests):
 *   IDLE      only the wake word engine listens; nothing is sent to OpenAI; the camera is off.
 *   LISTENING after the wake word: beep, the camera starts streaming and the cleaned
 *             microphone audio is streamed to OpenAI. The conversation goes on (follow-up
 *             questions need no wake word) until IDLE_TIMEOUT_MS pass without activity.
 *
 * A fresh picture is taken for EVERY question. The server does not answer by itself
 * (create_response is off); when it reports that you stopped speaking, the app takes the
 * newest camera frame (the stream keeps one ready, so this takes a few tens of milliseconds),
 * deletes the previous picture from the conversation, uploads the new one as an input_image
 * and only then sends response.create. So the answer is about what the camera sees when you
 * finish asking, and the session only ever holds the latest picture.
 *
 * The camera and the audio codec share the I2C bus on GPIO7/GPIO8: the bus is created once
 * for the codec and the same handle is given to the camera. The camera only streams while a
 * conversation is open.
 *
 * Credentials: Wi-Fi from the git-ignored main/wifi_credentials.h; the OpenAI API key
 * from the read-only "creds" NVS partition (tools/provision.sh), with an optional
 * git-ignored main/openai_credentials.h as a development fallback.
 * Codec pins follow the ESP-IDF i2s_es8311 example.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_afe_config.h"
#include "esp_netif_sntp.h"
#include "esp_afe_sr_models.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "esp_wifi.h"
#include "esp_wn_models.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "model_path.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "resample.h"

#include "camera.h"
#include "image_message.h"
#include "picture.h"
#include "sd_log.h"
#include "turn_record.h"
#include "vision_turn.h"

#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#error "Missing main/wifi_credentials.h: copy wifi_credentials.h.example and fill it in"
#endif

/* Optional development fallback for the API key. */
#if __has_include("openai_credentials.h")
#include "openai_credentials.h"
#endif

static const char *TAG = "VISION";

/* ------------------------------------------------------------ Settings */

/* Model names change over time; check the OpenAI docs if the server rejects this one. */
#define REALTIME_MODEL     "gpt-realtime-2.1"
#define REALTIME_URI       "wss://api.openai.com/v1/realtime?model=" REALTIME_MODEL
#define VOICE              "marin"
#define INSTRUCTIONS       "You are a friendly voice assistant running on a small microcontroller with a camera. " \
                           "With every spoken question the user asks, you also receive the current camera picture. " \
                           "Use the picture only when the question is about what is in front of the camera: for " \
                           "example 'what is that?', 'what can you see?', 'what is this?' or 'what is in front of " \
                           "the door?'. In that case answer from the most recent picture. For every other question " \
                           "or request, such as the weather, facts, translation, or practising a language, ignore " \
                           "the picture completely and do not mention it or the camera. " \
                           "Speak English and keep every answer to one or two short sentences."
/* Used for one response when the camera failed, so the model does not describe an old picture. */
#define NO_PICTURE_INSTRUCTIONS INSTRUCTIONS \
                           " The camera could not take a picture for this question. Tell the user briefly that you " \
                           "cannot see right now, and do not describe any earlier picture."

#define TRANSCRIBE_MODEL   "gpt-4o-mini-transcribe"   /* writes the question text into the SD card history */
#define FULL_DUPLEX        1       /* 1: keep listening while the reply plays (needs the echo cancellation) */
#define WAKE_BEEP          1       /* 1: play a short beep when the wake word is heard */
#define WAKE_BEEP_MS       300     /* microphone audio is not uploaded for this long after the wake word (the beep) */
#define IDLE_TIMEOUT_MS    8000    /* back to IDLE after this long without any activity */
#define CONVERSATION_LIMIT_S 180   /* hard cap on one wake-to-IDLE period, to limit the API bill */

/* Picture sent to the API (see the realtime_api_image README for the size comparison). */
#define IMAGE_SCALE_N      12      /* PPA scale in 1/16 steps: 16 = 1280x720, 12 = 960x528, 8 = 640x352 */
#define IMAGE_QUALITY      80
#define CAMERA_WARMUP_MS   1000    /* after the camera starts, wait this long before the first picture (auto exposure) */
#define SEND_TIMEOUT_MS    15000   /* WebSocket write timeout for the picture message */
#define MIC_HOLDOFF_MS     600     /* half-duplex only: keep the mic muted after playback ends */

/* AFE (esp-sr). HIGH_PERF gives the strongest echo cancellation; LOW_COST uses less CPU. */
#define AFE_USE_TYPE       AFE_TYPE_SR
#define AFE_USE_MODE       AFE_MODE_HIGH_PERF

/* 1: do not connect; play a noise burst and report how much echo the AEC removes. */
#define AEC_SELFTEST       0
#define WIFI_LOG_PERIOD_S  30      /* log the Wi-Fi signal strength this often (0 = only on WebSocket events) */
#define AEC_STATS          1       /* log echo statistics once a second while the speaker is playing */

#define SAMPLE_RATE        16000   /* board side */
#define API_RATE           24000   /* OpenAI side */
#define MIC_GAIN_DB        36      /* ES8311 analog mic gain: 0-42 dB in 6 dB steps */
#define SPEAKER_VOLUME     70      /* 0-100 */

#define PLAY_RING_BYTES    (SAMPLE_RATE * 2 * 20)                  /* 20 s of 16 kHz audio, in PSRAM */
#define PLAY_PREBUFFER     (SAMPLE_RATE * 2 * 200 / 1000)          /* 200 ms before playback starts */
#define PLAY_CHUNK_SAMPLES 320                                     /* 20 ms */
#define UP_BLOCK_SAMPLES   1600                                    /* 100 ms of 16 kHz audio per upload */
#define MAX_EVENT_BYTES    (256 * 1024)                            /* larger events are dropped */

#define CREDS_PARTITION    "creds"
#define CREDS_NAMESPACE    "device"
#define CREDS_KEY_NAME     "openai_key"
#define API_KEY_MAX_LEN    256

#define MCLK_MULTIPLE      256
#define I2C_PORT           I2C_NUM_0
#define I2C_SDA_IO         7
#define I2C_SCL_IO         8
#define I2S_MCLK_IO        13
#define I2S_BCLK_IO        12
#define I2S_WS_IO          10
#define I2S_DOUT_IO        9
#define I2S_DIN_IO         11
#define PA_CTRL_IO         53

#define MAX_RETRY          5
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

/* ------------------------------------------------------------- API key */

static char s_api_key[API_KEY_MAX_LEN];
static char s_auth_header[API_KEY_MAX_LEN + 32];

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

/* --------------------------------------------------------------- Wi-Fi */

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
    /* Power save adds latency to incoming packets; audio streaming wants them promptly. */
    esp_wifi_set_ps(WIFI_PS_NONE);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, portMAX_DELAY);
    return bits & WIFI_CONNECTED_BIT;
}

/* --------------------------------------------------------------- Codec */

static i2s_chan_handle_t tx_handle;
static i2s_chan_handle_t rx_handle;
static esp_codec_dev_handle_t s_codec;
static i2c_master_bus_handle_t s_i2c_bus;   /* shared with the camera (SCCB) */

static void audio_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_handle, &rx_handle));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_MCLK_IO,
            .bclk = I2S_BCLK_IO,
            .ws = I2S_WS_IO,
            .dout = I2S_DOUT_IO,
            .din = I2S_DIN_IO,
        },
    };
    std_cfg.clk_cfg.mclk_multiple = MCLK_MULTIPLE;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_handle, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx_handle, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_handle));
    ESP_ERROR_CHECK(i2s_channel_enable(rx_handle));

    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA_IO,
        .scl_io_num = I2C_SCL_IO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_cfg, &s_i2c_bus));

    audio_codec_i2c_cfg_t ctrl_cfg = {
        .port = I2C_PORT,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = s_i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&ctrl_cfg);
    assert(ctrl_if);

    audio_codec_i2s_cfg_t data_cfg = {
        .port = I2S_NUM_0,
        .rx_handle = rx_handle,
        .tx_handle = tx_handle,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&data_cfg);
    assert(data_if);

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    assert(gpio_if);

    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .master_mode = false,
        .use_mclk = true,
        .pa_pin = PA_CTRL_IO,
        .pa_reverted = false,
        .no_dac_ref = false,   /* keep the DAC loopback: right slot of the mic stream = speaker signal */
        .hw_gain = {
            .pa_voltage = 5.0,
            .codec_dac_voltage = 3.3,
        },
        .mclk_div = MCLK_MULTIPLE,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    assert(codec_if);

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec = esp_codec_dev_new(&dev_cfg);
    assert(s_codec);

    /* Stereo: capture = [mic, echo reference], playback = the same sample on both slots. */
    esp_codec_dev_sample_info_t sample = {
        .bits_per_sample = 16,
        .channel = 2,
        .channel_mask = 0x03,
        .sample_rate = SAMPLE_RATE,
    };
    ESP_ERROR_CHECK(esp_codec_dev_open(s_codec, &sample) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(s_codec, SPEAKER_VOLUME) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_in_gain(s_codec, MIC_GAIN_DB) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
}

/* --------------------------------------------------------------- State */

static esp_websocket_client_handle_t s_client;
static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t *s_afe_data;

static StreamBufferHandle_t s_play_buf;        /* 16 kHz mono PCM waiting to be played */
static StreamBufferHandle_t s_up_buf;          /* 16 kHz mono PCM from the AFE, waiting to be uploaded */

/* Turn logic (vision_turn.c). Several tasks use it, so every call is inside the critical section. */
static vt_t s_vt;
static portMUX_TYPE s_vt_mux = portMUX_INITIALIZER_UNLOCKED;

/* History of the conversation (question, answer, picture), written to the SD card. */
static tr_t s_tr;
static SemaphoreHandle_t s_tr_lock;
static char s_stop_item_id[TR_ID_MAX];   /* item id of the question that just ended */
#define TR_LOCK()   xSemaphoreTake(s_tr_lock, portMAX_DELAY)
#define TR_UNLOCK() xSemaphoreGive(s_tr_lock)
static volatile bool s_playing;                /* the playback task is outputting audio */
static volatile bool s_responding;             /* the server is generating a response */
static volatile bool s_response_done = true;   /* all audio of the current response has arrived */
static volatile bool s_user_speaking;          /* server VAD: the user is talking */
static volatile bool s_flush_requested;        /* drop queued reply audio (barge-in) */
static volatile int64_t s_play_end_us;
static volatile uint32_t s_played_samples;     /* 16 kHz samples played for the current response */
static char s_item_id[96];                     /* id of the assistant item being played */

typedef enum {
    EV_WAKE,
    EV_DISCONNECTED,
    EV_SESSION_CREATED,
    EV_SESSION_UPDATED,
    EV_SPEECH_STARTED,
    EV_SPEECH_STOPPED,
    EV_ERROR,
} app_event_t;

static QueueHandle_t s_queue;

static void post(app_event_t ev)
{
    xQueueSend(s_queue, &ev, 0);
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void touch_activity(void)
{
    portENTER_CRITICAL(&s_vt_mux);
    vt_on_activity(&s_vt, now_ms());
    portEXIT_CRITICAL(&s_vt_mux);
}

/* Should the microphone audio be collected into the upload buffer now? */
static bool collecting_audio(void)
{
    portENTER_CRITICAL(&s_vt_mux);
    bool r = vt_should_buffer_audio(&s_vt, now_ms());
    portEXIT_CRITICAL(&s_vt_mux);
    return r;
}

/* May the collected audio go to the server (the picture is in)? */
static bool sending_audio(void)
{
    portENTER_CRITICAL(&s_vt_mux);
    bool r = vt_may_send_audio(&s_vt);
    portEXIT_CRITICAL(&s_vt_mux);
    return r;
}

static void session_ready_changed(bool ready)
{
    portENTER_CRITICAL(&s_vt_mux);
    if (ready) {
        vt_set_session_ready(&s_vt, true);
    } else {
        vt_on_disconnect(&s_vt);
    }
    portEXIT_CRITICAL(&s_vt_mux);
}

/* Echo statistics, filled by the feed and detect tasks, printed by app_main. */
static portMUX_TYPE s_stat_mux = portMUX_INITIALIZER_UNLOCKED;
static double s_sum_mic, s_sum_ref, s_sum_out;
static uint32_t s_n_in, s_n_out;

/* ----------------------------------------------------------- AFE tasks */

/* Reads the codec (stereo: mic + echo reference) and feeds the AFE. */
static void feed_task(void *arg)
{
    int chunk = s_afe->get_feed_chunksize(s_afe_data);      /* frames */
    int channels = s_afe->get_feed_channel_num(s_afe_data); /* 2 for "MR" */
    assert(channels == 2);
    size_t bytes = chunk * channels * sizeof(int16_t);
    int16_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(buf);
    ESP_LOGI(TAG, "AFE feed: %d frames x %d ch (%d ms) per chunk", chunk, channels, chunk * 1000 / SAMPLE_RATE);

    while (true) {
        if (esp_codec_dev_read(s_codec, buf, bytes) != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Codec read failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        double sm = 0, sr = 0;
        for (int i = 0; i < chunk; i++) {
            sm += (double)buf[2 * i] * buf[2 * i];
            sr += (double)buf[2 * i + 1] * buf[2 * i + 1];
        }
        portENTER_CRITICAL(&s_stat_mux);
        s_sum_mic += sm;
        s_sum_ref += sr;
        s_n_in += chunk;
        portEXIT_CRITICAL(&s_stat_mux);

        s_afe->feed(s_afe_data, buf);
    }
}

/* Takes cleaned audio and wake word results out of the AFE. */
static void detect_task(void *arg)
{
    while (true) {
        afe_fetch_result_t *res = s_afe->fetch(s_afe_data);
        if (!res || res->ret_value == ESP_FAIL) {
            ESP_LOGE(TAG, "AFE fetch failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        const int16_t *pcm = res->data;
        size_t samples = res->data_size / sizeof(int16_t);
        double so = 0;
        for (size_t i = 0; i < samples; i++) {
            so += (double)pcm[i] * pcm[i];
        }
        portENTER_CRITICAL(&s_stat_mux);
        s_sum_out += so;
        s_n_out += samples;
        portEXIT_CRITICAL(&s_stat_mux);

        if (res->wakeup_state == WAKENET_DETECTED && s_vt.state == VT_IDLE) {
            post(EV_WAKE);
        }

        /* From the end of the wake beep on, also while the picture is being taken. */
        if (collecting_audio()) {
#if !FULL_DUPLEX
            /* Half duplex: do not upload while the speaker is (or was just) active. */
            bool muted = s_playing || s_responding ||
                         (esp_timer_get_time() - s_play_end_us) / 1000 < MIC_HOLDOFF_MS;
            if (muted) {
                continue;
            }
#endif
            if (xStreamBufferSend(s_up_buf, pcm, res->data_size, 0) != res->data_size) {
                ESP_LOGW(TAG, "Upload buffer full, dropped audio");
            }
        }
    }
}

/* ---------------------------------------------------- Playback + upload */

static void playback_task(void *arg)
{
    int16_t *mono = heap_caps_malloc(PLAY_CHUNK_SAMPLES * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *stereo = heap_caps_malloc(PLAY_CHUNK_SAMPLES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(mono && stereo);
    bool started = false;

    while (true) {
        if (s_flush_requested) {
            xStreamBufferReset(s_play_buf);
            s_flush_requested = false;
            if (started) {
                ESP_LOGI(TAG, "Playback interrupted");
            }
            started = false;
            s_playing = false;
            s_play_end_us = esp_timer_get_time();
            continue;
        }

        size_t avail = xStreamBufferBytesAvailable(s_play_buf);
        if (!started) {
            /* Wait for a little audio first so network jitter does not cause gaps. */
            if (avail >= PLAY_PREBUFFER || (s_response_done && avail > 0)) {
                started = true;
                s_playing = true;
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
        }

        size_t n = xStreamBufferReceive(s_play_buf, mono, PLAY_CHUNK_SAMPLES * sizeof(int16_t), 0);
        if (n == 0) {
            if (s_response_done) {          /* played everything: reply finished */
                started = false;
                s_playing = false;
                s_play_end_us = esp_timer_get_time();
                touch_activity();
                ESP_LOGI(TAG, "Playback finished");
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));   /* network stall: wait for more audio */
            }
            continue;
        }
        size_t samples = n / sizeof(int16_t);
        for (size_t i = 0; i < samples; i++) {
            stereo[2 * i] = mono[i];
            stereo[2 * i + 1] = mono[i];
        }
        esp_codec_dev_write(s_codec, stereo, samples * 2 * sizeof(int16_t));
        s_played_samples += samples;
    }
}

/* 16 kHz AFE output -> 24 kHz -> base64 -> input_audio_buffer.append */
static void upload_task(void *arg)
{
    static const char prefix[] = "{\"type\":\"input_audio_buffer.append\",\"audio\":\"";
    static const char suffix[] = "\"}";
    const size_t in_bytes = UP_BLOCK_SAMPLES * sizeof(int16_t);
    const size_t out_samples = UP_BLOCK_SAMPLES * 3 / 2;
    const size_t b64_cap = 4 * ((out_samples * 2 + 2) / 3) + 1;
    const size_t msg_cap = sizeof(prefix) + b64_cap + sizeof(suffix);

    int16_t *in = heap_caps_malloc(in_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *out = heap_caps_malloc(out_samples * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    char *msg = malloc(msg_cap);
    assert(in && out && msg);
    memcpy(msg, prefix, sizeof(prefix) - 1);

    resample_up_t up;
    resample_up_init(&up);
    size_t got = 0;
    while (true) {
        got += xStreamBufferReceive(s_up_buf, (uint8_t *)in + got, in_bytes - got, pdMS_TO_TICKS(200));
        if (got < in_bytes) {
            continue;
        }
        got = 0;
        if (!sending_audio() || !esp_websocket_client_is_connected(s_client)) {
            continue;   /* nothing to send: drop the block */
        }
        resample_16k_to_24k(&up, in, UP_BLOCK_SAMPLES, out);
        size_t b64_len = 0;
        if (mbedtls_base64_encode((unsigned char *)msg + sizeof(prefix) - 1, b64_cap, &b64_len,
                                  (const unsigned char *)out, out_samples * 2) != 0) {
            continue;
        }
        memcpy(msg + sizeof(prefix) - 1 + b64_len, suffix, sizeof(suffix));   /* includes the NUL */
        esp_websocket_client_send_text(s_client, msg, sizeof(prefix) - 1 + b64_len + sizeof(suffix) - 1,
                                       pdMS_TO_TICKS(5000));
    }
}

/* Queue a short beep (880 Hz, 150 ms) into the playback buffer. */
static void queue_beep(void)
{
    enum { N = SAMPLE_RATE * 150 / 1000 };
    int16_t *beep = malloc(N * sizeof(int16_t));
    if (!beep) {
        return;
    }
    for (int i = 0; i < N; i++) {
        float env = fminf(1.0f, fminf(i, N - i) / 200.0f);
        beep[i] = (int16_t)(7000 * env * sinf(2.0f * (float)M_PI * 880.0f * i / SAMPLE_RATE));
    }
    xStreamBufferSend(s_play_buf, beep, N * sizeof(int16_t), 0);
    free(beep);
}

/* ------------------------------------------------------- Server events */

static resample_down_t s_down;     /* 24 kHz -> 16 kHz state; only used from the WebSocket task */

static void handle_audio_delta(const char *b64, size_t b64_len)
{
    size_t cap = b64_len / 4 * 3 + 3;
    unsigned char *pcm24 = malloc(cap);
    int16_t *pcm16 = malloc(cap);   /* 24 kHz -> 16 kHz never produces more samples than it takes */
    if (!pcm24 || !pcm16) {
        ESP_LOGW(TAG, "Out of memory for an audio chunk");
        free(pcm24);
        free(pcm16);
        return;
    }
    size_t len = 0;
    if (mbedtls_base64_decode(pcm24, cap, &len, (const unsigned char *)b64, b64_len) == 0 && len > 1) {
        size_t n16 = resample_24k_to_16k(&s_down, (const int16_t *)pcm24, len / 2, pcm16);
        size_t want = n16 * sizeof(int16_t);
        size_t sent = xStreamBufferSend(s_play_buf, pcm16, want, 0);
        if (sent != want) {
            ESP_LOGW(TAG, "Playback buffer full, dropped %u bytes", (unsigned)(want - sent));
        }
    }
    free(pcm24);
    free(pcm16);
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

    if (strcmp(type, "response.output_audio.delta") == 0) {
        const cJSON *delta = cJSON_GetObjectItemCaseSensitive(root, "delta");
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "item_id");
        if (cJSON_IsString(item)) {
            strlcpy(s_item_id, item->valuestring, sizeof(s_item_id));
        }
        if (cJSON_IsString(delta)) {
            TR_LOCK();
            tr_on_first_audio(&s_tr, now_ms());
            TR_UNLOCK();
            handle_audio_delta(delta->valuestring, strlen(delta->valuestring));
        }
    } else if (strcmp(type, "response.output_audio_transcript.delta") == 0) {
        const cJSON *delta = cJSON_GetObjectItemCaseSensitive(root, "delta");
        if (cJSON_IsString(delta)) {
            printf("%s", delta->valuestring);
            fflush(stdout);
            TR_LOCK();
            tr_on_answer_delta(&s_tr, delta->valuestring);
            TR_UNLOCK();
        }
    } else if (strcmp(type, "response.output_audio_transcript.done") == 0) {
        printf("\n");
    } else if (strcmp(type, "input_audio_buffer.speech_started") == 0) {
        ESP_LOGI(TAG, "<- speech started");
        s_user_speaking = true;
        touch_activity();
        if (FULL_DUPLEX && (s_playing || s_responding)) {
            s_flush_requested = true;      /* barge-in: stop playing right away */
            resample_down_init(&s_down);
        }
        post(EV_SPEECH_STARTED);
    } else if (strcmp(type, "input_audio_buffer.speech_stopped") == 0) {
        ESP_LOGI(TAG, "<- speech stopped");
        const cJSON *stop_item = cJSON_GetObjectItemCaseSensitive(root, "item_id");
        strlcpy(s_stop_item_id, cJSON_IsString(stop_item) ? stop_item->valuestring : "", sizeof(s_stop_item_id));
        s_user_speaking = false;
        touch_activity();
        post(EV_SPEECH_STOPPED);   /* the app takes the picture, then asks for the answer */
    } else if (strcmp(type, "response.created") == 0) {
        ESP_LOGI(TAG, "<- response.created");
        TR_LOCK();
        tr_on_response_created(&s_tr);
        TR_UNLOCK();
        s_responding = true;
        s_response_done = false;
        s_played_samples = 0;
        resample_down_init(&s_down);
        touch_activity();
    } else if (strcmp(type, "response.done") == 0) {
        const cJSON *resp = cJSON_GetObjectItemCaseSensitive(root, "response");
        const cJSON *status = resp ? cJSON_GetObjectItemCaseSensitive(resp, "status") : NULL;
        ESP_LOGI(TAG, "<- response.done (status: %s)",
                 cJSON_IsString(status) ? status->valuestring : "?");
        const cJSON *usage = resp ? cJSON_GetObjectItemCaseSensitive(resp, "usage") : NULL;
        tr_usage_t tu = { -1, -1, -1, -1, -1 };
        if (usage) {
            const cJSON *in_tok = cJSON_GetObjectItemCaseSensitive(usage, "input_tokens");
            const cJSON *out_tok = cJSON_GetObjectItemCaseSensitive(usage, "output_tokens");
            const cJSON *d = cJSON_GetObjectItemCaseSensitive(usage, "input_token_details");
            const cJSON *img_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "image_tokens") : NULL;
            const cJSON *aud_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "audio_tokens") : NULL;
            const cJSON *txt_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "text_tokens") : NULL;
            ESP_LOGI(TAG, "usage: input %d (image %d, audio %d, text %d), output %d tokens",
                     cJSON_IsNumber(in_tok) ? in_tok->valueint : -1,
                     cJSON_IsNumber(img_tok) ? img_tok->valueint : -1,
                     cJSON_IsNumber(aud_tok) ? aud_tok->valueint : -1,
                     cJSON_IsNumber(txt_tok) ? txt_tok->valueint : -1,
                     cJSON_IsNumber(out_tok) ? out_tok->valueint : -1);
            tu = (tr_usage_t){ cJSON_IsNumber(in_tok) ? in_tok->valueint : -1,
                               cJSON_IsNumber(img_tok) ? img_tok->valueint : -1,
                               cJSON_IsNumber(aud_tok) ? aud_tok->valueint : -1,
                               cJSON_IsNumber(txt_tok) ? txt_tok->valueint : -1,
                               cJSON_IsNumber(out_tok) ? out_tok->valueint : -1 };
        }
        TR_LOCK();
        tr_on_response_done(&s_tr, cJSON_IsString(status) ? status->valuestring : "unknown", &tu, now_ms());
        TR_UNLOCK();
        s_responding = false;
        s_response_done = true;
        touch_activity();
    } else if (strcmp(type, "conversation.item.input_audio_transcription.completed") == 0 ||
               strcmp(type, "conversation.item.input_audio_transcription.failed") == 0) {
        bool failed = strstr(type, ".failed") != NULL;
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "item_id");
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "transcript");
        if (cJSON_IsString(item)) {
            const char *q = (!failed && cJSON_IsString(text)) ? text->valuestring : NULL;
            ESP_LOGI(TAG, "<- question text: %s", q ? q : "(transcription failed)");
            TR_LOCK();
            tr_on_question(&s_tr, item->valuestring, q);
            TR_UNLOCK();
        }
    } else if (strcmp(type, "session.created") == 0) {
        ESP_LOGI(TAG, "<- session.created");
        post(EV_SESSION_CREATED);
    } else if (strcmp(type, "session.updated") == 0) {
        ESP_LOGI(TAG, "<- session.updated");
        post(EV_SESSION_UPDATED);
    } else if (strcmp(type, "error") == 0) {
        const cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
        const cJSON *msg = err ? cJSON_GetObjectItemCaseSensitive(err, "message") : NULL;
        const cJSON *code = err ? cJSON_GetObjectItemCaseSensitive(err, "code") : NULL;
        ESP_LOGE(TAG, "<- error: %s (code: %s)",
                 cJSON_IsString(msg) ? msg->valuestring : "?",
                 cJSON_IsString(code) ? code->valuestring : "?");
        s_responding = false;
        s_response_done = true;   /* never get stuck because a reply failed */
        post(EV_ERROR);
    }
    /* Other events (rate_limits.updated, item and content-part bookkeeping, ...) are ignored. */
    cJSON_Delete(root);
}

/* Large events arrive in fragments; collect them until the message is complete. */
static char *s_msg;
static int s_msg_len;

/* Wi-Fi link quality: helps tell a weak signal from a server-side drop. */
static void log_wifi(const char *why)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi (%s): RSSI %d dBm, channel %d", why, ap.rssi, ap.primary);
    } else {
        ESP_LOGW(TAG, "Wi-Fi (%s): not associated", why);
    }
}

static void ws_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    esp_websocket_event_data_t *ev = event_data;

    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "WebSocket connected");
        log_wifi("connected");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "WebSocket disconnected");
        log_wifi("disconnected");
        session_ready_changed(false);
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
        log_wifi("error");
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------ Client events */

static void send_json(cJSON *obj, const char *label)
{
    char *s = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!s) {
        return;
    }
    ESP_LOGI(TAG, "-> %s", label);
    esp_websocket_client_send_text(s_client, s, strlen(s), pdMS_TO_TICKS(5000));
    free(s);
}

static cJSON *pcm_format(void)
{
    cJSON *fmt = cJSON_CreateObject();
    cJSON_AddStringToObject(fmt, "type", "audio/pcm");
    cJSON_AddNumberToObject(fmt, "rate", API_RATE);
    return fmt;
}

static void send_session_update(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "session.update");
    cJSON *session = cJSON_AddObjectToObject(root, "session");
    cJSON_AddStringToObject(session, "type", "realtime");
    cJSON *modalities = cJSON_AddArrayToObject(session, "output_modalities");
    cJSON_AddItemToArray(modalities, cJSON_CreateString("audio"));
    cJSON_AddStringToObject(session, "instructions", INSTRUCTIONS);

    cJSON *audio = cJSON_AddObjectToObject(session, "audio");
    cJSON *in = cJSON_AddObjectToObject(audio, "input");
    cJSON_AddItemToObject(in, "format", pcm_format());
    cJSON *transcription = cJSON_AddObjectToObject(in, "transcription");   /* question text for the history */
    cJSON_AddStringToObject(transcription, "model", TRANSCRIBE_MODEL);
    cJSON *vad = cJSON_AddObjectToObject(in, "turn_detection");
    cJSON_AddStringToObject(vad, "type", "server_vad");
    cJSON_AddNumberToObject(vad, "silence_duration_ms", 600);
    cJSON_AddBoolToObject(vad, "create_response", false);   /* the app asks for the answer, after the picture */
    cJSON_AddBoolToObject(vad, "interrupt_response", FULL_DUPLEX);
    cJSON *out = cJSON_AddObjectToObject(audio, "output");
    cJSON_AddItemToObject(out, "format", pcm_format());
    cJSON_AddStringToObject(out, "voice", VOICE);
    send_json(root, "session.update (audio in/out, server VAD)");
}

/* Send one WebSocket text message built into a PSRAM buffer. Returns true if all bytes went out. */
static bool send_picture_message(const char *what, size_t len, size_t (*build)(char *, size_t, void *), void *arg)
{
    char *msg = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!msg) {
        ESP_LOGE(TAG, "Out of memory for the %u byte %s message", (unsigned)len, what);
        return false;
    }
    size_t n = build(msg, len + 1, arg);
    bool ok = false;
    if (n == len) {
        int64_t t0 = esp_timer_get_time();
        int sent = esp_websocket_client_send_text(s_client, msg, len, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
        ok = sent == (int)len;
        ESP_LOGI(TAG, "-> %s (%u bytes): %s in %lld ms", what, (unsigned)len, ok ? "sent" : "FAILED",
                 (long long)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_LOGE(TAG, "Could not build the %s message", what);
    }
    heap_caps_free(msg);
    return ok;
}

typedef struct {
    const char *id;
    const uint8_t *jpeg;
    size_t jpeg_len;
} picture_args_t;

static size_t build_picture(char *out, size_t cap, void *arg)
{
    const picture_args_t *a = arg;
    return image_message_build(out, cap, a->id, a->jpeg, a->jpeg_len);
}

static size_t build_delete(char *out, size_t cap, void *arg)
{
    return image_delete_message_build(out, cap, (const char *)arg);
}

/* The question ended: take the newest camera frame, delete the previous picture from the
 * conversation, upload the new one and tell the turn logic how it went. Returns the action
 * for the turn logic (RESPOND / RESPOND_NO_PICTURE, or NONE if the session was lost). */
static vt_action_t take_and_send_picture(unsigned turn, int64_t question_end_ms)
{
    portENTER_CRITICAL(&s_vt_mux);
    int64_t warmup_ms = vt_warmup_remaining_ms(&s_vt, now_ms());
    portEXIT_CRITICAL(&s_vt_mux);
    if (warmup_ms > 0) {
        ESP_LOGI(TAG, "The camera was only just started: waiting %lld ms for the exposure to settle", (long long)warmup_ms);
        vTaskDelay(pdMS_TO_TICKS(warmup_ms));
    }

    int64_t t0 = esp_timer_get_time();
    size_t jpeg_len = 0;
    uint8_t *jpeg = picture_capture_jpeg(IMAGE_SCALE_N, IMAGE_QUALITY, &jpeg_len);

    bool ok = false;
    if (jpeg) {
        portENTER_CRITICAL(&s_vt_mux);
        unsigned old_number = vt_picture_to_delete(&s_vt);
        unsigned number = vt_next_picture(&s_vt);
        portEXIT_CRITICAL(&s_vt_mux);

        char old_id[24], id[24];
        image_item_id(id, sizeof(id), number);
        if (old_number != 0) {
            image_item_id(old_id, sizeof(old_id), old_number);
            send_picture_message("conversation.item.delete (previous picture)",
                                 image_delete_message_len(old_id), build_delete, old_id);
        }
        picture_args_t args = { .id = id, .jpeg = jpeg, .jpeg_len = jpeg_len };
        ok = send_picture_message("conversation.item.create (picture)", image_message_len(id, jpeg_len),
                                  build_picture, &args);
        TR_LOCK();
        tr_set_picture(&s_tr, turn, ok, number, jpeg_len, (int)(now_ms() - question_end_ms));
        TR_UNLOCK();
        if (sd_log_enabled()) {
            char path[96];
            tr_path(path, sizeof(path), sd_log_session(), turn, "frame.jpg");
            sd_log_write(path, jpeg, jpeg_len, false);   /* the writer frees the buffer */
        } else {
            heap_caps_free(jpeg);
        }
    }

    portENTER_CRITICAL(&s_vt_mux);
    vt_action_t act = vt_on_picture(&s_vt, now_ms(), ok);
    portEXIT_CRITICAL(&s_vt_mux);
    if (act == VT_ACT_RESPOND) {
        ESP_LOGI(TAG, "Picture is in the conversation %lld ms after the end of your question",
                 (long long)((esp_timer_get_time() - t0) / 1000));
    } else if (act == VT_ACT_RESPOND_NO_PICTURE) {
        ESP_LOGE(TAG, "No picture for this question; the model is told the camera failed");
    }
    return act;
}

/* Ask the model to answer now (create_response is off, so this is the only way it answers). */
static void send_response_create(vt_action_t act)
{
    if (act != VT_ACT_RESPOND && act != VT_ACT_RESPOND_NO_PICTURE) {
        return;
    }
    char msg[1024];
    size_t n = image_response_message_build(msg, sizeof(msg),
                                            act == VT_ACT_RESPOND_NO_PICTURE ? NO_PICTURE_INSTRUCTIONS : NULL);
    if (n == 0) {
        ESP_LOGE(TAG, "Could not build the response.create message");
        return;
    }
    ESP_LOGI(TAG, "-> response.create%s", act == VT_ACT_RESPOND_NO_PICTURE ? " (camera failed)" : "");
    esp_websocket_client_send_text(s_client, msg, n, pdMS_TO_TICKS(5000));
}

/* Tell the server how much of the interrupted reply was actually played. */
static void send_truncate(void)
{
    uint32_t played_ms = s_played_samples / (SAMPLE_RATE / 1000);
    if (s_item_id[0] == '\0' || played_ms == 0) {
        return;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "conversation.item.truncate");
    cJSON_AddStringToObject(root, "item_id", s_item_id);
    cJSON_AddNumberToObject(root, "content_index", 0);
    cJSON_AddNumberToObject(root, "audio_end_ms", played_ms);
    send_json(root, "conversation.item.truncate");
}

/* ----------------------------------------------------------- AFE setup */

static void afe_start(void)
{
    srmodel_list_t *models = esp_srmodel_init("model");
    if (!models || models->num == 0) {
        ESP_LOGE(TAG, "No models found in the \"model\" partition (flash with idf.py flash)");
        abort();
    }
    char *wn_name = esp_srmodel_filter(models, ESP_WN_PREFIX, NULL);
    if (!wn_name) {
        ESP_LOGE(TAG, "No wake word model found (enable one under ESP Speech Recognition)");
        abort();
    }

    /* "MR": channel 0 = microphone, channel 1 = playback reference for echo cancellation. */
    afe_config_t *cfg = afe_config_init("MR", models, AFE_USE_TYPE, AFE_USE_MODE);
    assert(cfg);
    cfg->wakenet_init = true;
    cfg->wakenet_model_name = wn_name;
#if AEC_SELFTEST
    cfg->agc_init = false;   /* so that input and output levels are comparable */
#endif
    cfg = afe_config_check(cfg);
    ESP_LOGI(TAG, "AFE: wake word \"%s\", aec=%d (mode %d, filter length %d), ns=%d, vad=%d, agc=%d, se=%d",
             wn_name, cfg->aec_init, cfg->aec_mode, cfg->aec_filter_length, cfg->ns_init,
             cfg->vad_init, cfg->agc_init, cfg->se_init);

    s_afe = esp_afe_handle_from_config(cfg);
    assert(s_afe);
    s_afe_data = s_afe->create_from_config(cfg);
    assert(s_afe_data);
    afe_config_free(cfg);
}

static void log_echo_stats(bool force)
{
    double mic, ref, out;
    uint32_t nin, nout;
    portENTER_CRITICAL(&s_stat_mux);
    mic = s_sum_mic; ref = s_sum_ref; out = s_sum_out; nin = s_n_in; nout = s_n_out;
    s_sum_mic = s_sum_ref = s_sum_out = 0;
    s_n_in = s_n_out = 0;
    portEXIT_CRITICAL(&s_stat_mux);
    if (nin == 0 || nout == 0) {
        return;
    }
    float rms_mic = sqrtf(mic / nin), rms_ref = sqrtf(ref / nin), rms_out = sqrtf(out / nout);
    if (!force && rms_ref < 30.0f) {
        return;   /* the speaker is silent: nothing to report */
    }
    float db = 20.0f * log10f((rms_out + 1.0f) / (rms_mic + 1.0f));
    ESP_LOGI(TAG, "AEC: mic %.0f, speaker reference %.0f, after AEC %.0f  (%+.1f dB)",
             rms_mic, rms_ref, rms_out, db);
}

#if AEC_SELFTEST
static void aec_selftest(void)
{
    ESP_LOGI(TAG, "=== AEC self test: quiet room please. Baseline for 2 s, then a 4 s noise burst ===");
    for (int i = 0; i < 4; i++) {
        vTaskDelay(pdMS_TO_TICKS(500));
        log_echo_stats(true);
    }
    const int total = SAMPLE_RATE * 4;
    uint32_t seed = 12345;
    int16_t block[800];
    int sent = 0;
    s_response_done = true;
    while (sent < total) {
        for (int i = 0; i < 800; i++) {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            block[i] = (int16_t)((int32_t)(seed >> 16) % 6000 - 3000);
        }
        xStreamBufferSend(s_play_buf, block, sizeof(block), pdMS_TO_TICKS(2000));
        sent += 800;
    }
    for (int i = 0; i < 12; i++) {
        vTaskDelay(pdMS_TO_TICKS(500));
        log_echo_stats(true);
    }
    ESP_LOGI(TAG, "=== AEC self test done ===");
}
#endif

/* Write the turns that are complete (reply done, question text arrived) to the SD card:
 * <session>/<turn>/turn.json, plus one line in <session>/history.jsonl. The picture was queued
 * when it was taken. */
static void flush_turn_records(void)
{
    if (!sd_log_enabled()) {
        return;
    }
    static tr_turn_t done;   /* only used by the main loop */
    while (true) {
        TR_LOCK();
        bool got = tr_take_finished(&s_tr, now_ms(), &done);
        TR_UNLOCK();
        if (!got) {
            return;
        }
        char when[24];
        tr_format_time(when, sizeof(when), done.wall_time);
        char dir[8];
        tr_turn_dir_name(dir, sizeof(dir), done.turn);
        char *json = tr_to_json(&done, sd_log_session(), when, dir);
        if (!json) {
            ESP_LOGW(TAG, "Out of memory: turn %u not saved", done.turn);
            continue;
        }
        size_t n = strlen(json);
        char *line = realloc(json, n + 2);          /* one line, newline terminated */
        if (!line) {
            free(json);
            continue;
        }
        line[n] = '\n';
        line[n + 1] = '\0';
        char *copy = malloc(n + 2);
        char path[96];
        if (copy) {
            memcpy(copy, line, n + 2);
            tr_path(path, sizeof(path), sd_log_session(), 0, NULL);
            strlcat(path, "/history.jsonl", sizeof(path));
            sd_log_write(path, copy, n + 1, true);
        }
        tr_path(path, sizeof(path), sd_log_session(), done.turn, "turn.json");
        sd_log_write(path, line, n + 1, false);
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

#if !AEC_SELFTEST
    const char *key_source = load_api_key();
    if (!key_source) {
        ESP_LOGE(TAG, "No API key. Provision one with tools/provision.sh (see the README).");
        return;
    }
    /* Log the source and only the last 4 characters, enough to tell keys apart. */
    size_t key_len = strlen(s_api_key);
    ESP_LOGI(TAG, "API key loaded from %s (%u chars, ends with ...%s)", key_source,
             (unsigned)key_len, s_api_key + key_len - 4);
#endif

    audio_init();
    ESP_ERROR_CHECK(camera_init(s_i2c_bus));

    const vt_config_t vt_cfg = {
        .idle_timeout_ms = IDLE_TIMEOUT_MS,
        .conversation_limit_ms = (int64_t)CONVERSATION_LIMIT_S * 1000,
        .beep_ms = WAKE_BEEP ? WAKE_BEEP_MS : 0,
        .warmup_ms = CAMERA_WARMUP_MS,
    };
    vt_init(&s_vt, &vt_cfg);

    tr_init(&s_tr);
    s_tr_lock = xSemaphoreCreateMutex();
    /* Before Wi-Fi: the SDMMC host is shared with the Wi-Fi chip's SDIO link (other slot). */
    sd_log_init();   /* no card: history logging stays off, everything else works */

    s_play_buf = xStreamBufferCreateWithCaps(PLAY_RING_BYTES, 1, MALLOC_CAP_SPIRAM);
    s_up_buf = xStreamBufferCreateWithCaps(SAMPLE_RATE * 2 * 4, 1, MALLOC_CAP_SPIRAM);
    s_queue = xQueueCreate(16, sizeof(app_event_t));
    if (!s_play_buf || !s_up_buf || !s_queue) {
        ESP_LOGE(TAG, "Could not allocate the audio buffers (is PSRAM enabled?)");
        return;
    }
    resample_down_init(&s_down);
    s_play_end_us = esp_timer_get_time();

    afe_start();
    ESP_LOGI(TAG, "Free memory after AFE: internal %u KB, PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    xTaskCreatePinnedToCore(feed_task, "feed", 6144, NULL, 6, NULL, 0);
    xTaskCreatePinnedToCore(detect_task, "detect", 8192, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(playback_task, "playback", 4096, NULL, 7, NULL, 0);

#if AEC_SELFTEST
    aec_selftest();
    vTaskDelete(NULL);
    return;
#endif

    xTaskCreate(upload_task, "upload", 6144, NULL, 4, NULL);

    if (!wifi_connect()) {
        ESP_LOGE(TAG, "Failed to connect to Wi-Fi SSID \"%s\"", WIFI_SSID);
        return;
    }

    if (sd_log_enabled()) {
        esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        esp_netif_sntp_init(&sntp);   /* time stamps for the history; it is fine if this never syncs */
    }

    snprintf(s_auth_header, sizeof(s_auth_header), "Authorization: Bearer %s\r\n", s_api_key);
    esp_websocket_client_config_t ws_cfg = {
        .uri = REALTIME_URI,
        .headers = s_auth_header,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .task_stack = 8192,
        .reconnect_timeout_ms = 3000,
        .network_timeout_ms = 30000,
        .ping_interval_sec = 20,
    };
    s_client = esp_websocket_client_init(&ws_cfg);
    assert(s_client);
    /* The client keeps its own copy of the headers, so wipe ours. */
    memset(s_auth_header, 0, sizeof(s_auth_header));
    memset(s_api_key, 0, sizeof(s_api_key));
    ESP_ERROR_CHECK(esp_websocket_register_events(s_client, WEBSOCKET_EVENT_ANY, ws_event, NULL));

    ESP_LOGI(TAG, "Connecting to %s", REALTIME_URI);
    ESP_ERROR_CHECK(esp_websocket_client_start(s_client));

    int64_t last_stats_us = 0;
    int64_t last_wifi_us = 0;
    while (true) {
        app_event_t ev;
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(200)) == pdTRUE) {
            switch (ev) {
            case EV_SESSION_CREATED:
                send_session_update();
                break;
            case EV_SESSION_UPDATED:
                if (!s_vt.session_ready) {
                    session_ready_changed(true);
                    ESP_LOGI(TAG, "Ready. Say \"Hi, ESP\" to start talking; the camera takes a picture with every question.");
                }
                break;
            case EV_WAKE: {
                portENTER_CRITICAL(&s_vt_mux);
                vt_action_t act = vt_on_wake(&s_vt, now_ms());
                portEXIT_CRITICAL(&s_vt_mux);
                if (act == VT_ACT_NOT_READY) {
                    ESP_LOGW(TAG, "Wake word heard, but the OpenAI session is not ready yet");
                    break;
                }
                if (act != VT_ACT_START_LISTENING) {
                    break;   /* already in a conversation */
                }
                ESP_LOGI(TAG, "*** Wake word detected: listening ***");
                s_user_speaking = false;
#if WAKE_BEEP
                queue_beep();
#endif
                if (camera_stream_start() != ESP_OK) {
                    ESP_LOGE(TAG, "The camera did not start: questions will be answered without a picture");
                }
                break;
            }
            case EV_SPEECH_STOPPED: {
                portENTER_CRITICAL(&s_vt_mux);
                vt_action_t act = vt_on_speech_stopped(&s_vt, now_ms());
                portEXIT_CRITICAL(&s_vt_mux);
                if (act == VT_ACT_TAKE_PICTURE) {
                    int64_t question_end_ms = now_ms();
                    TR_LOCK();
                    tr_turn_t *rec = tr_begin(&s_tr, s_stop_item_id, question_end_ms);
                    rec->wall_time = time(NULL);
                    unsigned turn = rec->turn;
                    TR_UNLOCK();
                    send_response_create(take_and_send_picture(turn, question_end_ms));
                }
                break;
            }
            case EV_SPEECH_STARTED:
                if (FULL_DUPLEX) {
                    send_truncate();
                }
                break;
            case EV_DISCONNECTED:
                session_ready_changed(false);   /* the session restarts after the client reconnects */
                TR_LOCK();
                tr_abort_all(&s_tr, "disconnected", now_ms());
                TR_UNLOCK();
                camera_stream_stop();
                break;
            case EV_ERROR:
                ESP_LOGE(TAG, "The server reported an error (see above)");
                break;
            }
        }

        flush_turn_records();

        bool busy = s_user_speaking || s_responding || s_playing;
        portENTER_CRITICAL(&s_vt_mux);
        vt_action_t tick = vt_tick(&s_vt, now_ms(), busy);
        portEXIT_CRITICAL(&s_vt_mux);
        if (tick == VT_ACT_IDLE_TIMEOUT) {
            ESP_LOGI(TAG, "No activity for %d s. Back to waiting for the wake word.", IDLE_TIMEOUT_MS / 1000);
            camera_stream_stop();
        } else if (tick == VT_ACT_CONVERSATION_LIMIT) {
            ESP_LOGW(TAG, "Conversation limit (%d s) reached. Back to waiting for the wake word.",
                     CONVERSATION_LIMIT_S);
            camera_stream_stop();
        }

#if WIFI_LOG_PERIOD_S > 0
        if (esp_timer_get_time() - last_wifi_us > (int64_t)WIFI_LOG_PERIOD_S * 1000 * 1000) {
            last_wifi_us = esp_timer_get_time();
            log_wifi("periodic");
        }
#endif

#if AEC_STATS
        if (esp_timer_get_time() - last_stats_us > 1000 * 1000) {
            last_stats_us = esp_timer_get_time();
            log_echo_stats(false);
        }
#endif
    }
}
