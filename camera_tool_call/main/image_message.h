/*
 * Building the Realtime API messages that carry a camera picture. Pure C, no ESP-IDF,
 * so it is covered by the host unit tests (voice_assistant_vision/test).
 *
 * The picture goes into the conversation as one user message:
 *   {"type":"conversation.item.create","item":{"id":"cam_3","type":"message","role":"user",
 *    "content":[{"type":"input_image","image_url":"data:image/jpeg;base64,<jpeg>"}]}}
 * An item id chosen by the client lets the app delete that picture later
 * (conversation.item.delete), so old pictures do not pile up in the session.
 */
#pragma once

#include <stddef.h>

/* Number of base64 characters (without a terminating NUL) for `n` input bytes. */
size_t image_base64_len(size_t n);

/* RFC 4648 base64 (with padding). `out` needs image_base64_len(n) + 1 bytes; returns the
 * number of characters written and always NUL terminates. */
size_t image_base64_encode(const unsigned char *in, size_t n, char *out);

/* Id of picture number `n`, e.g. "cam_3". Item ids only use [A-Za-z0-9_] so they never
 * need JSON escaping. */
void image_item_id(char *out, size_t cap, unsigned n);

/* Length (without NUL) of the conversation.item.create message for a JPEG of `jpeg_len`
 * bytes. `item_id` may be NULL (the server then picks an id). Returns 0 for an invalid id
 * or an empty picture. */
size_t image_message_len(const char *item_id, size_t jpeg_len);

/* Build the conversation.item.create message into `out` (`cap` bytes, NUL terminated).
 * Returns its length, or 0 if the arguments are invalid or `cap` is too small. */
size_t image_message_build(char *out, size_t cap, const char *item_id,
                           const unsigned char *jpeg, size_t jpeg_len);

/* Length (without NUL) of the conversation.item.delete message for `item_id`; 0 if the id is invalid. */
size_t image_delete_message_len(const char *item_id);

/* Build the conversation.item.delete message for `item_id`. Returns its length, or 0. */
size_t image_delete_message_build(char *out, size_t cap, const char *item_id);

/* Build the response.create message that asks the model to answer. With `instructions` NULL
 * it is a plain {"type":"response.create"}; otherwise the text (JSON-escaped) replaces the
 * session instructions for this one response. Used when the camera failed, to tell the model
 * not to describe an old picture. Returns the length, or 0 if `cap` is too small. */
size_t image_response_message_build(char *out, size_t cap, const char *instructions);
