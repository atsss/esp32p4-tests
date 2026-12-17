#include "alarm.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ALARM";

#define SAMPLE_RATE     16000
#define STOP_BUTTON_IO  35      /* BOOT button on the ESP32-P4-Function-EV-Board, active low */
#define ALARM_MAX_S     60      /* give up and go quiet after this long */
#define BEEP_HZ         1000
#define BEEP_MS         120
#define BEEP_GAP_MS     100
#define BEEPS           3
#define CYCLE_PAUSE_MS  500     /* silence between repeats of the beep pattern */
#define AMPLITUDE       12000

static alarm_ops_t s_ops;
static int16_t *s_cycle;
static size_t s_cycle_samples;
static volatile bool s_ringing;
static int64_t s_start_us;      /* written before s_ringing, read only by the alarm task */
static int64_t s_next_us;

static void alarm_task(void *arg)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (!s_ringing) {
            continue;
        }
        int64_t now = esp_timer_get_time();
        if ((now - s_start_us) / 1000000 >= ALARM_MAX_S) {
            ESP_LOGW(TAG, "Nobody stopped the alarm in %d s; going quiet", ALARM_MAX_S);
            alarm_stop();
        } else if (gpio_get_level(STOP_BUTTON_IO) == 0) {
            ESP_LOGI(TAG, "Stop button pressed");
            alarm_stop();
        } else if (now >= s_next_us && s_ops.can_play()) {
            s_ops.play(s_cycle, s_cycle_samples);
            s_next_us = now + (int64_t)(s_cycle_samples * 1000000LL / SAMPLE_RATE) + CYCLE_PAUSE_MS * 1000;
        }
    }
}

void alarm_init(const alarm_ops_t *ops)
{
    s_ops = *ops;

    size_t beep = SAMPLE_RATE * BEEP_MS / 1000;
    size_t gap = SAMPLE_RATE * BEEP_GAP_MS / 1000;
    s_cycle_samples = BEEPS * beep + (BEEPS - 1) * gap;
    s_cycle = calloc(s_cycle_samples, sizeof(int16_t));
    assert(s_cycle);
    for (int b = 0; b < BEEPS; b++) {
        int16_t *dst = s_cycle + b * (beep + gap);
        for (size_t i = 0; i < beep; i++) {
            float env = fminf(1.0f, fminf(i, beep - i) / 200.0f);   /* short fade: no clicks */
            dst[i] = (int16_t)(AMPLITUDE * env * sinf(2.0f * (float)M_PI * BEEP_HZ * i / SAMPLE_RATE));
        }
    }

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << STOP_BUTTON_IO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    xTaskCreate(alarm_task, "alarm", 3072, NULL, 3, NULL);
}

void alarm_start(void)
{
    if (s_ringing) {
        return;
    }
    ESP_LOGI(TAG, "Ringing");
    s_start_us = esp_timer_get_time();
    s_next_us = 0;
    s_ringing = true;
}

void alarm_stop(void)
{
    if (!s_ringing) {
        return;
    }
    s_ringing = false;
    s_ops.flush();
    ESP_LOGI(TAG, "Stopped");
}

bool alarm_is_ringing(void)
{
    return s_ringing;
}
