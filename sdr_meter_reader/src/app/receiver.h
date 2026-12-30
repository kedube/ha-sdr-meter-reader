/* SPDX-License-Identifier: Apache-2.0
 *
 * What airspy.c has for both kinds of radio, for rtlsdr.c to use. The rest of the program
 * uses airspy.h. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "amr_decoder.h"

typedef enum {
    RESULT_AGAIN,   /* start over */
    RESULT_ABSENT,  /* no such radio is there */
    RESULT_FAILED,  /* it did not get as far as receiving */
    RESULT_USELESS, /* trying again would not help before something changes */
} result_t;

typedef struct {
    uint32_t freq_hz;
    unsigned gain; /* 0 to RECEIVER_GAIN_MAX */
    bool     bias_tee;
} receiver_tuning_t;

#define RECEIVER_GAIN_MAX 21

/* What is counted from start to end. */
typedef struct {
    int64_t start, busy, logged;
    uint64_t samples;
    uint32_t packets;
    bool measured;
    uint32_t clipped, inspected; /* if `inspected` is not 0, these count instead of what the decoder says */
} period_t;

/** `state` is shown to the user. */
void receiver_set_state(const char *state, bool streaming);
/** What is plugged in, and more about it. */
void receiver_set_device(const char *name, const char *details);
/** Whether the program is about to end. */
bool receiver_stops(void);

/** What to tune to. Changes from now on make receiver_retuned() true. */
receiver_tuning_t receiver_tuning(void);
bool receiver_retuned(void);

/**
 * Everything that was received before is forgotten. The decoders get `adc_rate` samples a
 * second, made from `device_rate` of the radio.
 */
bool receiver_start_decoder(uint32_t adc_rate, amr_format_t format, uint32_t device_rate);
/** Decodes, and measures every 10 seconds. Returns false if the radio should start over. */
bool receiver_take(period_t *p, const void *data, size_t bytes);
