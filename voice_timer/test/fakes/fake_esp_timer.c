#include <stddef.h>

#include "esp_timer.h"
#include "fake_esp_timer.h"

#define POOL_SIZE 8

struct fake_esp_timer {
    esp_timer_cb_t cb;
    void *arg;
    bool used;
    bool running;
    int64_t expiry_us;
};

static struct fake_esp_timer s_pool[POOL_SIZE];
static int64_t s_now_us;

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    if (!args || !args->callback || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int i = 0; i < POOL_SIZE; i++) {
        if (!s_pool[i].used) {
            s_pool[i] = (struct fake_esp_timer){ .cb = args->callback, .arg = args->arg, .used = true };
            *out = &s_pool[i];
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t timeout_us)
{
    if (!t || t->running) {
        return ESP_ERR_INVALID_STATE;   /* same as the real API */
    }
    t->running = true;
    t->expiry_us = s_now_us + (int64_t)timeout_us;
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    if (!t || !t->running) {
        return ESP_ERR_INVALID_STATE;   /* same as the real API */
    }
    t->running = false;
    return ESP_OK;
}

int64_t esp_timer_get_time(void)
{
    return s_now_us;
}

void fake_esp_timer_reset(void)
{
    for (int i = 0; i < POOL_SIZE; i++) {
        s_pool[i].running = false;
    }
    s_now_us = 0;
}

void fake_esp_timer_advance_us(int64_t us)
{
    int64_t target = s_now_us + us;
    for (;;) {
        struct fake_esp_timer *next = NULL;
        for (int i = 0; i < POOL_SIZE; i++) {
            if (s_pool[i].running && s_pool[i].expiry_us <= target &&
                (!next || s_pool[i].expiry_us < next->expiry_us)) {
                next = &s_pool[i];
            }
        }
        if (!next) {
            break;
        }
        s_now_us = next->expiry_us;
        next->running = false;          /* one-shot: clear before the callback, which may re-arm */
        next->cb(next->arg);
    }
    s_now_us = target;
}

int fake_esp_timer_running_count(void)
{
    int n = 0;
    for (int i = 0; i < POOL_SIZE; i++) {
        n += s_pool[i].running;
    }
    return n;
}

int64_t fake_esp_timer_remaining_us(void)
{
    int64_t best = -1;
    for (int i = 0; i < POOL_SIZE; i++) {
        if (s_pool[i].running) {
            int64_t left = s_pool[i].expiry_us - s_now_us;
            if (best < 0 || left < best) {
                best = left;
            }
        }
    }
    return best;
}
