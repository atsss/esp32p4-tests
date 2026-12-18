/*
 * The turn logic of voice_assistant_vision: when a picture is taken, when the microphone
 * may be uploaded, and when the assistant goes back to waiting for the wake word. Pure C,
 * no ESP-IDF or FreeRTOS (time is passed in), so it is covered by the host unit tests
 * (voice_assistant_vision/test). The firmware wraps calls in a critical section because
 * several tasks use it.
 *
 *   IDLE       waiting for the wake word; nothing is uploaded and the camera is off.
 *   LISTENING  after the wake word: the camera streams, the microphone is uploaded and the
 *              conversation goes on until nothing has happened for idle_timeout_ms.
 *
 * A fresh picture is taken for EVERY question, not once per wake word: the server does not
 * answer by itself (create_response is off). When it reports that you stopped speaking, the
 * app takes the picture, uploads it and only then asks for the answer:
 *
 *   speech stopped -> vt_on_speech_stopped() = TAKE_PICTURE -> (wait for the camera warm-up)
 *   -> capture + upload -> vt_on_picture() = RESPOND -> response.create
 *
 * Pictures are numbered 1, 2, 3, ... (item ids "cam_1", ...). Before a new picture is
 * uploaded the previous one is deleted from the conversation, so the session holds only the
 * latest picture (and its tokens).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VT_IDLE = 0,
    VT_LISTENING,
} vt_state_t;

typedef enum {
    VT_ACT_NONE = 0,
    VT_ACT_START_LISTENING,     /* wake word accepted: beep, start the camera stream */
    VT_ACT_NOT_READY,           /* wake word heard but the session is not ready */
    VT_ACT_IDLE_TIMEOUT,        /* no activity for idle_timeout_ms: stop the camera, back to IDLE */
    VT_ACT_CONVERSATION_LIMIT,  /* conversation_limit_ms reached: stop the camera, back to IDLE */
    VT_ACT_TAKE_PICTURE,        /* the question ended: take a picture, then call vt_on_picture() */
    VT_ACT_RESPOND,             /* the picture is in: send response.create */
    VT_ACT_RESPOND_NO_PICTURE,  /* the picture failed: send response.create, telling the model */
} vt_action_t;

typedef struct {
    int64_t idle_timeout_ms;        /* LISTENING -> IDLE after this long without activity */
    int64_t conversation_limit_ms;  /* hard cap on one wake-to-IDLE period */
    int64_t beep_ms;                /* the wake beep: microphone audio is kept from this long after the wake word */
    int64_t warmup_ms;              /* after the camera starts, wait this long before the first picture (auto exposure) */
} vt_config_t;

typedef struct {
    vt_config_t cfg;
    vt_state_t state;
    bool session_ready;
    bool picture_pending;           /* a picture was requested and vt_on_picture() has not been called yet */
    int64_t wake_ms;                /* when the wake word was accepted (= when the camera started) */
    int64_t last_activity_ms;
    unsigned picture_count;         /* pictures taken since boot (also the number of the last attempt) */
    unsigned picture_in_session;    /* number of the picture now in the conversation, 0 = none */
} vt_t;

void vt_init(vt_t *vt, const vt_config_t *cfg);

/* The Realtime session became ready / was lost. A new session starts with an empty
 * conversation, so losing it also forgets which picture was in it. */
void vt_set_session_ready(vt_t *vt, bool ready);
void vt_on_disconnect(vt_t *vt);

/* The wake word was detected. VT_ACT_START_LISTENING moves to LISTENING. */
vt_action_t vt_on_wake(vt_t *vt, int64_t now_ms);

/* The server reported the end of the user's question. VT_ACT_TAKE_PICTURE when listening and
 * no picture is already being taken; otherwise VT_ACT_NONE. */
vt_action_t vt_on_speech_stopped(vt_t *vt, int64_t now_ms);

/* How long to wait before the picture so that the camera has been running for warmup_ms
 * (0 once it has). */
int64_t vt_warmup_remaining_ms(const vt_t *vt, int64_t now_ms);

/* Number the next picture will get (1 for the first), and the picture that must be deleted
 * from the conversation before it is uploaded (0 = none). Call between a TAKE_PICTURE and
 * vt_on_picture(). */
unsigned vt_next_picture(const vt_t *vt);
unsigned vt_picture_to_delete(const vt_t *vt);

/* The picture was uploaded (ok) or the capture/upload failed (!ok). Returns RESPOND or
 * RESPOND_NO_PICTURE; VT_ACT_NONE if no picture was pending (for example after a disconnect). */
vt_action_t vt_on_picture(vt_t *vt, int64_t now_ms, bool ok);

/* Something happened (speech, response ...): restart the idle timer. */
void vt_on_activity(vt_t *vt, int64_t now_ms);

/* Periodic check. `busy` = the user is speaking, a reply is being generated or played. The
 * conversation is never ended while a picture is pending. */
vt_action_t vt_tick(vt_t *vt, int64_t now_ms, bool busy);

/* Should microphone audio be collected into the upload buffer now? True from the end of
 * the wake beep while LISTENING. */
bool vt_should_buffer_audio(const vt_t *vt, int64_t now_ms);

/* May collected microphone audio be sent to the server? */
bool vt_may_send_audio(const vt_t *vt);
