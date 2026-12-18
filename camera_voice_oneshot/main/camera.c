#include "camera.h"

#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "linux/videodev2.h"
#include "esp_video_init.h"
#include "esp_video_device.h"

static const char *TAG = "camera";

/* ESP32-P4-Function-EV-Board: the camera SCCB (I2C) shares GPIO7 (SDA) / GPIO8 (SCL)
 * with the ES8311 codec bus. No reset/pwdn pin is routed. */
#define CAM_SCCB_PORT    0
#define CAM_SCCB_SCL_PIN 8
#define CAM_SCCB_SDA_PIN 7
#define CAM_SCCB_FREQ_HZ 400000
#define BUFFER_COUNT     2

esp_err_t camera_init(i2c_master_bus_handle_t i2c_bus)
{
    esp_video_init_csi_config_t csi_config = {
        .sccb_config = {
            .freq = CAM_SCCB_FREQ_HZ,
        },
        .reset_pin = -1,
        .pwdn_pin = -1,
    };
    if (i2c_bus) {
        csi_config.sccb_config.init_sccb = false;
        csi_config.sccb_config.i2c_handle = i2c_bus;
    } else {
        csi_config.sccb_config.init_sccb = true;
        csi_config.sccb_config.i2c_config.port = CAM_SCCB_PORT;
        csi_config.sccb_config.i2c_config.scl_pin = CAM_SCCB_SCL_PIN;
        csi_config.sccb_config.i2c_config.sda_pin = CAM_SCCB_SDA_PIN;
    }
    const esp_video_init_config_t config = {
        .csi = &csi_config,
    };
    return esp_video_init(&config);
}

esp_err_t camera_capture_rgb565(uint8_t *dst, int warmup_frames)
{
    esp_err_t ret = ESP_FAIL;
    uint8_t *buffers[BUFFER_COUNT] = { 0 };
    uint32_t lengths[BUFFER_COUNT] = { 0 };
    bool streaming = false;
    const int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

    int fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (fd < 0) {
        ESP_LOGE(TAG, "failed to open %s", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);
        return ESP_FAIL;
    }

    struct v4l2_format fmt = {
        .type = type,
        .fmt.pix.width = CAMERA_WIDTH,
        .fmt.pix.height = CAMERA_HEIGHT,
        .fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565,
    };
    if (ioctl(fd, VIDIOC_S_FMT, &fmt) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed");
        goto out;
    }

    struct v4l2_requestbuffers req = {
        .count = BUFFER_COUNT,
        .type = type,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed");
        goto out;
    }

    for (int i = 0; i < BUFFER_COUNT; i++) {
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i };
        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed");
            goto out;
        }
        lengths[i] = buf.length;
        buffers[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
        if (buffers[i] == MAP_FAILED) {
            buffers[i] = NULL;
            ESP_LOGE(TAG, "mmap failed");
            goto out;
        }
        if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            goto out;
        }
    }

    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed");
        goto out;
    }
    streaming = true;

    int64_t t0 = esp_timer_get_time();
    for (int n = 0; n <= warmup_frames; n++) {
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP };
        if (ioctl(fd, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed");
            goto out;
        }
        if (n == warmup_frames) {
            if (buf.bytesused != CAMERA_FRAME_BYTES) {
                ESP_LOGE(TAG, "unexpected frame size %u (expected %d)", (unsigned)buf.bytesused, CAMERA_FRAME_BYTES);
                goto out;
            }
            memcpy(dst, buffers[buf.index], CAMERA_FRAME_BYTES);
            ESP_LOGI(TAG, "captured frame #%d, %lld ms after stream on", n,
                     (long long)((esp_timer_get_time() - t0) / 1000));
            ret = ESP_OK;
        }
        if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            ret = ESP_FAIL;
            goto out;
        }
    }

out:
    if (streaming) {
        ioctl(fd, VIDIOC_STREAMOFF, &type);
    }
    for (int i = 0; i < BUFFER_COUNT; i++) {
        if (buffers[i]) {
            munmap(buffers[i], lengths[i]);
        }
    }
    close(fd);
    return ret;
}
