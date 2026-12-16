#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits_per_sample;
    const uint8_t *data;   /* start of PCM data inside the input buffer */
    size_t data_len;       /* length of PCM data in bytes */
} wav_info_t;

/**
 * Parse a RIFF/WAVE buffer. Only uncompressed PCM is supported.
 * `info->data` points into `buf`; nothing is copied.
 */
esp_err_t wav_parse(const uint8_t *buf, size_t len, wav_info_t *info);
