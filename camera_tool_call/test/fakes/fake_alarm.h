/* Test-side controls for the fake alarm (replaces alarm.c in host tests). */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void fake_alarm_reset(void);
int fake_alarm_start_count(void);
int fake_alarm_stop_count(void);
void fake_alarm_set_ringing(bool ringing);

#ifdef __cplusplus
}
#endif
