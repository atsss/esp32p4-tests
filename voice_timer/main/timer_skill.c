/*
 * Timer skill: one countdown at a time.
 *   timer__set{duration_sec}  start (or restart) the countdown
 *   timer__stop               cancel the countdown and silence the alarm
 * The countdown is a local esp_timer, so it keeps running without Wi-Fi.
 */
#include <stdio.h>

#include "alarm.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "skill.h"

static const char *TAG = "TIMER";

#define MAX_DURATION_SEC (24 * 3600)

static esp_timer_handle_t s_timer;
static volatile bool s_counting;

static void on_expired(void *arg)
{
    s_counting = false;
    ESP_LOGI(TAG, "Time is up");
    alarm_start();
}

static esp_err_t timer_set(const cJSON *args, char *out, size_t out_len)
{
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(args, "duration_sec");
    if (!cJSON_IsNumber(d) || d->valuedouble < 1 || d->valuedouble > MAX_DURATION_SEC) {
        snprintf(out, out_len, "{\"ok\":false,\"error\":\"duration_sec must be between 1 and %d\"}",
                 MAX_DURATION_SEC);
        return ESP_ERR_INVALID_ARG;
    }
    int sec = (int)d->valuedouble;

    if (!s_timer) {
        esp_timer_create_args_t cfg = { .callback = on_expired, .name = "user_timer" };
        esp_err_t err = esp_timer_create(&cfg, &s_timer);
        if (err != ESP_OK) {
            return err;
        }
    }
    esp_timer_stop(s_timer);        /* replaces any running countdown; ESP_ERR_INVALID_STATE if none */
    alarm_stop();
    esp_err_t err = esp_timer_start_once(s_timer, (uint64_t)sec * 1000000ULL);
    if (err != ESP_OK) {
        return err;
    }
    s_counting = true;
    ESP_LOGI(TAG, "Timer set for %d s", sec);
    snprintf(out, out_len, "{\"ok\":true,\"duration_sec\":%d}", sec);
    return ESP_OK;
}

static esp_err_t timer_stop(const cJSON *args, char *out, size_t out_len)
{
    bool was_active = s_counting || alarm_is_ringing();
    if (s_timer) {
        esp_timer_stop(s_timer);
    }
    s_counting = false;
    alarm_stop();
    ESP_LOGI(TAG, "Timer stopped (%s)", was_active ? "was active" : "none was active");
    snprintf(out, out_len, "{\"ok\":true,\"was_active\":%s}", was_active ? "true" : "false");
    return ESP_OK;
}

static const skill_action_t s_actions[] = {
    {
        .name = "set",
        .description = "Start a countdown timer. Call it whenever the user asks to set, start or "
                       "change a timer. Replaces any timer that is already running.",
        .args_schema = "{\"type\":\"object\",\"properties\":{\"duration_sec\":{\"type\":\"integer\","
                       "\"description\":\"Timer length in seconds, e.g. 90 for one and a half minutes.\"}},"
                       "\"required\":[\"duration_sec\"]}",
        .handler = timer_set,
    },
    {
        .name = "stop",
        .description = "Cancel the running timer, or silence the alarm that is ringing. Call it when the "
                       "user asks to stop, cancel or dismiss the timer or the alarm.",
        .args_schema = NULL,
        .handler = timer_stop,
    },
};

const skill_t timer_skill = {
    .name = "timer",
    .actions = s_actions,
    .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
};
