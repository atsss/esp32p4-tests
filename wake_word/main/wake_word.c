/*
 * Wake word detection on the ESP32-P4-Function-EV-Board using esp-sr.
 *
 * The on-board microphone (ES8311 codec) is read continuously at 16 kHz mono.
 * The audio goes through the esp-sr audio front end (AFE: noise suppression,
 * VAD, AGC) and the WakeNet wake word engine ("Hi,ESP"). When the wake word is
 * heard, a message is logged.
 *
 * The wake word model lives in the "model" flash partition (see partitions.csv),
 * packed automatically by the esp-sr component from the CONFIG_SR_WN_* options.
 * Codec pins follow the ESP-IDF i2s_es8311 example.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_models.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wn_models.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "model_path.h"

static const char *TAG = "WAKE_WORD";

#define SAMPLE_RATE     16000
#define MCLK_MULTIPLE   256
#define MIC_GAIN_DB     36      /* ES8311 analog mic gain: 0-42 dB in 6 dB steps */

#define I2C_PORT      I2C_NUM_0
#define I2C_SDA_IO    7
#define I2C_SCL_IO    8
#define I2S_MCLK_IO   13
#define I2S_BCLK_IO   12
#define I2S_WS_IO     10
#define I2S_DOUT_IO   9
#define I2S_DIN_IO    11
#define PA_CTRL_IO    53

static i2s_chan_handle_t tx_handle;
static i2s_chan_handle_t rx_handle;
static esp_codec_dev_handle_t codec;

static const esp_afe_sr_iface_t *afe;
static esp_afe_sr_data_t *afe_data;

static void i2s_init(void)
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
}

static void codec_init(void)
{
    i2c_master_bus_handle_t i2c_bus = NULL;
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA_IO,
        .scl_io_num = I2C_SCL_IO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_cfg, &i2c_bus));

    audio_codec_i2c_cfg_t ctrl_cfg = {
        .port = I2C_PORT,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = i2c_bus,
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
    codec = esp_codec_dev_new(&dev_cfg);
    assert(codec);

    esp_codec_dev_sample_info_t sample = {
        .bits_per_sample = 16,
        .channel = 1,
        .channel_mask = 0x01,
        .sample_rate = SAMPLE_RATE,
    };
    ESP_ERROR_CHECK(esp_codec_dev_open(codec, &sample) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_in_gain(codec, MIC_GAIN_DB) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
}

/* Reads the microphone and feeds the AFE, one chunk at a time. */
static void feed_task(void *arg)
{
    int chunk = afe->get_feed_chunksize(afe_data);   /* samples per channel */
    int channels = afe->get_feed_channel_num(afe_data);
    size_t bytes = chunk * channels * sizeof(int16_t);
    int16_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(buf);
    ESP_LOGI(TAG, "Feeding AFE: %d samples x %d ch per chunk", chunk, channels);

    while (true) {
        if (esp_codec_dev_read(codec, buf, bytes) != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Codec read failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        afe->feed(afe_data, buf);
    }
}

/* Takes processed audio and results out of the AFE and reports wake words. */
static void detect_task(void *arg)
{
    const char *wn_name = arg;
    int count = 0;
    ESP_LOGI(TAG, "Listening for the wake word \"%s\" ...", wn_name);

    while (true) {
        afe_fetch_result_t *res = afe->fetch(afe_data);
        if (!res || res->ret_value == ESP_FAIL) {
            ESP_LOGE(TAG, "AFE fetch failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (res->wakeup_state == WAKENET_DETECTED) {
            count++;
            ESP_LOGI(TAG, "*** Wake word detected (#%d) *** word index %d, volume %.1f dBFS",
                     count, res->wake_word_index, res->data_volume);
        }
    }
}

void app_main(void)
{
    i2s_init();
    codec_init();

    /* Load the models packed into the "model" partition. */
    srmodel_list_t *models = esp_srmodel_init("model");
    if (!models || models->num == 0) {
        ESP_LOGE(TAG, "No models found in the \"model\" partition");
        abort();
    }
    char *wn_name = esp_srmodel_filter(models, ESP_WN_PREFIX, NULL);
    if (!wn_name) {
        ESP_LOGE(TAG, "No wake word model found (enable one under ESP Speech Recognition)");
        abort();
    }

    /* "M" = one microphone channel and no playback reference channel. */
    afe_config_t *cfg = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    assert(cfg);
    cfg->wakenet_init = true;
    cfg->wakenet_model_name = wn_name;
    cfg = afe_config_check(cfg);

    afe = esp_afe_handle_from_config(cfg);
    assert(afe);
    afe_data = afe->create_from_config(cfg);
    assert(afe_data);
    afe_config_free(cfg);

    ESP_LOGI(TAG, "Free heap: internal %u, PSRAM %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    xTaskCreatePinnedToCore(feed_task, "feed", 8 * 1024, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(detect_task, "detect", 8 * 1024, wn_name, 5, NULL, 1);
}
