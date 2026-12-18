#include "image_message.h"

#include <stdio.h>
#include <string.h>

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static const char PREFIX_BEFORE_ID[] = "{\"type\":\"conversation.item.create\",\"item\":{";
static const char ID_FIELD_BEGIN[] = "\"id\":\"";
static const char ID_FIELD_END[] = "\",";
static const char PREFIX_AFTER_ID[] =
    "\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_image\","
    "\"image_url\":\"data:image/jpeg;base64,";
static const char SUFFIX[] = "\"}]}}";

size_t image_base64_len(size_t n)
{
    return 4 * ((n + 2) / 3);
}

size_t image_base64_encode(const unsigned char *in, size_t n, char *out)
{
    size_t o = 0;
    size_t i = 0;
    for (; i + 3 <= n; i += 3) {
        unsigned v = (unsigned)in[i] << 16 | (unsigned)in[i + 1] << 8 | in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = B64[(v >> 6) & 63];
        out[o++] = B64[v & 63];
    }
    if (n - i == 1) {
        unsigned v = (unsigned)in[i] << 16;
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = '=';
        out[o++] = '=';
    } else if (n - i == 2) {
        unsigned v = (unsigned)in[i] << 16 | (unsigned)in[i + 1] << 8;
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = B64[(v >> 6) & 63];
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

void image_item_id(char *out, size_t cap, unsigned n)
{
    if (cap == 0) {
        return;
    }
    snprintf(out, cap, "cam_%u", n);
}

/* A non-empty id made only of [A-Za-z0-9_], at most 32 characters (the API's id limit). */
static int id_is_valid(const char *id)
{
    size_t len = strlen(id);
    if (len == 0 || len > 32) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        char c = id[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

size_t image_message_len(const char *item_id, size_t jpeg_len)
{
    if (jpeg_len == 0) {
        return 0;
    }
    size_t len = sizeof(PREFIX_BEFORE_ID) - 1 + sizeof(PREFIX_AFTER_ID) - 1 + sizeof(SUFFIX) - 1 +
                 image_base64_len(jpeg_len);
    if (item_id) {
        if (!id_is_valid(item_id)) {
            return 0;
        }
        len += sizeof(ID_FIELD_BEGIN) - 1 + strlen(item_id) + sizeof(ID_FIELD_END) - 1;
    }
    return len;
}

size_t image_message_build(char *out, size_t cap, const char *item_id,
                           const unsigned char *jpeg, size_t jpeg_len)
{
    size_t len = image_message_len(item_id, jpeg_len);
    if (len == 0 || !out || !jpeg || cap < len + 1) {
        return 0;
    }
    char *p = out;
    memcpy(p, PREFIX_BEFORE_ID, sizeof(PREFIX_BEFORE_ID) - 1);
    p += sizeof(PREFIX_BEFORE_ID) - 1;
    if (item_id) {
        memcpy(p, ID_FIELD_BEGIN, sizeof(ID_FIELD_BEGIN) - 1);
        p += sizeof(ID_FIELD_BEGIN) - 1;
        size_t id_len = strlen(item_id);
        memcpy(p, item_id, id_len);
        p += id_len;
        memcpy(p, ID_FIELD_END, sizeof(ID_FIELD_END) - 1);
        p += sizeof(ID_FIELD_END) - 1;
    }
    memcpy(p, PREFIX_AFTER_ID, sizeof(PREFIX_AFTER_ID) - 1);
    p += sizeof(PREFIX_AFTER_ID) - 1;
    p += image_base64_encode(jpeg, jpeg_len, p);
    memcpy(p, SUFFIX, sizeof(SUFFIX));   /* includes the NUL */
    p += sizeof(SUFFIX) - 1;
    return (size_t)(p - out);
}

static const char DELETE_BEFORE_ID[] = "{\"type\":\"conversation.item.delete\",\"item_id\":\"";
static const char DELETE_AFTER_ID[] = "\"}";

size_t image_delete_message_len(const char *item_id)
{
    if (!item_id || !id_is_valid(item_id)) {
        return 0;
    }
    return sizeof(DELETE_BEFORE_ID) - 1 + strlen(item_id) + sizeof(DELETE_AFTER_ID) - 1;
}

size_t image_delete_message_build(char *out, size_t cap, const char *item_id)
{
    if (!out || !item_id || !id_is_valid(item_id)) {
        return 0;
    }
    int n = snprintf(out, cap, "%s%s%s", DELETE_BEFORE_ID, item_id, DELETE_AFTER_ID);
    if (n < 0 || (size_t)n >= cap) {
        if (cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    return (size_t)n;
}

/* Append `s` to out[*pos..cap) as the inside of a JSON string. Returns 0 if it does not fit. */
static int append_escaped(char *out, size_t cap, size_t *pos, const char *s)
{
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        char tmp[8];
        size_t n;
        switch (ch) {
        case '"':  memcpy(tmp, "\\\"", 2); n = 2; break;
        case '\\': memcpy(tmp, "\\\\", 2); n = 2; break;
        case '\n': memcpy(tmp, "\\n", 2); n = 2; break;
        case '\r': memcpy(tmp, "\\r", 2); n = 2; break;
        case '\t': memcpy(tmp, "\\t", 2); n = 2; break;
        default:
            if (ch < 0x20) {
                n = (size_t)snprintf(tmp, sizeof(tmp), "\\u%04x", ch);
            } else {
                tmp[0] = (char)ch;
                n = 1;
            }
        }
        if (*pos + n >= cap) {
            return 0;
        }
        memcpy(out + *pos, tmp, n);
        *pos += n;
    }
    return 1;
}

size_t image_response_message_build(char *out, size_t cap, const char *instructions)
{
    static const char PLAIN[] = "{\"type\":\"response.create\"}";
    static const char WITH_BEGIN[] = "{\"type\":\"response.create\",\"response\":{\"instructions\":\"";
    static const char WITH_END[] = "\"}}";
    if (!out) {
        return 0;
    }
    if (!instructions) {
        if (cap < sizeof(PLAIN)) {
            return 0;
        }
        memcpy(out, PLAIN, sizeof(PLAIN));
        return sizeof(PLAIN) - 1;
    }
    size_t pos = 0;
    if (cap < sizeof(WITH_BEGIN)) {
        return 0;
    }
    memcpy(out, WITH_BEGIN, sizeof(WITH_BEGIN) - 1);
    pos = sizeof(WITH_BEGIN) - 1;
    if (!append_escaped(out, cap, &pos, instructions) || pos + sizeof(WITH_END) > cap) {
        out[0] = '\0';
        return 0;
    }
    memcpy(out + pos, WITH_END, sizeof(WITH_END));
    return pos + sizeof(WITH_END) - 1;
}
