/* Turn records: what was asked, what was answered, which tools were called, which picture was used.
 *
 * Pure C, no ESP-IDF dependency, so it is unit-tested on the host. The firmware feeds it the
 * Realtime API events; finished turns come out as JSON and are written to the SD card by
 * sd_log.c. Several turns can be in flight at once (the transcription of a question often
 * arrives after the answer started, and a barge-in starts a new turn before the old reply is
 * reported as cancelled), so records live in a few slots and are matched by item id or in
 * order (responses are strictly one at a time).
 *
 * A turn can have several responses: when the model calls a tool, the first response ends
 * with the function call and a second one (after function_call_output + response.create)
 * speaks the answer. Both belong to one turn: the answer text comes from the last response,
 * usage is summed, the status is the one of the last response. Tool calls are matched to
 * their result by call id. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TR_SLOTS            4
#define TR_ID_MAX           48
#define TR_STATUS_MAX       24
#define TR_QUESTION_MAX     512
#define TR_ANSWER_MAX       1536
#define TR_TOOLS_MAX        4       /* tool calls kept per turn; more are only counted */
#define TR_TOOL_NAME_MAX    48
#define TR_TOOL_ARGS_MAX    256
#define TR_TOOL_RESULT_MAX  384
#define TR_QUESTION_WAIT_MS 8000    /* after the reply is done, wait this long for the question text */
#define TR_STALE_MS         90000   /* a turn without a finished reply after this long is written as "incomplete" */

#define TR_ROOT             "/sdcard/vision"

typedef struct {
    int input, image, audio, text, output;   /* token counts, -1 = not reported */
} tr_usage_t;

typedef struct {
    char call_id[TR_ID_MAX];
    char name[TR_TOOL_NAME_MAX];         /* "camera__look" */
    char args[TR_TOOL_ARGS_MAX];         /* the arguments string as the model sent it */
    bool args_truncated;
    bool finished;                       /* the result arrived; false = still running or never reported */
    bool ok;
    char result[TR_TOOL_RESULT_MAX];
    bool result_truncated;
} tr_tool_t;

typedef struct {
    bool in_use;
    unsigned turn;                       /* 1, 2, 3 ... within this boot */
    int64_t begin_ms;                    /* end of the question (speech_stopped), uptime */
    time_t wall_time;                    /* wall clock at that moment, set by the caller (0 = clock not set) */
    int64_t done_ms;
    char question_item_id[TR_ID_MAX];
    char question[TR_QUESTION_MAX];
    bool question_known;                 /* the transcription arrived, or failed */
    bool question_failed;
    char answer[TR_ANSWER_MAX];
    bool answer_truncated;
    bool created;                        /* response.created seen for the response being received */
    bool awaiting_followup;              /* a response ended with tool calls; the answer response is still to come */
    int responses;                       /* responses finished so far */
    bool done;                           /* the last response is done (or the turn was aborted) */
    char status[TR_STATUS_MAX];          /* completed, cancelled, failed, incomplete, ... */
    tr_tool_t tools[TR_TOOLS_MAX];
    int n_tools;                         /* stored in tools[] */
    int tools_dropped;                   /* calls beyond TR_TOOLS_MAX */
    bool picture_tried;                  /* camera__look ran in this turn */
    bool picture_ok;
    unsigned picture_number;             /* camera item id is cam_<number> */
    size_t picture_bytes;                /* JPEG size */
    int picture_ready_ms;                /* end of the question -> picture in the conversation */
    int first_audio_ms;                  /* end of the question -> first reply audio, -1 = none */
    tr_usage_t usage;
} tr_turn_t;

typedef struct {
    tr_turn_t slot[TR_SLOTS];
    unsigned next_turn;
    unsigned last_tool_turn;             /* turn of the latest response that ended with tool calls */
} tr_t;

void tr_init(tr_t *tr);

/* A question ended and a reply will be requested. item_id is the user item id (may be NULL).
 * The oldest slot is reused if all are busy. */
tr_turn_t *tr_begin(tr_t *tr, const char *question_item_id, int64_t now_ms);
void tr_set_picture(tr_t *tr, unsigned turn, bool ok, unsigned number, size_t jpeg_bytes, int ready_ms);

/* Reply events. They apply to the oldest turn waiting for / receiving a reply. */
void tr_on_response_created(tr_t *tr);   /* starts a fresh answer text: only the last response's counts */
void tr_on_answer_delta(tr_t *tr, const char *text);
void tr_on_first_audio(tr_t *tr, int64_t now_ms);
/* tool_calls: number of function calls the firmware queued from this response. A completed
 * response with tool calls does not end the turn: its usage is added and the turn waits for
 * the answer response. Any other response is the last one of the turn. */
void tr_on_response_done(tr_t *tr, const char *status, const tr_usage_t *usage, int tool_calls, int64_t now_ms);

/* Tool calls of the response that has just been reported by tr_on_response_done() with
 * tool_calls > 0. Call once per function call, then tr_on_tool_result() when it has run. */
void tr_on_tool_call(tr_t *tr, const char *call_id, const char *name, const char *args);
void tr_on_tool_result(tr_t *tr, const char *call_id, bool ok, const char *result);
/* The turn a call id belongs to, 0 if unknown (or already written). */
unsigned tr_turn_of_call(const tr_t *tr, const char *call_id);

/* The transcription of a question. text == NULL: the transcription failed. */
void tr_on_question(tr_t *tr, const char *item_id, const char *text);

/* Connection lost or similar: mark every unfinished turn as done with this status. */
void tr_abort_all(tr_t *tr, const char *status, int64_t now_ms);

/* Copy one finished turn to *out and free its slot (oldest first). A turn is finished when
 * its reply is done and the question text arrived (or TR_QUESTION_WAIT_MS passed). Turns
 * that never got a reply end as "incomplete" after TR_STALE_MS. Returns false if none. */
bool tr_take_finished(tr_t *tr, int64_t now_ms, tr_turn_t *out);

/* Compact one-line JSON for the turn; malloc'd, free() it. time_iso and dir may be NULL. */
char *tr_to_json(const tr_turn_t *t, unsigned session, const char *time_iso, const char *dir);

/* "t0007" */
void tr_turn_dir_name(char *out, size_t cap, unsigned turn);
/* "/sdcard/vision/s0002/t0007/frame.jpg"; file == NULL gives the turn directory,
 * turn == 0 gives the session directory (and file is then ignored). Returns the length
 * that would have been written, like snprintf. */
size_t tr_path(char *out, size_t cap, unsigned session, unsigned turn, const char *file);
/* "s0002" -> 2; anything else -> -1 */
int tr_parse_session_dir(const char *name);
/* "2026-12-18T10:30:45Z"; false (and out = "") when the clock is not set (before 2023-11). */
bool tr_format_time(char *out, size_t cap, time_t t);

#ifdef __cplusplus
}
#endif
