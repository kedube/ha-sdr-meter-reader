/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The decoders take what an Airspy sends: real 12-bit samples, with the frequency it is
 * tuned to at a quarter of the sample rate. An RTL-SDR sends pairs of I and Q with 8 bits
 * each, and that frequency at zero. This turns 2.4 million such pairs a second into 6
 * million real samples, as from an Airspy with 3 MHz bandwidth.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define IQ_RATE 2400000u      /* pairs per second */
#define IQ_REAL_RATE 6000000u /* samples per second */
#define IQ_GROUP 32           /* bytes of I and Q that make IQ_GROUP_REAL samples */
#define IQ_GROUP_REAL 40

#define IQ_TAPS 16
#define IQ_PATTERN 20  /* outputs until everything repeats: 8 pairs, 5 full turns */
#define IQ_CHUNK 512   /* pairs at once */

typedef struct {
    int16_t taps[IQ_PATTERN][IQ_TAPS];
    int16_t i[IQ_TAPS - 1 + IQ_CHUNK], q[IQ_TAPS - 1 + IQ_CHUNK]; /* starts with the end of the chunk before */
} iq_to_real_t;

void iq_to_real_init(iq_to_real_t *c);

/**
 * Converts whole groups; a rest is dropped. Writes 12-bit samples around 2048 to `out`,
 * which needs room for bytes / IQ_GROUP * IQ_GROUP_REAL of them, and returns how many. Adds
 * the number of input bytes at the limits of the converter to `clipped`.
 */
size_t iq_to_real(iq_to_real_t *c, const uint8_t *in, size_t bytes, uint16_t *out, uint32_t *clipped);
