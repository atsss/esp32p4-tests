#pragma once

#include <stdbool.h>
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
 * Start streaming. A background task then keeps the newest frame, so camera_stream_grab()
 * returns a frame that is at most one frame old, in milliseconds, without waiting for
 * auto exposure to start again. Streaming uses power and memory bandwidth, so call
 * camera_stream_stop() when no pictures are needed. Does nothing if already streaming.
 */
esp_err_t camera_stream_start(void);

/** Stop streaming and free the frame buffers. Does nothing if not streaming. */
void camera_stream_stop(void);

bool camera_stream_running(void);

/**
 * Copy the newest frame (CAMERA_FRAME_BYTES, RGB565) into `dst`. Waits up to `timeout_ms`
 * for the first frame after camera_stream_start(). Returns ESP_ERR_INVALID_STATE if the
 * stream is not running and ESP_ERR_TIMEOUT if no frame arrived.
 */
esp_err_t camera_stream_grab(uint8_t *dst, uint32_t timeout_ms);
