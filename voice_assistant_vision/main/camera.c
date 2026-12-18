#include "camera.h"

#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "linux/videodev2.h"

static const char *TAG = "camera";

/* ESP32-P4-Function-EV-Board: the camera SCCB (I2C) shares GPIO7 (SDA) / GPIO8 (SCL)
 * with the ES8311 codec bus. No reset/pwdn pin is routed. */
#define CAM_SCCB_PORT    0
#define CAM_SCCB_SCL_PIN 8
#define CAM_SCCB_SDA_PIN 7
#define CAM_SCCB_FREQ_HZ 400000

/* Three buffers: one is held as "the newest frame", the driver always has two to fill. */
#define BUFFER_COUNT     3
#define DQBUF_TIMEOUT_MS 200   /* so the pump task notices a stop request */

static struct {
    int fd;
    bool running;
    uint8_t *buf[BUFFER_COUNT];
    uint32_t len[BUFFER_COUNT];
    int held;                    /* index of the newest frame, -1 = none yet */
    uint32_t held_bytes;
    SemaphoreHandle_t lock;      /* protects held / the held buffer's contents */
    TaskHandle_t pump;
    volatile bool stop;
    SemaphoreHandle_t exited;
} s_cam = { .fd = -1, .held = -1 };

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

/* Takes every finished frame out of the driver and keeps only the newest one: the previous
 * "newest" buffer goes back to the driver. The driver therefore never runs out of buffers,
 * and a consumer never gets a stale frame. */
static void pump_task(void *arg)
{
    const int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    while (!s_cam.stop) {
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP };
        if (ioctl(s_cam.fd, VIDIOC_DQBUF, &buf) != 0) {
            continue;   /* timeout: look at the stop flag again */
        }
        xSemaphoreTake(s_cam.lock, portMAX_DELAY);
        int old = s_cam.held;
        s_cam.held = buf.index;
        s_cam.held_bytes = buf.bytesused;
        xSemaphoreGive(s_cam.lock);
        if (old >= 0) {
            struct v4l2_buffer back = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = old };
            ioctl(s_cam.fd, VIDIOC_QBUF, &back);
        }
    }
    xSemaphoreGive(s_cam.exited);
    vTaskDelete(NULL);
}

bool camera_stream_running(void)
{
    return s_cam.running;
}

esp_err_t camera_stream_start(void)
{
    if (s_cam.running) {
        return ESP_OK;
    }
    const int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (!s_cam.lock) {
        s_cam.lock = xSemaphoreCreateMutex();
        s_cam.exited = xSemaphoreCreateBinary();
        if (!s_cam.lock || !s_cam.exited) {
            return ESP_ERR_NO_MEM;
        }
    }

    s_cam.fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (s_cam.fd < 0) {
        ESP_LOGE(TAG, "failed to open %s", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);
        return ESP_FAIL;
    }

    struct timeval timeout = { .tv_sec = 0, .tv_usec = DQBUF_TIMEOUT_MS * 1000 };
    ioctl(s_cam.fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout);

    struct v4l2_format fmt = {
        .type = type,
        .fmt.pix.width = CAMERA_WIDTH,
        .fmt.pix.height = CAMERA_HEIGHT,
        .fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565,
    };
    struct v4l2_requestbuffers req = { .count = BUFFER_COUNT, .type = type, .memory = V4L2_MEMORY_MMAP };
    if (ioctl(s_cam.fd, VIDIOC_S_FMT, &fmt) != 0 || ioctl(s_cam.fd, VIDIOC_REQBUFS, &req) != 0) {
        ESP_LOGE(TAG, "setting the format / requesting buffers failed");
        goto fail;
    }

    memset(s_cam.buf, 0, sizeof(s_cam.buf));
    for (int i = 0; i < BUFFER_COUNT; i++) {
        struct v4l2_buffer buf = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i };
        if (ioctl(s_cam.fd, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed");
            goto fail;
        }
        s_cam.len[i] = buf.length;
        s_cam.buf[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_cam.fd, buf.m.offset);
        if (s_cam.buf[i] == MAP_FAILED) {
            s_cam.buf[i] = NULL;
            ESP_LOGE(TAG, "mmap failed");
            goto fail;
        }
        if (ioctl(s_cam.fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            goto fail;
        }
    }

    s_cam.held = -1;
    s_cam.stop = false;
    if (ioctl(s_cam.fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed");
        goto fail;
    }
    if (xTaskCreate(pump_task, "cam_pump", 4096, NULL, 5, &s_cam.pump) != pdPASS) {
        ioctl(s_cam.fd, VIDIOC_STREAMOFF, &type);
        goto fail;
    }
    s_cam.running = true;
    ESP_LOGI(TAG, "streaming %dx%d RGB565", CAMERA_WIDTH, CAMERA_HEIGHT);
    return ESP_OK;

fail:
    for (int i = 0; i < BUFFER_COUNT; i++) {
        if (s_cam.buf[i]) {
            munmap(s_cam.buf[i], s_cam.len[i]);
            s_cam.buf[i] = NULL;
        }
    }
    close(s_cam.fd);
    s_cam.fd = -1;
    return ESP_FAIL;
}

void camera_stream_stop(void)
{
    if (!s_cam.running) {
        return;
    }
    const int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    s_cam.stop = true;
    xSemaphoreTake(s_cam.exited, pdMS_TO_TICKS(2000));   /* the pump leaves within DQBUF_TIMEOUT_MS */
    ioctl(s_cam.fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < BUFFER_COUNT; i++) {
        if (s_cam.buf[i]) {
            munmap(s_cam.buf[i], s_cam.len[i]);
            s_cam.buf[i] = NULL;
        }
    }
    close(s_cam.fd);
    s_cam.fd = -1;
    s_cam.held = -1;
    s_cam.running = false;
    ESP_LOGI(TAG, "stream stopped");
}

esp_err_t camera_stream_grab(uint8_t *dst, uint32_t timeout_ms)
{
    if (!s_cam.running) {
        return ESP_ERR_INVALID_STATE;
    }
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (true) {
        xSemaphoreTake(s_cam.lock, portMAX_DELAY);
        if (s_cam.held >= 0) {
            if (s_cam.held_bytes != CAMERA_FRAME_BYTES) {
                ESP_LOGE(TAG, "unexpected frame size %u (expected %d)", (unsigned)s_cam.held_bytes, CAMERA_FRAME_BYTES);
                xSemaphoreGive(s_cam.lock);
                return ESP_FAIL;
            }
            memcpy(dst, s_cam.buf[s_cam.held], CAMERA_FRAME_BYTES);
            xSemaphoreGive(s_cam.lock);
            return ESP_OK;
        }
        xSemaphoreGive(s_cam.lock);
        if (esp_timer_get_time() > deadline) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
