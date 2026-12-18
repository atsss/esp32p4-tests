/*
 * camera_capture: bring up the MIPI-CSI camera (SC2336) on the ESP32-P4-Function-EV-Board
 * through esp_video (V4L2 API), grab one frame, log its details and dump a
 * decimated copy over the serial console so it can be viewed on a PC
 * (see tools/frame_to_ppm.py).
 */
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include "linux/videodev2.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "camera_capture";

/* ESP32-P4-Function-EV-Board: the camera SCCB (I2C) shares GPIO7 (SDA) / GPIO8 (SCL)
 * with the ES8311 codec bus. No reset/pwdn pin is routed; XCLK comes from the sensor board. */
#define CAM_SCCB_PORT    0
#define CAM_SCCB_SCL_PIN 8
#define CAM_SCCB_SDA_PIN 7
#define CAM_SCCB_FREQ_HZ 400000

#define CAPTURE_WIDTH    1280
#define CAPTURE_HEIGHT   720
#define BUFFER_COUNT     2
#define WARMUP_FRAMES    10   /* let auto exposure / white balance settle */
#define DUMP_DECIMATION  4    /* serial dump keeps every Nth pixel in x and y */

static esp_err_t camera_init(void)
{
    static const esp_video_init_csi_config_t csi_config = {
        .sccb_config = {
            .init_sccb = true,
            .i2c_config = {
                .port = CAM_SCCB_PORT,
                .scl_pin = CAM_SCCB_SCL_PIN,
                .sda_pin = CAM_SCCB_SDA_PIN,
            },
            .freq = CAM_SCCB_FREQ_HZ,
        },
        .reset_pin = -1,
        .pwdn_pin = -1,
    };
    const esp_video_init_config_t config = {
        .csi = &csi_config,
    };
    return esp_video_init(&config);
}

/* Print the frame as base64 between markers; RGB565 only, decimated to keep it short. */
static void dump_frame(const uint8_t *data, uint32_t width, uint32_t height, uint32_t stride)
{
    const uint32_t out_w = width / DUMP_DECIMATION;
    const uint32_t out_h = height / DUMP_DECIMATION;
    uint16_t *small = heap_caps_malloc(out_w * out_h * 2, MALLOC_CAP_SPIRAM);
    if (!small) {
        ESP_LOGE(TAG, "no memory for dump buffer");
        return;
    }
    for (uint32_t y = 0; y < out_h; y++) {
        const uint16_t *row = (const uint16_t *)(data + (size_t)y * DUMP_DECIMATION * stride);
        for (uint32_t x = 0; x < out_w; x++) {
            small[y * out_w + x] = row[x * DUMP_DECIMATION];
        }
    }

    const size_t raw_len = out_w * out_h * 2;
    const size_t chunk = 57;  /* 57 bytes -> 76 base64 chars per line */
    printf("FRAME_BEGIN rgb565 %u %u\n", (unsigned)out_w, (unsigned)out_h);
    for (size_t off = 0; off < raw_len; off += chunk) {
        unsigned char line[80];
        size_t n = raw_len - off < chunk ? raw_len - off : chunk, olen = 0;
        mbedtls_base64_encode(line, sizeof(line), &olen, (const uint8_t *)small + off, n);
        line[olen] = '\0';
        printf("%s\n", line);
        if ((off / chunk) % 64 == 0) {
            vTaskDelay(1);  /* keep the idle task / watchdog fed */
        }
    }
    printf("FRAME_END\n");
    heap_caps_free(small);
}

static esp_err_t camera_capture_one(void)
{
    int fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (fd < 0) {
        ESP_LOGE(TAG, "failed to open %s", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);
        return ESP_FAIL;
    }

    struct v4l2_capability cap;
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
        ESP_LOGI(TAG, "driver: %s, card: %s, bus: %s", cap.driver, cap.card, cap.bus_info);
    }

    /* List the formats the pipeline offers. */
    for (int i = 0;; i++) {
        struct v4l2_fmtdesc fd_desc = { .index = i, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
        if (ioctl(fd, VIDIOC_ENUM_FMT, &fd_desc) != 0) {
            break;
        }
        ESP_LOGI(TAG, "format[%d]: %s (0x%08lx)", i, fd_desc.description, (unsigned long)fd_desc.pixelformat);
    }

    struct v4l2_format fmt = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .fmt.pix.width = CAPTURE_WIDTH,
        .fmt.pix.height = CAPTURE_HEIGHT,
        .fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565,
    };
    if (ioctl(fd, VIDIOC_S_FMT, &fmt) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed");
        close(fd);
        return ESP_FAIL;
    }
    ioctl(fd, VIDIOC_G_FMT, &fmt);
    ESP_LOGI(TAG, "format: %ux%u, fourcc 0x%08lx, stride %u, image size %u",
             (unsigned)fmt.fmt.pix.width, (unsigned)fmt.fmt.pix.height,
             (unsigned long)fmt.fmt.pix.pixelformat, (unsigned)fmt.fmt.pix.bytesperline,
             (unsigned)fmt.fmt.pix.sizeimage);

    struct v4l2_requestbuffers req = {
        .count = BUFFER_COUNT,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed");
        close(fd);
        return ESP_FAIL;
    }

    uint8_t *buffers[BUFFER_COUNT] = { 0 };
    uint32_t lengths[BUFFER_COUNT] = { 0 };
    for (int i = 0; i < BUFFER_COUNT; i++) {
        struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index = i,
        };
        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed");
            close(fd);
            return ESP_FAIL;
        }
        lengths[i] = buf.length;
        buffers[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
        if (buffers[i] == MAP_FAILED || !buffers[i]) {
            ESP_LOGE(TAG, "mmap failed");
            close(fd);
            return ESP_FAIL;
        }
        if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            close(fd);
            return ESP_FAIL;
        }
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int64_t t_start = esp_timer_get_time();
    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed");
        close(fd);
        return ESP_FAIL;
    }

    esp_err_t ret = ESP_FAIL;
    for (int n = 0; n < WARMUP_FRAMES + 1; n++) {
        struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
        };
        if (ioctl(fd, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed");
            break;
        }
        if (n == 0) {
            ESP_LOGI(TAG, "first frame after %lld ms", (long long)((esp_timer_get_time() - t_start) / 1000));
        }
        if (n == WARMUP_FRAMES) {
            ESP_LOGI(TAG, "captured frame #%d: %u bytes (%lld ms after stream on)", n,
                     (unsigned)buf.bytesused, (long long)((esp_timer_get_time() - t_start) / 1000));
            /* The driver reports bytesperline/sizeimage as 0 here, so derive them. */
            uint32_t stride = fmt.fmt.pix.bytesperline ? fmt.fmt.pix.bytesperline : fmt.fmt.pix.width * 2;
            dump_frame(buffers[buf.index], fmt.fmt.pix.width, fmt.fmt.pix.height, stride);
            ret = ESP_OK;
        }
        if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            break;
        }
    }

    ioctl(fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < BUFFER_COUNT; i++) {
        munmap(buffers[i], lengths[i]);
    }
    close(fd);
    return ret;
}

void app_main(void)
{
    ESP_ERROR_CHECK(camera_init());
    ESP_LOGI(TAG, "camera initialised");

    esp_err_t ret = camera_capture_one();
    ESP_LOGI(TAG, "capture %s", ret == ESP_OK ? "OK" : "FAILED");
}
