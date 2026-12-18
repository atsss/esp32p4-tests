#include "vision_turn.h"

#include <string.h>

void vt_init(vt_t *vt, const vt_config_t *cfg)
{
    memset(vt, 0, sizeof(*vt));
    vt->cfg = *cfg;
    vt->state = VT_IDLE;
}

void vt_set_session_ready(vt_t *vt, bool ready)
{
    vt->session_ready = ready;
}

void vt_on_disconnect(vt_t *vt)
{
    vt->session_ready = false;
    vt->state = VT_IDLE;
    vt->picture_pending = false;
    vt->picture_in_session = 0;   /* the next session starts with an empty conversation */
}

vt_action_t vt_on_wake(vt_t *vt, int64_t now_ms)
{
    if (vt->state != VT_IDLE) {
        return VT_ACT_NONE;
    }
    if (!vt->session_ready) {
        return VT_ACT_NOT_READY;
    }
    vt->state = VT_LISTENING;
    vt->picture_pending = false;
    vt->wake_ms = now_ms;
    vt->last_activity_ms = now_ms;
    return VT_ACT_START_LISTENING;
}

vt_action_t vt_on_speech_stopped(vt_t *vt, int64_t now_ms)
{
    if (vt->state != VT_LISTENING || vt->picture_pending) {
        return VT_ACT_NONE;
    }
    vt->picture_pending = true;
    vt->last_activity_ms = now_ms;
    return VT_ACT_TAKE_PICTURE;
}

int64_t vt_warmup_remaining_ms(const vt_t *vt, int64_t now_ms)
{
    int64_t remaining = vt->wake_ms + vt->cfg.warmup_ms - now_ms;
    return remaining > 0 ? remaining : 0;
}

unsigned vt_next_picture(const vt_t *vt)
{
    return vt->picture_count + 1;
}

unsigned vt_picture_to_delete(const vt_t *vt)
{
    return vt->picture_in_session;
}

vt_action_t vt_on_picture(vt_t *vt, int64_t now_ms, bool ok)
{
    if (!vt->picture_pending) {
        return VT_ACT_NONE;
    }
    vt->picture_pending = false;
    /* The previous picture is deleted before the new one is uploaded, so it is gone even
     * if the new upload fails. */
    unsigned number = vt->picture_count + 1;
    vt->picture_count = number;
    vt->picture_in_session = ok ? number : 0;
    vt->last_activity_ms = now_ms;
    return ok ? VT_ACT_RESPOND : VT_ACT_RESPOND_NO_PICTURE;
}

void vt_on_activity(vt_t *vt, int64_t now_ms)
{
    vt->last_activity_ms = now_ms;
}

vt_action_t vt_tick(vt_t *vt, int64_t now_ms, bool busy)
{
    if (vt->state != VT_LISTENING || vt->picture_pending) {
        return VT_ACT_NONE;
    }
    if (!busy && now_ms - vt->last_activity_ms > vt->cfg.idle_timeout_ms) {
        vt->state = VT_IDLE;
        return VT_ACT_IDLE_TIMEOUT;
    }
    if (now_ms - vt->wake_ms > vt->cfg.conversation_limit_ms) {
        vt->state = VT_IDLE;
        return VT_ACT_CONVERSATION_LIMIT;
    }
    return VT_ACT_NONE;
}

bool vt_should_buffer_audio(const vt_t *vt, int64_t now_ms)
{
    return vt->session_ready && vt->state == VT_LISTENING && now_ms - vt->wake_ms >= vt->cfg.beep_ms;
}

bool vt_may_send_audio(const vt_t *vt)
{
    return vt->session_ready && vt->state == VT_LISTENING;
}
