#pragma once

#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

/* Native capture size and format: RGB565, 2 bytes per pixel. */
#define CAMERA_WIDTH       1280
#define CAMERA_HEIGHT      720
#define CAMERA_FRAME_BYTES (CAMERA_WIDTH * CAMERA_HEIGHT * 2)

/**
 * Initialise esp_video for the SC2336 on the MIPI-CSI connector.
 *
 * The camera's SCCB bus is the same I2C bus (GPIO7/GPIO8) as the ES8311 audio codec.
 * Pass the bus handle that the codec already created, or NULL to let esp_video create
 * the bus itself (when no other driver uses those pins).
 */
esp_err_t camera_init(i2c_master_bus_handle_t i2c_bus);

/**
 * Stream for `warmup_frames` + 1 frames (so auto exposure / white balance can settle),
 * copy the last one into `dst` (CAMERA_FRAME_BYTES) and stop streaming.
 */
esp_err_t camera_capture_rgb565(uint8_t *dst, int warmup_frames);
