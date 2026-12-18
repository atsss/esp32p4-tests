/*
 * Taking a picture: SC2336 frame (RGB565, 1280x720) -> PPA scale/crop -> hardware JPEG.
 * ESP-IDF only (camera, PPA and JPEG engine); the camera must be initialised with camera_init().
 */
#include "picture.h"

#include <string.h>

#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "camera.h"

static const char *TAG = "PICTURE";

#define JPEG_BUF_BYTES (512 * 1024)
#define GRAB_TIMEOUT_MS 1500   /* only matters right after the stream started */

uint8_t *picture_capture_jpeg(int scale_n, int quality, size_t *jpeg_len_out)
{
    const uint32_t out_w = (uint32_t)(CAMERA_WIDTH * scale_n / 16) / 16 * 16;
    const uint32_t out_h = (uint32_t)(CAMERA_HEIGHT * scale_n / 16) / 16 * 16;
    const uint32_t in_w = out_w * 16 / scale_n;
    const uint32_t in_h = out_h * 16 / scale_n;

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
    if (camera_stream_grab(frame, GRAB_TIMEOUT_MS) != ESP_OK) {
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
        .scale_x = scale_n / 16.0f,
        .scale_y = scale_n / 16.0f,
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
        .image_quality = quality,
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
             (unsigned)out_w, (unsigned)out_h, quality, (unsigned)len,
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
