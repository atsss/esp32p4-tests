/* Test-side controls for the fake esp_timer (see stubs/esp_timer.h). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stops every timer and sets the clock to 0. Existing handles stay valid, because
 * production code caches them in statics for the life of the process. */
void fake_esp_timer_reset(void);
/* Moves the clock forward, running the callback of each timer that expires on the way. */
void fake_esp_timer_advance_us(int64_t us);
int fake_esp_timer_running_count(void);
/* Microseconds until the earliest running timer fires, or -1 if none is running. */
int64_t fake_esp_timer_remaining_us(void);

#ifdef __cplusplus
}
#endif
