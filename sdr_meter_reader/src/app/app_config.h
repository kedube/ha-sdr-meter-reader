/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "esp_err.h"
#include "reading.h"

#define MAX_METERS 16
#define MAX_CERTIFICATE 4096

typedef struct {
    uint8_t protocol; /* see reading.h */
    uint32_t id;
    uint32_t origin;
    char name[32];
    meter_kind_t kind;
    char unit[8];
    double scale; /* reading = raw register * scale */
    bool bcd;     /* Neptune R900 registers sent as decimal digits */
    bool has_key; /* M-Bus: for reading encrypted messages */
    uint8_t key[WMBUS_KEY_SIZE];
} meter_config_t;

typedef enum { RECEIVER_AUTO, RECEIVER_AIRSPY, RECEIVER_RTLSDR, RECEIVER_COUNT } receiver_t;

typedef struct {
    char mqtt_uri[128]; /* empty for the broker that Home Assistant tells */
    char mqtt_user[64];
    char mqtt_pass[128];
    char ha_prefix[32];
    char base_topic[48];
    bool mqtt_raw;      /* M-Bus: also send the messages of the user's meters as they are */
    region_t region;    /* whose meters to listen to */
    bool orion;         /* also to Badger ORION ones */
    receiver_t receiver; /* which radio to use */
    uint32_t freq_hz;
    uint32_t iq_rate;   /* bandwidth of the Airspy; an RTL-SDR has only one */
    uint8_t gain;
    bool bias_tee;
    int meter_count;
    meter_config_t meters[MAX_METERS];
} app_config_t;

extern const char *const METER_KIND_NAMES[METER_KIND_COUNT];

/** Load the saved settings, or defaults if there are none. */
void app_config_load(app_config_t *cfg);
esp_err_t app_config_save(const app_config_t *cfg);

/**
 * The settings can change while the program runs. Hold this lock while reading the meters
 * or anything else longer than a word, and only for a moment: never while calling the MQTT
 * client.
 */
void app_config_lock(void);
void app_config_unlock(void);

/** Only one thread at a time may change the settings. Held from reading to applying. */
void app_config_edit_begin(void);
void app_config_edit_end(void);

/** The certificate that the one of the user's own broker has to be signed with, as PEM text.
 *  Without it, the broker needs a publicly trusted one. NULL if there is none. The caller
 *  frees it. */
char *app_config_load_ca(void);
/** An empty text removes it. */
esp_err_t app_config_save_ca(const char *text);

/** Whether going from `a` to `b` takes a restart. */
bool app_config_needs_restart(const app_config_t *a, const app_config_t *b);

/** Passwords and keys are only included when `secrets` is true; otherwise just whether they are set. */
cJSON *app_config_to_json(const app_config_t *cfg, bool secrets);

/** The ID of a meter: a number, or a text like KAM-12345678-1B-16 for M-Bus. */
void app_config_add_id(cJSON *o, const char *key, int protocol, uint32_t id, uint32_t origin);

/**
 * Apply `json` on top of `cfg`. Fields that are absent keep their value, and so do keys of
 * meters. Another region without a frequency gets the usual one.
 * On error `cfg` is unchanged and `err` explains the problem to the user.
 */
bool app_config_from_json(app_config_t *cfg, const cJSON *json, const char **err);
