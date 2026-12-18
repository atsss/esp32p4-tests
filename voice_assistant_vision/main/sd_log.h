/* Writes the conversation history (pictures and turn records) to the microSD card.
 *
 * The card is mounted at /sdcard (FAT, SDMMC slot 0 on the ESP32-P4-Function-EV-Board,
 * powered by the on-chip LDO channel 4). All writes happen in a low-priority task fed by a
 * queue, so a slow card never stalls the audio or WebSocket paths. If there is no card, or
 * it fails, logging is switched off with a warning and the assistant keeps working. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

/* Mount the card and start the writer task. The result of the mount is also remembered. */
esp_err_t sd_log_init(void);
bool sd_log_enabled(void);

/* Number of this boot's session folder (s0001, s0002, ...): one more than the highest on the
 * card. The folder is created with the first file written to it. 0 if logging is off. */
unsigned sd_log_session(void);

/* Queue a file for writing (creating missing folders). On success the writer owns `data` and
 * frees it with free() / heap_caps_free() after the write. On failure (queue full, logging
 * off) the data is freed here too, so the caller must never touch it afterwards.
 * append: add to the end of an existing file (used for history.jsonl). */
void sd_log_write(const char *path, void *data, size_t len, bool append);
