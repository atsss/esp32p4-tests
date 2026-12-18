/*
 * camera_jpeg: capture one RGB565 frame from the SC2336, downscale it with the PPA,
 * encode it with the hardware JPEG encoder at several sizes and qualities, and log
 * the resulting file and base64 sizes. The JPEGs are saved to the SD card (if one is
 * inserted); one of them is also dumped over serial (tools/jpeg_from_log.py).
 */
#include <stdio.h>
#include <string.h>
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"
#include "camera.h"

static const char *TAG = "camera_jpeg";

#define WARMUP_FRAMES   30          /* auto exposure / white balance settle time */
#define SD_LDO_CHAN_ID  4
#define MOUNT_POINT     "/sdcard"
#define JPEG_BUF_BYTES  (1024 * 1024)

/* Serial dump of one result, to check the output without an SD card reader. */
#define DUMP_SCALE_N    8           /* the 640x352 variant ... */
#define DUMP_QUALITY    80          /* ... at this quality */

/* PPA scale factors are multiples of 1/16. The output size is a multiple of 16 in both
 * directions (the JPEG MCU size), cropping the source a little if needed, so no padding
 * is involved. For 1280x720: 16/16 -> 1280x720, 12/16 -> 960x528, 8/16 -> 640x352, 4/16 -> 320x176. */
static const int SCALE_N[] = { 16, 12, 8, 4 };
static const uint32_t QUALITIES[] = { 60, 80, 90 };

typedef struct {
    uint8_t *buf;       /* RGB565 output of the PPA */
    size_t buf_size;
    uint32_t w, h;
} scaled_t;

/* Downscale (and centre-crop) the captured frame. */
static esp_err_t scale_frame(ppa_client_handle_t ppa, const uint8_t *frame, int scale_n, scaled_t *out)
{
    const float scale = scale_n / 16.0f;
    const uint32_t out_w = (uint32_t)(CAMERA_WIDTH * scale_n / 16) / 16 * 16;
    const uint32_t out_h = (uint32_t)(CAMERA_HEIGHT * scale_n / 16) / 16 * 16;
    const uint32_t in_w = out_w * 16 / scale_n;
    const uint32_t in_h = out_h * 16 / scale_n;

    size_t alloc = 0;
    jpeg_encode_memory_alloc_cfg_t mem_cfg = { .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER };
    out->buf = jpeg_alloc_encoder_mem(out_w * out_h * 2, &mem_cfg, &alloc);
    if (!out->buf) {
        return ESP_ERR_NO_MEM;
    }
    out->buf_size = alloc;
    out->w = out_w;
    out->h = out_h;

    ppa_srm_oper_config_t cfg = {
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
            .buffer = out->buf,
            .buffer_size = out->buf_size,
            .pic_w = out_w,
            .pic_h = out_h,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = scale,
        .scale_y = scale,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    return ppa_do_scale_rotate_mirror(ppa, &cfg);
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
        ESP_LOGW(TAG, "SD mount failed: %s (card inserted? FAT32?) - results are only logged", esp_err_to_name(err));
    }
    return err;
}

static void save_jpeg(const char *path, const uint8_t *data, uint32_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "cannot open %s", path);
        return;
    }
    if (fwrite(data, 1, len, f) != len) {
        ESP_LOGE(TAG, "short write to %s", path);
    }
    fclose(f);
}

static void dump_jpeg(const char *name, const uint8_t *data, uint32_t len)
{
    const size_t chunk = 57;  /* 57 bytes -> 76 base64 chars per line */
    printf("JPEG_BEGIN %s %u\n", name, (unsigned)len);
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

void app_main(void)
{
    ESP_ERROR_CHECK(camera_init());

    uint8_t *frame = heap_caps_aligned_alloc(128, CAMERA_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    size_t jpeg_alloc = 0;
    jpeg_encode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
    uint8_t *jpeg_buf = jpeg_alloc_encoder_mem(JPEG_BUF_BYTES, &out_cfg, &jpeg_alloc);
    if (!frame || !jpeg_buf) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }

    if (camera_capture_rgb565(frame, WARMUP_FRAMES) != ESP_OK) {
        ESP_LOGE(TAG, "capture failed");
        return;
    }

    sdmmc_card_t *card = NULL;
    bool sd_ok = sd_mount(&card) == ESP_OK;

    ppa_client_handle_t ppa = NULL;
    ppa_client_config_t ppa_cfg = { .oper_type = PPA_OPERATION_SRM };
    ESP_ERROR_CHECK(ppa_register_client(&ppa_cfg, &ppa));

    jpeg_encoder_handle_t encoder = NULL;
    jpeg_encode_engine_cfg_t eng_cfg = { .timeout_ms = 5000 };
    ESP_ERROR_CHECK(jpeg_new_encoder_engine(&eng_cfg, &encoder));

    ESP_LOGI(TAG, "size      quality  jpeg bytes  base64 bytes  scale ms  encode ms");
    for (size_t s = 0; s < sizeof(SCALE_N) / sizeof(SCALE_N[0]); s++) {
        scaled_t img = { 0 };
        int64_t t0 = esp_timer_get_time();
        esp_err_t err = scale_frame(ppa, frame, SCALE_N[s], &img);
        int64_t scale_ms = (esp_timer_get_time() - t0) / 1000;
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "PPA scale %d/16 failed: %s", SCALE_N[s], esp_err_to_name(err));
            heap_caps_free(img.buf);
            continue;
        }

        for (size_t q = 0; q < sizeof(QUALITIES) / sizeof(QUALITIES[0]); q++) {
            jpeg_encode_cfg_t enc = {
                .width = img.w,
                .height = img.h,
                .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
                .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
                .image_quality = QUALITIES[q],
            };
            uint32_t jpeg_len = 0;
            t0 = esp_timer_get_time();
            err = jpeg_encoder_process(encoder, &enc, img.buf, img.w * img.h * 2, jpeg_buf, jpeg_alloc, &jpeg_len);
            int64_t enc_ms = (esp_timer_get_time() - t0) / 1000;
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "%ux%u q%u: encode failed: %s", (unsigned)img.w, (unsigned)img.h,
                         (unsigned)QUALITIES[q], esp_err_to_name(err));
                continue;
            }

            char name[40];
            snprintf(name, sizeof(name), "cam_%ux%u_q%u.jpg", (unsigned)img.w, (unsigned)img.h, (unsigned)QUALITIES[q]);
            ESP_LOGI(TAG, "%ux%-4u  %-7u  %-10u  %-12u  %-8lld  %lld", (unsigned)img.w, (unsigned)img.h,
                     (unsigned)QUALITIES[q], (unsigned)jpeg_len, (unsigned)(4 * ((jpeg_len + 2) / 3)),
                     (long long)scale_ms, (long long)enc_ms);

            if (sd_ok) {
                char path[64];
                snprintf(path, sizeof(path), MOUNT_POINT "/%s", name);
                save_jpeg(path, jpeg_buf, jpeg_len);
            }
            if (SCALE_N[s] == DUMP_SCALE_N && QUALITIES[q] == DUMP_QUALITY) {
                dump_jpeg(name, jpeg_buf, jpeg_len);
            }
        }
        heap_caps_free(img.buf);
    }

    jpeg_del_encoder_engine(encoder);
    ppa_unregister_client(ppa);
    if (sd_ok) {
        esp_vfs_fat_sdcard_unmount(MOUNT_POINT, card);
        ESP_LOGI(TAG, "JPEGs saved to the SD card; it is unmounted and safe to remove");
    }
    ESP_LOGI(TAG, "Done");
}
