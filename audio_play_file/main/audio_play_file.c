/*
 * Play a WAV file embedded in flash through the ES8311 codec and speaker on
 * the ESP32-P4-Function-EV-Board.
 *
 * sample.wav is linked into the firmware with EMBED_FILES. The WAV header is
 * parsed to get the sample rate / channel count, and the codec is opened with
 * those parameters. Pin mapping follows the ESP-IDF i2s_es8311 example.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wav.h"

static const char *TAG = "AUDIO_FILE";

#define MCLK_MULTIPLE 256
#define VOLUME        50      /* 0-100 */
#define REPEAT_DELAY_MS 2000

#define I2C_PORT      I2C_NUM_0
#define I2C_SDA_IO    7
#define I2C_SCL_IO    8
#define I2S_MCLK_IO   13
#define I2S_BCLK_IO   12
#define I2S_WS_IO     10
#define I2S_DOUT_IO   9
#define I2S_DIN_IO    11
#define PA_CTRL_IO    53

extern const uint8_t sample_wav_start[] asm("_binary_sample_wav_start");
extern const uint8_t sample_wav_end[]   asm("_binary_sample_wav_end");

static i2s_chan_handle_t tx_handle;
static i2s_chan_handle_t rx_handle;

static void i2s_init(uint32_t sample_rate)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_handle, &rx_handle));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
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

static esp_codec_dev_handle_t codec_init(const wav_info_t *wav)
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
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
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
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    esp_codec_dev_handle_t dev = esp_codec_dev_new(&dev_cfg);
    assert(dev);

    esp_codec_dev_sample_info_t sample = {
        .bits_per_sample = wav->bits_per_sample,
        .channel = wav->channels,
        .channel_mask = wav->channels == 2 ? 0x03 : 0x01,
        .sample_rate = wav->sample_rate,
    };
    ESP_ERROR_CHECK(esp_codec_dev_open(dev, &sample) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(dev, VOLUME) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    return dev;
}

void app_main(void)
{
    wav_info_t wav;
    ESP_ERROR_CHECK(wav_parse(sample_wav_start, sample_wav_end - sample_wav_start, &wav));
    ESP_LOGI(TAG, "sample.wav: %" PRIu32 " Hz, %u ch, %u-bit, %u bytes of PCM",
             wav.sample_rate, wav.channels, wav.bits_per_sample, (unsigned)wav.data_len);

    if (wav.bits_per_sample != 16 || wav.channels < 1 || wav.channels > 2) {
        ESP_LOGE(TAG, "Only 16-bit mono/stereo WAV is supported");
        abort();
    }

    i2s_init(wav.sample_rate);
    esp_codec_dev_handle_t dev = codec_init(&wav);

    while (1) {
        ESP_LOGI(TAG, "Playing");
        /* Write in chunks so a long file doesn't block in one huge call. */
        const size_t chunk = 4096;
        for (size_t off = 0; off < wav.data_len; off += chunk) {
            size_t n = wav.data_len - off < chunk ? wav.data_len - off : chunk;
            esp_codec_dev_write(dev, (void *)(wav.data + off), n);
        }
        ESP_LOGI(TAG, "Done");
        vTaskDelay(pdMS_TO_TICKS(REPEAT_DELAY_MS));
    }
}
