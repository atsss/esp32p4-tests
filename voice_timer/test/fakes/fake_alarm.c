/* Fake of alarm.c: records calls instead of beeping. Real alarm.c needs FreeRTOS and GPIO. */
#include "alarm.h"
#include "fake_alarm.h"

static int s_starts, s_stops;
static bool s_ringing;

void alarm_init(const alarm_ops_t *ops) { (void)ops; }
void alarm_start(void) { s_starts++; s_ringing = true; }
void alarm_stop(void) { s_stops++; s_ringing = false; }
bool alarm_is_ringing(void) { return s_ringing; }

void fake_alarm_reset(void) { s_starts = s_stops = 0; s_ringing = false; }
int fake_alarm_start_count(void) { return s_starts; }
int fake_alarm_stop_count(void) { return s_stops; }
void fake_alarm_set_ringing(bool ringing) { s_ringing = ringing; }
