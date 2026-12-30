/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * From 2.4 to 12 MS/s by adding zeros, a low-pass that removes the copies of the spectrum
 * this makes, every second sample of that, and a shift up by a quarter of the new rate:
 *
 *   out[n] = Re(z[n] * j^n) = I, -Q, -I, Q, I, ...
 *
 * So each output needs only I or only Q, and only those taps that do not meet a zero.
 */
#include "iq_to_real.h"

#include <math.h>
#include <string.h>

#define UP 5
#define DOWN 2
#define CUTOFF 1.2 /* MHz, half of what comes in */
#define SHIFT 11

/* Kaiser window: about 50 dB less outside. */
static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 30; k++) {
        term *= (x / 2 / k) * (x / 2 / k);
        sum += term;
    }
    return sum;
}

void iq_to_real_init(iq_to_real_t *c)
{
    enum { LENGTH = UP * IQ_TAPS };
    const double beta = 4.5, middle = (LENGTH - 1) / 2.0;
    double h[LENGTH], sum = 0;
    for (int n = 0; n < LENGTH; n++) {
        const double t = n - middle, x = 2 * M_PI * CUTOFF / (IQ_RATE / 1e6 * UP) * t;
        h[n] = sin(x) / x * bessel(beta * sqrt(1 - t / middle * t / middle)); /* t is never 0 */
        sum += h[n];
    }
    memset(c, 0, sizeof(*c));
    /* The input goes from -255 to 255 and the output from -2047 to 2047. */
    const double scale = 2047.0 / 255 * (1 << SHIFT) * UP / sum;
    for (int n = 0; n < IQ_PATTERN; n++) {
        const int sign = (n & 3) == 1 || (n & 3) == 2 ? -1 : 1;
        for (int k = 0; k < IQ_TAPS; k++) { /* the newest input is the last one */
            c->taps[n][IQ_TAPS - 1 - k] = (int16_t)lround(sign * scale * h[n * DOWN % UP + k * UP]);
        }
    }
}

static inline uint16_t filter(const int16_t *taps, const int16_t *x)
{
    int32_t sum = 0;
    for (int k = 0; k < IQ_TAPS; k++) {
        sum += taps[k] * x[k];
    }
    sum = (sum + (1 << (SHIFT - 1))) >> SHIFT;
    return (uint16_t)(2048 + (sum < -2048 ? -2048 : sum > 2047 ? 2047 : sum));
}

size_t iq_to_real(iq_to_real_t *c, const uint8_t *in, size_t bytes, uint16_t *out, uint32_t *clipped)
{
    enum { BEFORE = IQ_TAPS - 1, PAIRS = IQ_PATTERN * DOWN / UP };
    const uint16_t *const start = out;
    for (size_t left = bytes / IQ_GROUP * (IQ_GROUP / 2), n; left; left -= n, in += 2 * n) {
        n = left < IQ_CHUNK ? left : IQ_CHUNK;
        uint32_t limits = 0;
        for (size_t k = 0; k < n; k++) {
            const uint8_t i = in[2 * k], q = in[2 * k + 1];
            c->i[BEFORE + k] = (int16_t)(2 * i - 255); /* the middle is 127.5 */
            c->q[BEFORE + k] = (int16_t)(2 * q - 255);
            limits += (i == 0) + (i == 255) + (q == 0) + (q == 255);
        }
        *clipped += limits;
        for (size_t k = 0; k < n; k += PAIRS) {
            for (int o = 0; o < IQ_PATTERN; o++) {
                *out++ = filter(c->taps[o], (o & 1 ? c->q : c->i) + k + o * DOWN / UP);
            }
        }
        memmove(c->i, c->i + n, BEFORE * sizeof(c->i[0]));
        memmove(c->q, c->q + n, BEFORE * sizeof(c->q[0]));
    }
    return (size_t)(out - start);
}
