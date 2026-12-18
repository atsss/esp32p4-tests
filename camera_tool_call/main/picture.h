/*
 * Taking a picture: newest camera frame -> PPA downscale -> hardware JPEG encode.
 * ESP-IDF only; call camera_init() and camera_stream_start() first.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * Take the newest frame of the running camera stream, scale it by scale_n/16 (multiples of
 * 16 pixels, centre-cropped: 16 = 1280x720, 12 = 960x528, 8 = 640x352) and encode it as JPEG
 * with the given quality (1-100).
 *
 * Returns a PSRAM buffer with the JPEG (free it with heap_caps_free) and its size in
 * `jpeg_len_out`, or NULL on failure. Takes a few tens of milliseconds.
 */
uint8_t *picture_capture_jpeg(int scale_n, int quality, size_t *jpeg_len_out);
