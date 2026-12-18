#include "turn_record.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

void tr_init(tr_t *tr)
{
    memset(tr, 0, sizeof(*tr));
    tr->next_turn = 1;
}

static tr_turn_t *find_turn(tr_t *tr, unsigned turn)
{
    for (int i = 0; i < TR_SLOTS; i++) {
        if (tr->slot[i].in_use && tr->slot[i].turn == turn) {
            return &tr->slot[i];
        }
    }
    return NULL;
}

enum { RECEIVING, WAITING_FOR_CREATED };

/* Oldest unfinished turn (lowest number) that is receiving its reply, or still waiting for it. */
static tr_turn_t *oldest_where(tr_t *tr, int which)
{
    tr_turn_t *best = NULL;
    for (int i = 0; i < TR_SLOTS; i++) {
        tr_turn_t *t = &tr->slot[i];
        if (!t->in_use || t->done) {
            continue;
        }
        if ((which == RECEIVING && !t->created) || (which == WAITING_FOR_CREATED && t->created)) {
            continue;
        }
        if (!best || t->turn < best->turn) {
            best = t;
        }
    }
    return best;
}

tr_turn_t *tr_begin(tr_t *tr, const char *question_item_id, int64_t now_ms)
{
    tr_turn_t *slot = NULL;
    for (int i = 0; i < TR_SLOTS && !slot; i++) {
        if (!tr->slot[i].in_use) {
            slot = &tr->slot[i];
        }
    }
    if (!slot) {                                  /* all busy: drop the oldest */
        slot = &tr->slot[0];
        for (int i = 1; i < TR_SLOTS; i++) {
            if (tr->slot[i].turn < slot->turn) {
                slot = &tr->slot[i];
            }
        }
    }
    memset(slot, 0, sizeof(*slot));
    slot->in_use = true;
    slot->turn = tr->next_turn++;
    slot->begin_ms = now_ms;
    slot->first_audio_ms = -1;
    slot->usage = (tr_usage_t){ -1, -1, -1, -1, -1 };
    copy_str(slot->question_item_id, sizeof(slot->question_item_id), question_item_id);
    return slot;
}

void tr_set_picture(tr_t *tr, unsigned turn, bool ok, unsigned number, size_t jpeg_bytes, int ready_ms)
{
    tr_turn_t *t = find_turn(tr, turn);
    if (!t) {
        return;
    }
    t->picture_tried = true;
    t->picture_ok = ok;
    t->picture_number = number;
    t->picture_bytes = jpeg_bytes;
    t->picture_ready_ms = ready_ms;
}

void tr_on_response_created(tr_t *tr)
{
    tr_turn_t *t = oldest_where(tr, WAITING_FOR_CREATED);
    if (t) {
        t->created = true;
    }
}

void tr_on_answer_delta(tr_t *tr, const char *text)
{
    tr_turn_t *t = oldest_where(tr, RECEIVING);
    if (!t || !text) {
        return;
    }
    size_t len = strlen(t->answer);
    size_t add = strlen(text);
    if (len + add >= sizeof(t->answer)) {
        add = sizeof(t->answer) - 1 - len;
        t->answer_truncated = true;
    }
    memcpy(t->answer + len, text, add);
    t->answer[len + add] = '\0';
}

void tr_on_first_audio(tr_t *tr, int64_t now_ms)
{
    tr_turn_t *t = oldest_where(tr, RECEIVING);
    if (t && t->first_audio_ms < 0) {
        t->first_audio_ms = (int)(now_ms - t->begin_ms);
    }
}

void tr_on_response_done(tr_t *tr, const char *status, const tr_usage_t *usage, int64_t now_ms)
{
    tr_turn_t *t = oldest_where(tr, RECEIVING);
    if (!t) {
        return;
    }
    t->done = true;
    t->done_ms = now_ms;
    copy_str(t->status, sizeof(t->status), status && status[0] ? status : "unknown");
    if (usage) {
        t->usage = *usage;
    }
}

void tr_on_question(tr_t *tr, const char *item_id, const char *text)
{
    if (!item_id || !item_id[0]) {
        return;
    }
    for (int i = 0; i < TR_SLOTS; i++) {
        tr_turn_t *t = &tr->slot[i];
        if (t->in_use && strcmp(t->question_item_id, item_id) == 0) {
            t->question_known = true;
            if (text) {
                copy_str(t->question, sizeof(t->question), text);
            } else {
                t->question_failed = true;
            }
            return;
        }
    }
}

void tr_abort_all(tr_t *tr, const char *status, int64_t now_ms)
{
    for (int i = 0; i < TR_SLOTS; i++) {
        tr_turn_t *t = &tr->slot[i];
        if (t->in_use && !t->done) {
            t->done = true;
            t->done_ms = now_ms;
            copy_str(t->status, sizeof(t->status), status);
        }
    }
}

bool tr_take_finished(tr_t *tr, int64_t now_ms, tr_turn_t *out)
{
    tr_turn_t *best = NULL;
    for (int i = 0; i < TR_SLOTS; i++) {
        tr_turn_t *t = &tr->slot[i];
        if (!t->in_use) {
            continue;
        }
        if (!t->done && now_ms - t->begin_ms >= TR_STALE_MS) {
            t->done = true;
            t->done_ms = now_ms;
            copy_str(t->status, sizeof(t->status), "incomplete");
        }
        bool ready = t->done && (t->question_known || now_ms - t->done_ms >= TR_QUESTION_WAIT_MS);
        if (ready && (!best || t->turn < best->turn)) {
            best = t;
        }
    }
    if (!best) {
        return false;
    }
    *out = *best;
    best->in_use = false;
    return true;
}

static void add_int_or_null(cJSON *obj, const char *key, int v)
{
    if (v < 0) {
        cJSON_AddNullToObject(obj, key);
    } else {
        cJSON_AddNumberToObject(obj, key, v);
    }
}

char *tr_to_json(const tr_turn_t *t, unsigned session, const char *time_iso, const char *dir)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return NULL;
    }
    cJSON_AddNumberToObject(o, "session", session);
    cJSON_AddNumberToObject(o, "turn", t->turn);
    if (time_iso && time_iso[0]) {
        cJSON_AddStringToObject(o, "time", time_iso);
    } else {
        cJSON_AddNullToObject(o, "time");
    }
    if (dir) {
        cJSON_AddStringToObject(o, "dir", dir);
    }
    if (t->question_known && !t->question_failed) {
        cJSON_AddStringToObject(o, "question", t->question);
    } else {
        cJSON_AddNullToObject(o, "question");
        cJSON_AddStringToObject(o, "question_note", t->question_failed ? "transcription failed" : "transcription not received");
    }
    cJSON_AddStringToObject(o, "answer", t->answer);
    if (t->answer_truncated) {
        cJSON_AddBoolToObject(o, "answer_truncated", true);
    }
    cJSON_AddStringToObject(o, "status", t->status);

    if (t->picture_tried && t->picture_ok) {
        cJSON *p = cJSON_AddObjectToObject(o, "picture");
        cJSON_AddStringToObject(p, "file", "frame.jpg");
        char id[24];
        snprintf(id, sizeof(id), "cam_%u", t->picture_number);
        cJSON_AddStringToObject(p, "item_id", id);
        cJSON_AddNumberToObject(p, "bytes", (double)t->picture_bytes);
        cJSON_AddNumberToObject(p, "ready_ms", t->picture_ready_ms);
    } else {
        cJSON_AddNullToObject(o, "picture");
    }
    add_int_or_null(o, "first_audio_ms", t->first_audio_ms);
    cJSON *u = cJSON_AddObjectToObject(o, "usage");
    add_int_or_null(u, "input", t->usage.input);
    add_int_or_null(u, "image", t->usage.image);
    add_int_or_null(u, "audio", t->usage.audio);
    add_int_or_null(u, "text", t->usage.text);
    add_int_or_null(u, "output", t->usage.output);

    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

void tr_turn_dir_name(char *out, size_t cap, unsigned turn)
{
    snprintf(out, cap, "t%04u", turn);
}

size_t tr_path(char *out, size_t cap, unsigned session, unsigned turn, const char *file)
{
    int n;
    if (turn == 0) {
        n = snprintf(out, cap, TR_ROOT "/s%04u", session);
    } else if (file && file[0]) {
        n = snprintf(out, cap, TR_ROOT "/s%04u/t%04u/%s", session, turn, file);
    } else {
        n = snprintf(out, cap, TR_ROOT "/s%04u/t%04u", session, turn);
    }
    return n < 0 ? 0 : (size_t)n;
}

int tr_parse_session_dir(const char *name)
{
    if (!name || name[0] != 's' || strlen(name) < 5) {
        return -1;
    }
    int v = 0;
    for (const char *p = name + 1; *p; p++) {
        if (*p < '0' || *p > '9' || v > 99999) {
            return -1;
        }
        v = v * 10 + (*p - '0');
    }
    return v;
}

bool tr_format_time(char *out, size_t cap, time_t t)
{
    if (cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (t < 1700000000) {
        return false;
    }
    struct tm tm;
    if (!gmtime_r(&t, &tm)) {
        return false;
    }
    snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    return true;
}
