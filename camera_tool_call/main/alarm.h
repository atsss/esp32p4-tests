/*
 * Alarm: a beep pattern that repeats until it is stopped.
 *
 * The alarm does not own the speaker. voice_timer.c gives it three hooks, and the
 * alarm only plays when nothing else is (never over a reply, and never while the
 * user is speaking). It stops when alarm_stop() is called, when the stop button
 * (STOP_BUTTON_IO) is pressed, or after ALARM_MAX_S seconds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool (*can_play)(void);                             /* the speaker is free */
    void (*play)(const int16_t *pcm, size_t samples);   /* queue 16 kHz mono audio */
    void (*flush)(void);                                /* drop queued audio now */
} alarm_ops_t;

void alarm_init(const alarm_ops_t *ops);
void alarm_start(void);
void alarm_stop(void);
bool alarm_is_ringing(void);
