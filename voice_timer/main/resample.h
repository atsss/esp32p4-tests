/*
 * Tiny streaming sample-rate converters for 16-bit mono PCM, between the 16 kHz
 * used by the esp-sr audio front end and the 24 kHz used by the OpenAI Realtime API.
 * Linear interpolation (plus a short low-pass filter when decimating) is enough
 * for speech.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* 16 kHz -> 24 kHz. Process blocks with an EVEN number of input samples; each
 * block of n_in samples produces exactly n_in * 3 / 2 output samples. */
typedef struct {
    int16_t prev;   /* last input sample of the previous block */
} resample_up_t;

void resample_up_init(resample_up_t *st);
size_t resample_16k_to_24k(resample_up_t *st, const int16_t *in, size_t n_in, int16_t *out);

/* 24 kHz -> 16 kHz. Any block length; the converter keeps its phase between
 * calls. Produces 2 output samples for every 3 input samples (on average). */
typedef struct {
    int32_t x1, x2;   /* previous two input samples (for the low-pass filter) */
    int32_t f_prev;   /* previous filtered sample */
    int rel;          /* position of the next output, in half samples */
} resample_down_t;

void resample_down_init(resample_down_t *st);
/* out must have room for n_in * 2 / 3 + 2 samples. Returns the number written. */
size_t resample_24k_to_16k(resample_down_t *st, const int16_t *in, size_t n_in, int16_t *out);
