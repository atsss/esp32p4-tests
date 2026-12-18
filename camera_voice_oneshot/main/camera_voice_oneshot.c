/*
 * One-shot voice question about the camera picture, with the OpenAI Realtime API.
 *
 *   press the BOOT button -> picture (SC2336) -> PPA downscale -> JPEG
 *     -> conversation.item.create (input_image) -> beep
 *     -> microphone 24 kHz PCM16 -> input_audio_buffer.append   --->  OpenAI
 *     -> speaker   24 kHz PCM16 <- response.output_audio.delta  <---  OpenAI
 *     -> back to idle; press the button again for the next question
 *
 * The picture is taken at the start of the turn, so "What can you see now?" is about what
 * the camera sees when you press the button. The microphone is only uploaded during a turn
 * (after the beep until the answer has been played), so nothing is streamed while idle.
 * The server detects when you stop talking (server VAD) and answers by itself.
 *
 * Tasks:
 *   - WebSocket task : parses server events, pushes reply audio into a ring buffer
 *   - playback task  : ring buffer -> codec (speaker)
 *   - mic task       : codec (microphone) -> WebSocket (only while a turn is listening)
 *   - app_main       : button, camera, session setup and the turn state machine
 *
 * Without echo cancellation the microphone would hear the speaker and the model would
 * talk to itself. HALF_DUPLEX (default) therefore stops uploading audio while a reply is
 * playing. The audio path is the one of realtime_api_audio; the camera path is the one of
 * realtime_api_image.
 *
 * Camera and audio codec share the I2C bus on GPIO7/GPIO8: this app creates the bus once
 * and gives the same handle to both.
 *
 * Wi-Fi: on-board ESP32-C6 via esp_hosted / esp_wifi_remote (see wifi_connect).
 * Credentials: Wi-Fi from the git-ignored main/wifi_credentials.h; the OpenAI API
 * key from the read-only "creds" NVS partition (tools/provision.sh), with an
 * optional git-ignored main/openai_credentials.h as a development fallback.
 * Codec pins follow the ESP-IDF i2s_es8311 example.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "cJSON.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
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
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "camera.h"

#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#error "Missing main/wifi_credentials.h: copy wifi_credentials.h.example and fill it in"
#endif

/* Optional development fallback for the API key. */
#if __has_include("openai_credentials.h")
#include "openai_credentials.h"
#endif

static const char *TAG = "CAMERA_VOICE";

/* ------------------------------------------------------------ Settings */

/* Model names change over time; check the OpenAI docs if the server rejects this one. */
#define REALTIME_MODEL     "gpt-realtime-2.1"
#define REALTIME_URI       "wss://api.openai.com/v1/realtime?model=" REALTIME_MODEL
#define VOICE              "marin"
#define INSTRUCTIONS       "You are a friendly voice assistant running on a small microcontroller with a camera. " \
                           "Each time the user presses the button you receive a fresh camera picture, then the " \
                           "user asks a spoken question about what the camera sees right now. Answer from the " \
                           "most recent picture. Speak English and keep every answer to one or two short sentences."

#define HALF_DUPLEX        1      /* 1: mute the mic while replying (no echo cancellation yet) */
#define MIC_HOLDOFF_MS     700    /* keep the mic muted this long after playback ends */
#define USER_TRANSCRIPT    0      /* 1: also ask for a transcript of what you said (extra cost) */
#define TRANSCRIBE_MODEL   "gpt-4o-mini-transcribe"

#define BUTTON_IO          35     /* BOOT button, active low */
#define BUTTON_DEBOUNCE_MS 30
#define LISTEN_TIMEOUT_MS  8000   /* no speech after the beep: give up and go back to idle */
#define TURN_LIMIT_S       60     /* hard cap for one turn, to bound the API bill */
#define BEEP_MS            120    /* "go ahead" cue after the picture was sent */

/* Picture sent to the API (see realtime_api_image for the size comparison). */
#define IMAGE_SCALE_N      12     /* PPA scale in 1/16 steps: 16 = 1280x720, 12 = 960x528, 8 = 640x352 */
#define IMAGE_QUALITY      80
#define WARMUP_FRAMES      30     /* frames skipped so auto exposure / white balance settle (~1 s) */
#define JPEG_BUF_BYTES     (512 * 1024)
#define SEND_TIMEOUT_MS    15000
#define DUMP_JPEG          0      /* 1: print the sent JPEG over serial (slow: ~10 s) */

#define SAMPLE_RATE        24000
#define MIC_GAIN_DB        36     /* ES8311 analog mic gain: 0-42 dB in 6 dB steps */
#define SPEAKER_VOLUME     60     /* 0-100 */

#define MIC_CHUNK_MS       100
#define MIC_CHUNK_BYTES    (SAMPLE_RATE / 1000 * MIC_CHUNK_MS * 2)       /* 4800 */
#define PLAY_RING_BYTES    (SAMPLE_RATE * 2 * 20)                         /* 20 s of audio, in PSRAM */
#define PLAY_PREBUFFER     (SAMPLE_RATE * 2 * 200 / 1000)                 /* 200 ms before playback starts */
#define PLAY_CHUNK_BYTES   1920                                           /* 40 ms */
#define MAX_EVENT_BYTES    (256 * 1024)                                   /* larger events are dropped */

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

    esp_codec_dev_sample_info_t sample = {
        .bits_per_sample = 16,
        .channel = 1,
        .channel_mask = 0x01,
        .sample_rate = SAMPLE_RATE,
    };
    ESP_ERROR_CHECK(esp_codec_dev_open(s_codec, &sample) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(s_codec, SPEAKER_VOLUME) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_in_gain(s_codec, MIC_GAIN_DB) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
}

/* --------------------------------------------------------------- State */

static esp_websocket_client_handle_t s_client;
static StreamBufferHandle_t s_play_buf;        /* reply audio waiting to be played */

static volatile bool s_streaming;              /* mic upload enabled (session is ready) */
static volatile bool s_playing;                /* the playback task is outputting audio */
static volatile bool s_response_done;          /* all audio of the current response has arrived */
static volatile int64_t s_play_end_us;         /* when playback last finished */
static volatile int64_t s_stream_start_us;
static volatile uint32_t s_played_bytes;       /* bytes played for the current response */
static volatile bool s_flush_requested;        /* drop queued audio (barge-in) */
static char s_item_id[96];                     /* id of the assistant item being played */

/* One question = one turn: IDLE -> CAPTURING -> LISTENING -> ANSWERING -> IDLE. */
typedef enum {
    TURN_IDLE,         /* waiting for the button */
    TURN_CAPTURING,    /* taking the picture and uploading it */
    TURN_LISTENING,    /* beep done, mic is streaming, waiting for the question */
    TURN_ANSWERING,    /* the model is replying (mic muted by HALF_DUPLEX) */
} turn_state_t;

static volatile turn_state_t s_turn = TURN_IDLE;
static volatile bool s_session_ready;          /* session.updated received */
static volatile bool s_response_started;       /* response.created seen in this turn */
static volatile bool s_speech_seen;            /* the server heard you speak in this turn */
static volatile bool s_first_audio_logged;
static volatile int64_t s_speech_stopped_us;

typedef enum {
    EV_CONNECTED,
    EV_DISCONNECTED,
    EV_SESSION_CREATED,
    EV_SESSION_UPDATED,
    EV_SPEECH_STARTED,
    EV_ERROR,
} app_event_t;

static QueueHandle_t s_queue;

static void post(app_event_t ev)
{
    xQueueSend(s_queue, &ev, 0);
}

/* ------------------------------------------------------- Camera + JPEG */

/* Capture one frame, downscale it and encode it. Returns a PSRAM buffer with the JPEG
 * (free it with heap_caps_free), or NULL on failure. */
static uint8_t *capture_jpeg(size_t *jpeg_len_out)
{
    const uint32_t out_w = (uint32_t)(CAMERA_WIDTH * IMAGE_SCALE_N / 16) / 16 * 16;
    const uint32_t out_h = (uint32_t)(CAMERA_HEIGHT * IMAGE_SCALE_N / 16) / 16 * 16;
    const uint32_t in_w = out_w * 16 / IMAGE_SCALE_N;
    const uint32_t in_h = out_h * 16 / IMAGE_SCALE_N;

    uint8_t *jpeg = NULL;
    ppa_client_handle_t ppa = NULL;
    jpeg_encoder_handle_t encoder = NULL;
    uint8_t *frame = heap_caps_aligned_alloc(128, CAMERA_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    size_t scaled_alloc = 0, jpeg_alloc = 0;
    jpeg_encode_memory_alloc_cfg_t in_cfg = { .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER };
    jpeg_encode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
    uint8_t *scaled = jpeg_alloc_encoder_mem(out_w * out_h * 2, &in_cfg, &scaled_alloc);
    uint8_t *jpeg_tmp = jpeg_alloc_encoder_mem(JPEG_BUF_BYTES, &out_cfg, &jpeg_alloc);
    if (!frame || !scaled || !jpeg_tmp) {
        ESP_LOGE(TAG, "Out of memory for the camera buffers");
        goto out;
    }

    int64_t t0 = esp_timer_get_time();
    if (camera_capture_rgb565(frame, WARMUP_FRAMES) != ESP_OK) {
        ESP_LOGE(TAG, "Camera capture failed");
        goto out;
    }
    int64_t t_capture = esp_timer_get_time();

    ppa_client_config_t ppa_cfg = { .oper_type = PPA_OPERATION_SRM };
    ESP_ERROR_CHECK(ppa_register_client(&ppa_cfg, &ppa));
    ppa_srm_oper_config_t srm = {
        .in = {
            .buffer = frame,
            .pic_w = CAMERA_WIDTH,
            .pic_h = CAMERA_HEIGHT,
            .block_w = in_w,
            .block_h = in_h,
            .block_offset_x = (CAMERA_WIDTH - in_w) / 2,
            .block_offset_y = (CAMERA_HEIGHT - in_h) / 2,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = scaled,
            .buffer_size = scaled_alloc,
            .pic_w = out_w,
            .pic_h = out_h,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = IMAGE_SCALE_N / 16.0f,
        .scale_y = IMAGE_SCALE_N / 16.0f,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    if (ppa_do_scale_rotate_mirror(ppa, &srm) != ESP_OK) {
        ESP_LOGE(TAG, "PPA scaling failed");
        goto out;
    }

    jpeg_encode_engine_cfg_t eng_cfg = { .timeout_ms = 5000 };
    ESP_ERROR_CHECK(jpeg_new_encoder_engine(&eng_cfg, &encoder));
    jpeg_encode_cfg_t enc = {
        .width = out_w,
        .height = out_h,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
        .image_quality = IMAGE_QUALITY,
    };
    uint32_t len = 0;
    esp_err_t err = jpeg_encoder_process(encoder, &enc, scaled, out_w * out_h * 2, jpeg_tmp, jpeg_alloc, &len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encode failed: %s", esp_err_to_name(err));
        goto out;
    }

    jpeg = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!jpeg) {
        goto out;
    }
    memcpy(jpeg, jpeg_tmp, len);
    *jpeg_len_out = len;
    ESP_LOGI(TAG, "Picture: %ux%u JPEG q%d, %u bytes (capture %lld ms, scale + encode %lld ms)",
             (unsigned)out_w, (unsigned)out_h, IMAGE_QUALITY, (unsigned)len,
             (long long)((t_capture - t0) / 1000), (long long)((esp_timer_get_time() - t_capture) / 1000));

out:
    if (encoder) {
        jpeg_del_encoder_engine(encoder);
    }
    if (ppa) {
        ppa_unregister_client(ppa);
    }
    heap_caps_free(frame);
    heap_caps_free(scaled);
    heap_caps_free(jpeg_tmp);
    return jpeg;
}

#if DUMP_JPEG
/* Print the JPEG as base64 so it can be compared with the model's answer. */
static void dump_jpeg(const uint8_t *data, size_t len)
{
    const size_t chunk = 57;  /* 57 bytes -> 76 base64 chars per line */
    printf("JPEG_BEGIN realtime_image.jpg %u\n", (unsigned)len);
    for (size_t off = 0; off < len; off += chunk) {
        unsigned char line[80];
        size_t n = len - off < chunk ? len - off : chunk, olen = 0;
        mbedtls_base64_encode(line, sizeof(line), &olen, data + off, n);
        line[olen] = '\0';
        printf("%s\n", line);
        if ((off / chunk) % 64 == 0) {
            vTaskDelay(1);  /* keep the idle task / watchdog fed */
        }
    }
    printf("JPEG_END\n");
}
#endif

/* ----------------------------------------------------------- Playback */

static void playback_task(void *arg)
{
    uint8_t *buf = heap_caps_malloc(PLAY_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(buf);
    bool started = false;

    while (true) {
        if (s_flush_requested) {
            xStreamBufferReset(s_play_buf);
            s_flush_requested = false;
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

        size_t n = xStreamBufferReceive(s_play_buf, buf, PLAY_CHUNK_BYTES, 0);
        if (n == 0) {
            if (s_response_done) {          /* played everything: reply finished */
                started = false;
                s_playing = false;
                s_play_end_us = esp_timer_get_time();
                ESP_LOGI(TAG, "Playback finished");
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));   /* network stall: wait for more audio */
            }
            continue;
        }
        esp_codec_dev_write(s_codec, buf, n);
        s_played_bytes += n;
    }
}

/* ----------------------------------------------------------------- Mic */

static void mic_task(void *arg)
{
    static const char prefix[] = "{\"type\":\"input_audio_buffer.append\",\"audio\":\"";
    static const char suffix[] = "\"}";
    size_t b64_cap = 4 * ((MIC_CHUNK_BYTES + 2) / 3) + 1;
    size_t msg_cap = sizeof(prefix) + b64_cap + sizeof(suffix);

    uint8_t *pcm = heap_caps_malloc(MIC_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    char *msg = malloc(msg_cap);
    assert(pcm && msg);
    memcpy(msg, prefix, sizeof(prefix) - 1);

    bool was_muted = false;
    while (true) {
        /* Always read, so the codec keeps running even when nothing is sent. */
        if (esp_codec_dev_read(s_codec, pcm, MIC_CHUNK_BYTES) != ESP_CODEC_DEV_OK) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (!s_streaming || !esp_websocket_client_is_connected(s_client)) {
            continue;
        }

#if HALF_DUPLEX
        bool muted = s_playing || !s_response_done ||
                     (esp_timer_get_time() - s_play_end_us) / 1000 < MIC_HOLDOFF_MS;
        /* !s_response_done also covers the gap between the end of your sentence and
         * the first reply audio, but not before the first response of the session. */
        if (muted != was_muted) {
            if (muted) {
                ESP_LOGI(TAG, "Mic muted (reply in progress)");
            } else {
                ESP_LOGI(TAG, "Listening...");
            }
            was_muted = muted;
        }
        if (muted) {
            continue;
        }
#endif
        size_t b64_len = 0;
        if (mbedtls_base64_encode((unsigned char *)msg + sizeof(prefix) - 1, b64_cap, &b64_len,
                                  pcm, MIC_CHUNK_BYTES) != 0) {
            continue;
        }
        memcpy(msg + sizeof(prefix) - 1 + b64_len, suffix, sizeof(suffix));   /* includes the NUL */
        esp_websocket_client_send_text(s_client, msg, sizeof(prefix) - 1 + b64_len + sizeof(suffix) - 1,
                                       pdMS_TO_TICKS(1000));
    }
}

/* ------------------------------------------------------- Server events */

static void handle_audio_delta(const char *b64, size_t b64_len)
{
    size_t cap = b64_len / 4 * 3 + 3;
    unsigned char *pcm = malloc(cap);
    if (!pcm) {
        ESP_LOGW(TAG, "Out of memory for an audio chunk");
        return;
    }
    size_t pcm_len = 0;
    if (mbedtls_base64_decode(pcm, cap, &pcm_len, (const unsigned char *)b64, b64_len) == 0 && pcm_len > 1) {
        pcm_len &= ~(size_t)1;   /* keep whole 16-bit samples */
        size_t sent = xStreamBufferSend(s_play_buf, pcm, pcm_len, 0);
        if (sent != pcm_len) {
            ESP_LOGW(TAG, "Playback buffer full, dropped %u bytes", (unsigned)(pcm_len - sent));
        }
    }
    free(pcm);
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
            if (!s_first_audio_logged && s_speech_stopped_us != 0) {
                s_first_audio_logged = true;
                ESP_LOGI(TAG, "first reply audio %lld ms after you stopped speaking",
                         (long long)((esp_timer_get_time() - s_speech_stopped_us) / 1000));
            }
            handle_audio_delta(delta->valuestring, strlen(delta->valuestring));
        }
    } else if (strcmp(type, "response.output_audio_transcript.delta") == 0) {
        const cJSON *delta = cJSON_GetObjectItemCaseSensitive(root, "delta");
        if (cJSON_IsString(delta)) {
            printf("%s", delta->valuestring);
            fflush(stdout);
        }
    } else if (strcmp(type, "response.output_audio_transcript.done") == 0) {
        printf("\n");
    } else if (strcmp(type, "conversation.item.input_audio_transcription.completed") == 0) {
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "transcript");
        if (cJSON_IsString(text)) {
            ESP_LOGI(TAG, "You said: %s", text->valuestring);
        }
    } else if (strcmp(type, "input_audio_buffer.speech_started") == 0) {
        ESP_LOGI(TAG, "<- speech started");
        s_speech_seen = true;
        if (!HALF_DUPLEX && s_playing) {
            s_flush_requested = true;      /* barge-in: stop playing right away */
        }
        post(EV_SPEECH_STARTED);
    } else if (strcmp(type, "input_audio_buffer.speech_stopped") == 0) {
        ESP_LOGI(TAG, "<- speech stopped");
        s_speech_stopped_us = esp_timer_get_time();
    } else if (strcmp(type, "response.created") == 0) {
        ESP_LOGI(TAG, "<- response.created");
        s_response_done = false;
        s_played_bytes = 0;
        s_response_started = true;
    } else if (strcmp(type, "response.done") == 0) {
        const cJSON *resp = cJSON_GetObjectItemCaseSensitive(root, "response");
        const cJSON *status = resp ? cJSON_GetObjectItemCaseSensitive(resp, "status") : NULL;
        ESP_LOGI(TAG, "<- response.done (status: %s)",
                 cJSON_IsString(status) ? status->valuestring : "?");
        const cJSON *usage = resp ? cJSON_GetObjectItemCaseSensitive(resp, "usage") : NULL;
        if (usage) {
            const cJSON *in_tok = cJSON_GetObjectItemCaseSensitive(usage, "input_tokens");
            const cJSON *out_tok = cJSON_GetObjectItemCaseSensitive(usage, "output_tokens");
            const cJSON *d = cJSON_GetObjectItemCaseSensitive(usage, "input_token_details");
            const cJSON *img_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "image_tokens") : NULL;
            const cJSON *aud_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "audio_tokens") : NULL;
            const cJSON *txt_tok = d ? cJSON_GetObjectItemCaseSensitive(d, "text_tokens") : NULL;
            ESP_LOGI(TAG, "usage: input %d (image %d, audio %d, text %d), output %d tokens "
                          "(includes earlier turns of this session)",
                     cJSON_IsNumber(in_tok) ? in_tok->valueint : -1,
                     cJSON_IsNumber(img_tok) ? img_tok->valueint : -1,
                     cJSON_IsNumber(aud_tok) ? aud_tok->valueint : -1,
                     cJSON_IsNumber(txt_tok) ? txt_tok->valueint : -1,
                     cJSON_IsNumber(out_tok) ? out_tok->valueint : -1);
        }
        s_response_done = true;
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
        s_response_done = true;   /* never leave the mic muted because a reply failed */
        post(EV_ERROR);
    }
    /* Other events (rate_limits.updated, item and content-part bookkeeping, ...) are ignored. */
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
    cJSON_AddNumberToObject(fmt, "rate", SAMPLE_RATE);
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
    cJSON *vad = cJSON_AddObjectToObject(in, "turn_detection");
    cJSON_AddStringToObject(vad, "type", "server_vad");
    cJSON_AddNumberToObject(vad, "silence_duration_ms", 600);
    cJSON_AddBoolToObject(vad, "create_response", true);
    cJSON_AddBoolToObject(vad, "interrupt_response", !HALF_DUPLEX);
#if USER_TRANSCRIPT
    cJSON *tr = cJSON_AddObjectToObject(in, "transcription");
    cJSON_AddStringToObject(tr, "model", TRANSCRIBE_MODEL);
#endif
    cJSON *out = cJSON_AddObjectToObject(audio, "output");
    cJSON_AddItemToObject(out, "format", pcm_format());
    cJSON_AddStringToObject(out, "voice", VOICE);
    send_json(root, "session.update (audio in/out, server VAD)");
}

/* Add the picture to the conversation as a user message (no text: the question is spoken). */
static bool send_image_item(const uint8_t *jpeg, size_t jpeg_len)
{
    static const char prefix[] =
        "{\"type\":\"conversation.item.create\",\"item\":{\"type\":\"message\",\"role\":\"user\","
        "\"content\":[{\"type\":\"input_image\",\"image_url\":\"data:image/jpeg;base64,";
    static const char suffix[] = "\"}]}}";

    size_t b64_len = 4 * ((jpeg_len + 2) / 3);
    size_t total = sizeof(prefix) - 1 + b64_len + sizeof(suffix) - 1;
    char *msg = heap_caps_malloc(total + 1, MALLOC_CAP_SPIRAM);
    if (!msg) {
        ESP_LOGE(TAG, "Out of memory for the %u byte request", (unsigned)total);
        return false;
    }
    memcpy(msg, prefix, sizeof(prefix) - 1);
    size_t olen = 0;
    if (mbedtls_base64_encode((unsigned char *)msg + sizeof(prefix) - 1, b64_len + 1, &olen, jpeg, jpeg_len) != 0) {
        ESP_LOGE(TAG, "base64 encoding failed");
        heap_caps_free(msg);
        return false;
    }
    memcpy(msg + sizeof(prefix) - 1 + olen, suffix, sizeof(suffix));   /* includes the NUL */

    int64_t t0 = esp_timer_get_time();
    int sent = esp_websocket_client_send_text(s_client, msg, total, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
    ESP_LOGI(TAG, "-> conversation.item.create (picture, %u bytes): upload %s in %lld ms", (unsigned)total,
             sent == (int)total ? "done" : "FAILED", (long long)((esp_timer_get_time() - t0) / 1000));
    heap_caps_free(msg);
    return sent == (int)total;
}

/* A short tone: the picture is in, you can ask now. Only called while the playback task is idle. */
static void beep(void)
{
    const int n = SAMPLE_RATE / 1000 * BEEP_MS;
    const int fade = SAMPLE_RATE / 100;   /* 10 ms in and out, to avoid clicks */
    int16_t *tone = malloc(n * sizeof(int16_t));
    if (!tone) {
        return;
    }
    for (int i = 0; i < n; i++) {
        float env = i < fade ? (float)i / fade : (i > n - fade ? (float)(n - i) / fade : 1.0f);
        tone[i] = (int16_t)(9000.0f * env * sinf(2.0f * (float)M_PI * 1000.0f * i / SAMPLE_RATE));
    }
    esp_codec_dev_write(s_codec, tone, n * sizeof(int16_t));
    free(tone);
}

static void send_audio_buffer_clear(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "input_audio_buffer.clear");
    send_json(root, "input_audio_buffer.clear");
}

/* Tell the server how much of the interrupted reply was actually played. */
static void send_truncate(void)
{
    uint32_t played_ms = s_played_bytes / (SAMPLE_RATE * 2 / 1000);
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

/* ----------------------------------------------------------------- Turn */

static int64_t s_turn_start_us;
static int64_t s_listen_start_us;

static void end_turn(const char *why)
{
    s_streaming = false;
    s_turn = TURN_IDLE;
    ESP_LOGI(TAG, "Turn finished (%s) after %lld s. Press the BOOT button to ask again.", why,
             (long long)((esp_timer_get_time() - s_turn_start_us) / 1000000));
}

/* Button pressed: take the picture, upload it, beep, then listen. */
static void start_turn(void)
{
    s_turn = TURN_CAPTURING;
    s_turn_start_us = esp_timer_get_time();
    s_response_started = false;
    s_speech_seen = false;
    s_first_audio_logged = false;
    s_speech_stopped_us = 0;
    ESP_LOGI(TAG, "Button pressed: taking a picture ...");

    size_t jpeg_len = 0;
    uint8_t *jpeg = capture_jpeg(&jpeg_len);
    if (!jpeg) {
        end_turn("no picture");
        return;
    }
#if DUMP_JPEG
    dump_jpeg(jpeg, jpeg_len);
#endif
    bool sent = send_image_item(jpeg, jpeg_len);
    heap_caps_free(jpeg);
    if (!sent) {
        end_turn("picture upload failed");
        return;
    }
    ESP_LOGI(TAG, "Picture is in the conversation %lld ms after the button press",
             (long long)((esp_timer_get_time() - s_turn_start_us) / 1000));

    beep();
    vTaskDelay(pdMS_TO_TICKS(150));   /* let the beep fade so the mic does not upload it */
    s_listen_start_us = esp_timer_get_time();
    s_turn = TURN_LISTENING;
    s_streaming = true;
    ESP_LOGI(TAG, "Listening: ask about what the camera sees (up to %d s to start)", LISTEN_TIMEOUT_MS / 1000);
}

/* Falling edge of the (active low) button, debounced. Call it often. */
static bool button_pressed(void)
{
    static int last = 1;
    int level = gpio_get_level(BUTTON_IO);
    bool pressed = false;
    if (last == 1 && level == 0) {
        vTaskDelay(pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS));
        pressed = gpio_get_level(BUTTON_IO) == 0;
    }
    last = level;
    return pressed;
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

    ESP_LOGI(TAG, "Free memory: internal %u KB, PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    audio_init();
    ESP_ERROR_CHECK(camera_init(s_i2c_bus));

    gpio_config_t button_cfg = {
        .pin_bit_mask = 1ULL << BUTTON_IO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&button_cfg));

    s_play_buf = xStreamBufferCreateWithCaps(PLAY_RING_BYTES, 1, MALLOC_CAP_SPIRAM);
    s_queue = xQueueCreate(16, sizeof(app_event_t));
    if (!s_play_buf || !s_queue) {
        ESP_LOGE(TAG, "Could not allocate the playback buffer (is PSRAM enabled?)");
        return;
    }
    s_play_end_us = esp_timer_get_time();
    s_response_done = true;     /* nothing is being generated yet */

    if (!wifi_connect()) {
        ESP_LOGE(TAG, "Failed to connect to Wi-Fi SSID \"%s\"", WIFI_SSID);
        return;
    }

    snprintf(s_auth_header, sizeof(s_auth_header), "Authorization: Bearer %s\r\n", s_api_key);
    esp_websocket_client_config_t ws_cfg = {
        .uri = REALTIME_URI,
        .headers = s_auth_header,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .task_stack = 8192,
        .reconnect_timeout_ms = 3000,
        .network_timeout_ms = 10000,
        .ping_interval_sec = 20,
    };
    s_client = esp_websocket_client_init(&ws_cfg);
    assert(s_client);
    /* The client keeps its own copy of the headers, so wipe ours. */
    memset(s_auth_header, 0, sizeof(s_auth_header));
    memset(s_api_key, 0, sizeof(s_api_key));
    ESP_ERROR_CHECK(esp_websocket_register_events(s_client, WEBSOCKET_EVENT_ANY, ws_event, NULL));

    xTaskCreate(playback_task, "playback", 4096, NULL, 6, NULL);
    xTaskCreate(mic_task, "mic", 6144, NULL, 5, NULL);

    ESP_LOGI(TAG, "Connecting to %s", REALTIME_URI);
    ESP_ERROR_CHECK(esp_websocket_client_start(s_client));

    while (true) {
        app_event_t ev;
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(50)) == pdTRUE) {
            switch (ev) {
            case EV_SESSION_CREATED:
                send_session_update();
                break;
            case EV_SESSION_UPDATED:
                if (!s_session_ready) {
                    s_session_ready = true;
                    ESP_LOGI(TAG, "Session ready. Press the BOOT button, then ask about what the camera sees.");
                }
                break;
            case EV_SPEECH_STARTED:
                if (!HALF_DUPLEX) {
                    send_truncate();
                }
                break;
            case EV_DISCONNECTED:
                s_session_ready = false;   /* the session restarts after the client reconnects */
                if (s_turn != TURN_IDLE) {
                    end_turn("disconnected");
                }
                break;
            case EV_ERROR:
                ESP_LOGE(TAG, "The server reported an error (see above)");
                if (s_turn != TURN_IDLE) {
                    end_turn("error");
                }
                break;
            case EV_CONNECTED:
                break;
            }
        }

        bool pressed = button_pressed();   /* always poll, so a press during a turn is not queued */
        int64_t now = esp_timer_get_time();
        switch (s_turn) {
        case TURN_IDLE:
            if (pressed) {
                if (s_session_ready) {
                    start_turn();
                } else {
                    ESP_LOGW(TAG, "Not connected to the Realtime API yet, try again in a moment");
                }
            }
            break;
        case TURN_CAPTURING:
            break;   /* start_turn() runs in this task, so this is not reached while capturing */
        case TURN_LISTENING:
            if (s_response_started) {
                s_turn = TURN_ANSWERING;
            } else if (!s_speech_seen && (now - s_listen_start_us) / 1000 > LISTEN_TIMEOUT_MS) {
                send_audio_buffer_clear();
                end_turn("no speech heard");
            }
            break;
        case TURN_ANSWERING:
            if (s_response_done && !s_playing && xStreamBufferIsEmpty(s_play_buf) &&
                    (now - s_play_end_us) / 1000 > MIC_HOLDOFF_MS) {
                end_turn("answer played");
            }
            break;
        }
        if (s_turn != TURN_IDLE && (now - s_turn_start_us) / 1000000 > TURN_LIMIT_S) {
            end_turn("turn time limit");
        }
    }
}
