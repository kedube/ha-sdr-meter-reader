/* SPDX-License-Identifier: Apache-2.0
 *
 * Whether iq_to_real.c puts each frequency where the decoders look for it, as strong as it was. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/app/iq_to_real.h"

#define PAIRS 48000 /* 20 ms */
#define AMPLITUDE 100.0

static uint8_t s_in[2 * PAIRS];
static uint16_t s_out[PAIRS / 2 * 5], s_parts[PAIRS / 2 * 5];

/* A tone `hz` above the frequency that the stick is tuned to. */
static size_t convert(double hz, double amplitude)
{
    static iq_to_real_t c;
    uint32_t clipped = 0;
    for (int n = 0; n < PAIRS; n++) {
        const double phase = 2 * M_PI * hz / IQ_RATE * n;
        s_in[2 * n] = (uint8_t)fmin(255, fmax(0, lround(127.5 + amplitude * cos(phase))));
        s_in[2 * n + 1] = (uint8_t)fmin(255, fmax(0, lround(127.5 + amplitude * sin(phase))));
    }
    iq_to_real_init(&c);
    const size_t count = iq_to_real(&c, s_in, sizeof(s_in), s_out, &clipped);
    assert((clipped > 0) == (amplitude > 127));
    /* It must not matter how the samples are divided up. */
    iq_to_real_init(&c);
    size_t at = 0, made = 0;
    for (size_t groups = 1; at < sizeof(s_in); groups = groups * 7 % 61 + 1) {
        const size_t left = sizeof(s_in) - at, bytes = groups * IQ_GROUP < left ? groups * IQ_GROUP : left;
        made += iq_to_real(&c, s_in + at, bytes, s_parts + made, &clipped);
        at += bytes;
    }
    assert(made == count && !memcmp(s_out, s_parts, count * sizeof(s_out[0])));
    return count;
}

/* Amplitude at a frequency from 0 to 3 MHz, in parts of a full-scale sine. */
static double amplitude_at(double hz, size_t count)
{
    double re = 0, im = 0, sum = 0;
    for (size_t n = 200; n < count; n++) {
        const double window = 1 - cos(2 * M_PI * (n - 200) / (count - 200)), phase = 2 * M_PI * hz / IQ_REAL_RATE * n;
        re += window * (s_out[n] - 2048) * cos(phase);
        im += window * (s_out[n] - 2048) * sin(phase);
        sum += window;
    }
    return 2 * hypot(re, im) / sum / 2048;
}

int main(void)
{
    const double middle = IQ_REAL_RATE / 4.0;
    for (double khz = -1000; khz <= 1000; khz += 62.5) {
        const size_t count = convert(khz * 1e3 + 130, AMPLITUDE);
        assert(count == sizeof(s_out) / sizeof(s_out[0]));
        const double there = 20 * log10(amplitude_at(middle + khz * 1e3 + 130, count) / (AMPLITUDE / 127.5));
        /* Copies would be 2.4 MHz away. Mirrored ones are what a mistake with I and Q makes. */
        double worst = 0;
        for (int k = -1; k <= 1; k += 2) {
            const double copy = fabs(middle + khz * 1e3 + 130 + k * (double)IQ_RATE);
            worst = fmax(worst, copy < middle * 2 ? amplitude_at(copy, count) : 0);
        }
        worst = fabs(khz) > 10 ? fmax(worst, amplitude_at(middle - khz * 1e3 - 130, count)) : worst;
        const double copies = 20 * log10(worst / (AMPLITUDE / 127.5) + 1e-9);
        if (fabs(khz) == 1000 || !khz) {
            printf("%+5.0f kHz: %+.2f dB, the strongest copy %.0f dB\n", khz, there, copies);
        }
        assert(fabs(there) < (fabs(khz) > 900 ? 1.0 : 0.3));
        assert(copies < -35);
    }
    for (size_t n = convert(1000, 400); n--;) { /* far too strong: stays within 12 bits */
        assert(s_out[n] <= 4095);
    }
    puts("ok");
    return 0;
}
