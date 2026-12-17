#include "resample.h"

void resample_up_init(resample_up_t *st)
{
    st->prev = 0;
}

size_t resample_16k_to_24k(resample_up_t *st, const int16_t *in, size_t n_in, int16_t *out)
{
    /* Output i sits at input position i * 2 / 3. Use z[0] = previous block's last
     * sample and z[k + 1] = in[k], so that position p lies between z[p] and z[p + 1]
     * and no look-ahead into the next block is needed (one sample, 62 us, of delay). */
    size_t n_out = n_in * 3 / 2;
    for (size_t i = 0; i < n_out; i++) {
        size_t num = i * 2;
        size_t idx = num / 3;
        int rem = (int)(num % 3);
        int32_t a = (idx == 0) ? st->prev : in[idx - 1];
        int32_t b = in[idx];
        out[i] = (int16_t)((a * (3 - rem) + b * rem) / 3);
    }
    if (n_in > 0) {
        st->prev = in[n_in - 1];
    }
    return n_out;
}

void resample_down_init(resample_down_t *st)
{
    st->x1 = st->x2 = 0;
    st->f_prev = 0;
    st->rel = 2;
}

size_t resample_24k_to_16k(resample_down_t *st, const int16_t *in, size_t n_in, int16_t *out)
{
    size_t n_out = 0;
    for (size_t n = 0; n < n_in; n++) {
        int32_t x = in[n];
        /* 3-tap low-pass [1 2 1] / 4 against aliasing, then linear interpolation. */
        int32_t f = (st->x2 + 2 * st->x1 + x) / 4;
        st->x2 = st->x1;
        st->x1 = x;

        /* Outputs are every 1.5 input samples = every 3 half samples. rel is the
         * position of the next output inside the interval (f_prev, f), in half samples. */
        while (st->rel < 2) {
            out[n_out++] = (int16_t)(st->rel == 0 ? st->f_prev : (st->f_prev + f) / 2);
            st->rel += 3;
        }
        st->rel -= 2;
        st->f_prev = f;
    }
    return n_out;
}
