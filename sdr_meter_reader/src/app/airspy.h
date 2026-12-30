/* SPDX-License-Identifier: Apache-2.0
 *
 * The radio, which is an Airspy or an RTL-SDR. The names are those of the ESP32 firmware,
 * which only knows the Airspy, because the files that both share use them. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "amr_decoder.h"
#include "app_config.h"
#include "esp_err.h"
#include "wmbus_radio.h"

/* The same for all decoders. */
typedef struct {
    uint32_t candidates;             /* starts of a packet tried */
    uint32_t messages[PACKET_TYPES];
    float    level_dbfs;             /* mean input power, 0 dBFS = full-scale sine */
    float    clip_percent;           /* share of inspected samples at the ADC rails */
} radio_stats_t;

typedef struct {
    const char *state;       /* human-readable receiver state */
    bool     streaming;
    const char *device;      /* "Airspy" or "RTL-SDR", or empty if there was none yet */
    char     firmware[64];   /* the Airspy's firmware version, or the kind of RTL-SDR */
    uint32_t bandwidth;      /* in Hz; what it receives at once */
    float    rate_msps;      /* measured sample rate */
    float    rate_percent;   /* measured rate vs. what the radio should deliver */
    float    dsp_load;       /* percent of one CPU core */
    uint32_t restarts;       /* times streaming had to be restarted */
    uint32_t idle_s;         /* since it last received for a while */
    bool     silent;         /* it receives, but the meters it used to hear are gone */
    radio_stats_t decoder;
} airspy_status_t;

/**
 * Receive for as long as the program runs, handling unplugging and errors. The region of
 * `cfg` decides which of the two gets something. Both run in the signal-processing thread
 * and must return quickly.
 *
 * With `replay`, the samples come from that file, again and again: what an Airspy sends at
 * the bandwidth of `cfg`, packed. This is for tests.
 */
esp_err_t airspy_start(const app_config_t *cfg, const char *replay, amr_message_cb_t on_message, wmbus_frame_cb_t on_frame);

void airspy_get_status(airspy_status_t *out);
/** The types of packets that can be in radio_stats_t.messages. Returns how many. */
int airspy_packet_types(uint8_t out[PACKET_TYPES]);

/** Use the frequency, gain and bias tee of `cfg` from now on. The bandwidth needs a restart. */
void airspy_retune(const app_config_t *cfg);

/** Report everything that is heard in America to `monitor`, in the signal-processing thread. NULL stops that. */
void airspy_monitor(const amr_monitor_t *monitor);

/** The bandwidth to plan the automatic tuning with. */
uint32_t airspy_tuning_bandwidth(void);

/** Stop receiving for good. Returns once the radio is idle; only a restart brings it back. */
void airspy_stop(void);
