#include "wav.h"

#include <string.h>

#include "esp_log.h"

static const char *TAG = "WAV";

static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

esp_err_t wav_parse(const uint8_t *buf, size_t len, wav_info_t *info)
{
    if (len < 12 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
        ESP_LOGE(TAG, "Not a RIFF/WAVE file");
        return ESP_ERR_INVALID_ARG;
    }

    bool have_fmt = false;
    size_t pos = 12;
    /* Walk the chunks: each is 4-byte id, 4-byte size, payload (padded to even). */
    while (pos + 8 <= len) {
        const uint8_t *chunk = buf + pos;
        uint32_t size = rd32(chunk + 4);
        const uint8_t *payload = chunk + 8;
        size_t avail = len - pos - 8;

        if (memcmp(chunk, "fmt ", 4) == 0 && size >= 16 && avail >= 16) {
            uint16_t format = rd16(payload);
            if (format != 1) {  /* 1 = PCM */
                ESP_LOGE(TAG, "Unsupported WAV format tag %u (need PCM)", format);
                return ESP_ERR_NOT_SUPPORTED;
            }
            info->channels = rd16(payload + 2);
            info->sample_rate = rd32(payload + 4);
            info->bits_per_sample = rd16(payload + 14);
            have_fmt = true;
        } else if (memcmp(chunk, "data", 4) == 0) {
            if (!have_fmt) {
                ESP_LOGE(TAG, "data chunk before fmt chunk");
                return ESP_ERR_INVALID_STATE;
            }
            info->data = payload;
            info->data_len = size < avail ? size : avail;  /* tolerate truncated files */
            return ESP_OK;
        }
        pos += 8 + size + (size & 1);
    }

    ESP_LOGE(TAG, "No data chunk found");
    return ESP_ERR_NOT_FOUND;
}
