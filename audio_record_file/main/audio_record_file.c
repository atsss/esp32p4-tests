/*
 * Record from the on-board microphone (ES8311 codec) to a WAV file on the SD
 * card, then play the file back through the speaker.
 *
 * Audio format: 16 kHz, mono, 16-bit. A record task reads the codec and pushes
 * PCM into a stream buffer; the main task drains it to the SD card, so slow SD
 * writes do not make the I2S receive buffer overflow.
 *
 * Codec pins follow the ESP-IDF i2s_es8311 example. SD card uses SDMMC slot 0
 * in 4-bit mode, powered by the on-chip LDO channel 4 (ESP-IDF sdmmc example).
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/sdmmc_host.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

static const char *TAG = "AUDIO_REC_FILE";

#define SAMPLE_RATE     16000
#define MCLK_MULTIPLE   256
#define RECORD_SECONDS  10
#define VOLUME          60      /* 0-100, playback */
#define MIC_GAIN_DB     42      /* ES8311 analog mic gain: 0-42 dB in 6 dB steps */
#define CHUNK_BYTES     4096

#define MOUNT_POINT     "/sdcard"
#define WAV_PATH        MOUNT_POINT "/rec.wav"
#define SD_LDO_CHAN_ID  4

#define I2C_PORT      I2C_NUM_0
#define I2C_SDA_IO    7
#define I2C_SCL_IO    8
#define I2S_MCLK_IO   13
#define I2S_BCLK_IO   12
#define I2S_WS_IO     10
#define I2S_DOUT_IO   9
#define I2S_DIN_IO    11
#define PA_CTRL_IO    53

#define WAV_HEADER_SIZE 44

static i2s_chan_handle_t tx_handle;
static i2s_chan_handle_t rx_handle;
static esp_codec_dev_handle_t codec;
static StreamBufferHandle_t pcm_stream;
static TaskHandle_t main_task;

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
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(codec, VOLUME) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_codec_dev_set_in_gain(codec, MIC_GAIN_DB) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL);
}

static esp_err_t sd_mount(sdmmc_card_t **out_card)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;

    /* The SD slot is powered from the on-chip LDO on this board. */
    sd_pwr_ctrl_ldo_config_t ldo_cfg = { .ldo_chan_id = SD_LDO_CHAN_ID };
    sd_pwr_ctrl_handle_t pwr = NULL;
    esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_cfg, &pwr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SD LDO init failed: %s", esp_err_to_name(err));
        return err;
    }
    host.pwr_ctrl_handle = pwr;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;

    esp_vfs_fat_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 3,
        .allocation_unit_size = 16 * 1024,
    };
    err = esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host, &slot, &mount_cfg, out_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SD mount failed: %s (card inserted? FAT32 formatted?)", esp_err_to_name(err));
        return err;
    }
    sdmmc_card_print_info(stdout, *out_card);
    return ESP_OK;
}

static void put_le16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static void put_le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* 44-byte canonical PCM WAV header for 16-bit mono. */
static void wav_header(uint8_t h[WAV_HEADER_SIZE], uint32_t data_len)
{
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + data_len);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);                  /* fmt chunk size */
    put_le16(h + 20, 1);                   /* PCM */
    put_le16(h + 22, 1);                   /* mono */
    put_le32(h + 24, SAMPLE_RATE);
    put_le32(h + 28, SAMPLE_RATE * 2);     /* byte rate */
    put_le16(h + 32, 2);                   /* block align */
    put_le16(h + 34, 16);                  /* bits per sample */
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data_len);
}

static void record_task(void *arg)
{
    const size_t total = (size_t)SAMPLE_RATE * RECORD_SECONDS * sizeof(int16_t);
    uint8_t *chunk = malloc(CHUNK_BYTES);
    assert(chunk);

    for (size_t done = 0; done < total;) {
        size_t n = total - done < CHUNK_BYTES ? total - done : CHUNK_BYTES;
        if (esp_codec_dev_read(codec, chunk, n) != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Codec read failed");
            break;
        }
        if (xStreamBufferSend(pcm_stream, chunk, n, pdMS_TO_TICKS(2000)) != n) {
            ESP_LOGE(TAG, "Stream buffer full, audio dropped (SD card too slow?)");
        }
        done += n;
    }
    free(chunk);
    xTaskNotifyGive(main_task);  /* tell the writer that recording is over */
    vTaskDelete(NULL);
}

static esp_err_t record_to_file(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open %s for writing", path);
        return ESP_FAIL;
    }
    uint8_t header[WAV_HEADER_SIZE];
    wav_header(header, 0);               /* placeholder, fixed up at the end */
    fwrite(header, 1, sizeof(header), f);

    pcm_stream = xStreamBufferCreate(32 * 1024, 1);
    assert(pcm_stream);
    main_task = xTaskGetCurrentTaskHandle();
    ESP_LOGI(TAG, "Recording %d s to %s ... speak now", RECORD_SECONDS, path);
    xTaskCreate(record_task, "record", 4096, NULL, 6, NULL);

    uint8_t *buf = malloc(CHUNK_BYTES);
    assert(buf);
    uint32_t data_len = 0;
    bool recording_done = false;
    while (true) {
        size_t n = xStreamBufferReceive(pcm_stream, buf, CHUNK_BYTES, pdMS_TO_TICKS(100));
        if (n > 0) {
            if (fwrite(buf, 1, n, f) != n) {
                ESP_LOGE(TAG, "SD write failed");
                break;
            }
            data_len += n;
        } else if (recording_done || ulTaskNotifyTake(pdTRUE, 0)) {
            if (xStreamBufferIsEmpty(pcm_stream)) {
                break;
            }
            recording_done = true;
        }
    }
    free(buf);
    vStreamBufferDelete(pcm_stream);

    /* Rewrite the header now that the length is known. */
    wav_header(header, data_len);
    fseek(f, 0, SEEK_SET);
    fwrite(header, 1, sizeof(header), f);
    fclose(f);
    ESP_LOGI(TAG, "Saved %" PRIu32 " bytes of PCM (%.1f s)", data_len, (float)data_len / (SAMPLE_RATE * 2));
    return ESP_OK;
}

static esp_err_t play_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open %s for reading", path);
        return ESP_FAIL;
    }
    /* We wrote the header ourselves (16 kHz mono 16-bit), so just skip it. */
    fseek(f, WAV_HEADER_SIZE, SEEK_SET);

    uint8_t *buf = malloc(CHUNK_BYTES);
    assert(buf);
    ESP_LOGI(TAG, "Playing %s", path);
    size_t n;
    while ((n = fread(buf, 1, CHUNK_BYTES, f)) > 0) {
        esp_codec_dev_write(codec, buf, n);
    }
    free(buf);
    fclose(f);
    return ESP_OK;
}

void app_main(void)
{
    sdmmc_card_t *card = NULL;
    if (sd_mount(&card) != ESP_OK) {
        return;
    }

    i2s_init();
    codec_init();

    if (record_to_file(WAV_PATH) == ESP_OK) {
        play_file(WAV_PATH);
    }

    esp_vfs_fat_sdcard_unmount(MOUNT_POINT, card);
    ESP_LOGI(TAG, "Done. SD card unmounted, safe to remove. Reset the board to record again.");
}
