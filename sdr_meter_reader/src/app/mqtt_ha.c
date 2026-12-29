/* SPDX-License-Identifier: Apache-2.0
 *
 * MQTT with Home Assistant discovery.
 *
 *   <base>/status                online / offline (last will)
 *   <base>/receiver              receiver diagnostics, JSON, every minute
 *   <base>/system                what the user should know, JSON, every minute
 *   <base>/meter/<proto>_<id>    latest reading, JSON, retained
 *   <base>/raw/<proto>_<id>      M-Bus messages as received, in hex, if that is turned on
 *   <prefix>/<component>/<node>/<object>/config   discovery, retained
 */
#include "mqtt_ha.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/x509_crt.h>
#include <math.h>
#include <mosquitto.h>
#include <netdb.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "airspy.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "health.h"
#include "storage.h"
#include "wmbus_radio.h"

static const char *TAG = "mqtt";

#define READER_NAME "SDR Meter Reader"
#define NODE_FILE "node_id"
#define PROBE_MS 5000
#define ANSWER_MS 10000
#define STOP_MS 2000
#define KEEPALIVE_S 30
#define RETRY_MS 10000
#define SEARCH_MS 30000 /* while Home Assistant has no broker */

/* Where to connect to. */
typedef struct {
    char host[128];
    int port;
    bool tls;
    char user[128], pass[256];
} broker_t;

static const app_config_t *s_cfg;
static const char *s_command;
static struct mosquitto *s_client; /* stays the same for all connections */
static broker_t s_broker;          /* of the latest connection */
static bool s_own_certificate;     /* the user has added one */
static atomic_int s_delivered;     /* the number of the latest message that has arrived */
static bool s_refused;             /* by the broker; only used by the connection's thread */
static atomic_bool s_stop;
static atomic_bool s_connected;
static atomic_bool s_bad_certificate;
static _Atomic uint32_t s_connected_at; /* uptime in seconds */
static _Atomic uint32_t s_connections;
static const char *_Atomic s_problem = "";
static char s_node[24];
static char s_status_topic[64];

/* What M-Bus meters send besides the reading. Home Assistant only gets to know what a
 * meter really has, when that is heard. */
static const struct {
    const char *key, *name, *device_class, *unit, *state_class;
} EXTRAS[WMBUS_VALUES] = {
    [WMBUS_ENERGY] = { "energy_kwh", "Energy", "energy", "kWh", "total_increasing" },
    [WMBUS_ENERGY_BACK] = { "energy_back_kwh", "Energy returned", "energy", "kWh", "total_increasing" },
    [WMBUS_VOLUME] = { "volume_m3", "Volume", "volume", "m³", "total_increasing" },
    [WMBUS_HEAT_UNITS] = { "heat_units", "Units", NULL, "units", "total_increasing" },
    [WMBUS_POWER] = { "power_w", "Power", "power", "W", "measurement" },
    [WMBUS_FLOW] = { "flow_m3h", "Flow", "volume_flow_rate", "m³/h", "measurement" },
    [WMBUS_FLOW_TEMP] = { "flow_temperature_c", "Flow temperature", "temperature", "°C", "measurement" },
    [WMBUS_RETURN_TEMP] = { "return_temperature_c", "Return temperature", "temperature", "°C", "measurement" },
    [WMBUS_ROOM_TEMP] = { "room_temperature_c", "Room temperature", "temperature", "°C", "measurement" },
};
/* Each is on or off. The object is the key, except for the leak, which has the name that it has
 * for other meters. */
static const struct {
    const char *key, *object, *name, *device_class;
} WARNINGS[WMBUS_WARNINGS] = {
    [WMBUS_LOW_BATTERY] = { "battery_low", "battery_low", "Battery", "battery" },
    [WMBUS_LEAK] = { "leak_now", "leak_warning", "Leak warning", "problem" },
    [WMBUS_BURST] = { "burst", "burst", "Burst warning", "problem" },
    [WMBUS_DRY] = { "dry", "dry", "No water in the meter", "problem" },
    [WMBUS_REVERSE] = { "reverse_flow", "reverse_flow", "Reverse flow", "problem" },
    [WMBUS_TAMPER] = { "tampered", "tampered", "Tampering", "tamper" },
    [WMBUS_FAULT] = { "fault", "fault", "Meter fault", "problem" },
};
enum { TELLS_WARNING = WMBUS_VALUES, TELLS_BILLED = TELLS_WARNING + WMBUS_WARNINGS, TELLS_BILLED_ON, TELLS_COUNT };
static struct {
    uint32_t id, origin;
    uint32_t told; /* bit n: EXTRAS[n], and those above */
} s_extras[MAX_METERS]; /* only used by the thread that publishes */
static atomic_bool s_tell_again;

bool mqtt_ha_connected(void)
{
    return s_connected;
}

uint32_t mqtt_ha_connections(void)
{
    return s_connections;
}

const char *mqtt_ha_problem(void)
{
    return s_connected ? "" : s_problem;
}

cJSON *mqtt_ha_json(void)
{
    if (!s_connected) {
        return cJSON_CreateNull();
    }
    char text[160];
    snprintf(text, sizeof(text), "%s:%d", s_broker.host, s_broker.port);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "broker", text);
    cJSON_AddNumberToObject(o, "connected_s", (uint32_t)(esp_timer_get_time() / 1000000) - s_connected_at);
    cJSON_AddBoolToObject(o, "tls", s_broker.tls);
    cJSON_AddBoolToObject(o, "own_certificate", s_broker.tls && s_own_certificate);
    return o;
}

#define SLUG_SIZE 40
#define OBJECT_SIZE (SLUG_SIZE + 24)

static void meter_slug(const meter_config_t *m, char *out, size_t size)
{
    static const char *const SLUGS[PROTO_COUNT] = {
        "scm", "scmplus", "idm", "r900", "netidm_used", "netidm_returned", "orion", "orion_endpoint",
    };
    if (m->protocol != PROTO_MBUS) {
        snprintf(out, size, "%s_%u", SLUGS[m->protocol], m->id);
        return;
    }
    /* KAM-12345678-1B-16 becomes mbus_kam_12345678_1b_16 */
    const wmbus_address_t a = mbus_address(m->id, m->origin);
    char id[WMBUS_ID_SIZE];
    wmbus_id(&a, id);
    for (char *c = id; *c; c++) {
        *c = isalnum((unsigned char)*c) ? (char)tolower((unsigned char)*c) : '_';
    }
    snprintf(out, size, "mbus_%s", id);
}

/* As it is printed on the meter. */
static void meter_number(const meter_config_t *m, char *out, size_t size)
{
    snprintf(out, size, m->protocol == PROTO_MBUS ? "%08X" : "%u", m->id);
}

static const char *meter_maker(const meter_config_t *m, char letters[5])
{
    return wmbus_maker(mbus_address(m->id, m->origin).maker, letters);
}

static bool publish(const char *topic, const char *text, int qos, bool retain)
{
    return mosquitto_publish(s_client, NULL, topic, (int)strlen(text), text, qos, retain) == MOSQ_ERR_SUCCESS;
}

static bool publish_json(const char *topic, cJSON *json, bool retain)
{
    char *text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    const bool ok = text && publish(topic, text, 1, retain);
    free(text);
    return ok;
}

/* The time `age_s` seconds ago as Home Assistant reads it, or null until the clock is set. */
static void add_time(cJSON *o, const char *key, uint32_t age_s)
{
    time_t then = time(NULL) - age_s;
    char text[32];
    struct tm tm;
    strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S+00:00", gmtime_r(&then, &tm));
    cJSON_AddItemToObject(o, key, tm.tm_year >= 126 ? cJSON_CreateString(text) : cJSON_CreateNull());
}

/* --------------------------------------------------------------- discovery */

static void clear_discovery(const char *component, const char *object)
{
    char topic[160];
    snprintf(topic, sizeof(topic), "%s/%s/%s/%s/config", s_cfg->ha_prefix, component, s_node, object);
    publish(topic, "", 1, true);
}

static cJSON *reader_device(void)
{
    cJSON *dev = cJSON_CreateObject();
    cJSON_AddStringToObject(dev, "identifiers", s_node);
    cJSON_AddStringToObject(dev, "name", READER_NAME);
    cJSON_AddStringToObject(dev, "model", "Home Assistant app + Airspy");
    cJSON_AddStringToObject(dev, "sw_version", APP_VERSION);
    return dev;
}

/* Each meter is a device of its own, so that its sensors are not mixed up with
 * those of another one. */
static cJSON *meter_device(const meter_config_t *m, const char *slug)
{
    static const char *const KINDS[METER_KIND_COUNT] = { "Electric meter", "Gas meter", "Water meter", "Heat meter", "Heat cost allocator" };
    char text[80], letters[5];
    cJSON *dev = cJSON_CreateObject();
    snprintf(text, sizeof(text), "%s_%s", s_node, slug);
    cJSON_AddStringToObject(dev, "identifiers", text);
    cJSON_AddStringToObject(dev, "name", m->name);
    cJSON_AddStringToObject(dev, "manufacturer", m->protocol == PROTO_MBUS ? meter_maker(m, letters) : READER_NAME);
    snprintf(text, sizeof(text), "%s (%s)", KINDS[m->kind], protocol_name(m->protocol));
    cJSON_AddStringToObject(dev, "model", text);
    meter_number(m, text, sizeof(text));
    cJSON_AddStringToObject(dev, "serial_number", text);
    cJSON_AddStringToObject(dev, "via_device", s_node);
    return dev;
}

/* Fields shared by all entities. Takes ownership of `o` and `device`. */
static void announce(const char *component, const char *object, const char *state_topic, cJSON *o, cJSON *device)
{
    char text[128];
    snprintf(text, sizeof(text), "%s_%s", s_node, object);
    cJSON_AddStringToObject(o, "unique_id", text);
    cJSON_AddStringToObject(o, "state_topic", state_topic);
    cJSON_AddStringToObject(o, "availability_topic", s_status_topic);
    cJSON_AddItemToObject(o, "device", device);
    snprintf(text, sizeof(text), "%s/%s/%s/%s/config", s_cfg->ha_prefix, component, s_node, object);
    publish_json(text, o, true);
}

/* What there is of a meter: "energy" and such, or NULL. */
static const char *meter_class(const meter_config_t *m)
{
    static const char *const CLASSES[METER_KIND_COUNT] = { "energy", "gas", "water", "energy", NULL };
    return CLASSES[m->kind];
}

static bool warns_of_leaks(const meter_config_t *m)
{
    return m->protocol == AMR_PROTO_R900 || m->protocol == PROTO_ORION_ENDPOINT;
}

static void announce_meter(const meter_config_t *m)
{
    char slug[SLUG_SIZE], object[OBJECT_SIZE], topic[128];
    meter_slug(m, slug, sizeof(slug));
    snprintf(topic, sizeof(topic), "%s/meter/%s", s_cfg->base_topic, slug);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddNullToObject(o, "name"); /* goes by the name of the meter */
    if (meter_class(m)) {
        cJSON_AddStringToObject(o, "device_class", meter_class(m));
    }
    cJSON_AddStringToObject(o, "state_class", "total_increasing");
    cJSON_AddStringToObject(o, "unit_of_measurement", m->unit);
    cJSON_AddStringToObject(o, "value_template", "{{ value_json.value }}");
    cJSON_AddStringToObject(o, "json_attributes_topic", topic);
    announce("sensor", slug, topic, o, meter_device(m, slug));

    snprintf(object, sizeof(object), "%s_id", slug);
    o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", "ID");
    cJSON_AddStringToObject(o, "value_template", "{{ value_json.meter_id }}");
    cJSON_AddStringToObject(o, "entity_category", "diagnostic");
    cJSON_AddStringToObject(o, "icon", "mdi:identifier");
    announce("sensor", object, topic, o, meter_device(m, slug));

    snprintf(object, sizeof(object), "%s_last_seen", slug);
    o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", "Last seen");
    cJSON_AddStringToObject(o, "device_class", "timestamp");
    cJSON_AddStringToObject(o, "value_template", "{{ value_json.last_seen }}");
    cJSON_AddStringToObject(o, "entity_category", "diagnostic");
    announce("sensor", object, topic, o, meter_device(m, slug));

    if (warns_of_leaks(m)) {
        /* Not just "leak": that is the radio's name for the number of days with one. */
        snprintf(object, sizeof(object), "%s_leak_warning", slug);
        o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", "Leak warning");
        cJSON_AddStringToObject(o, "device_class", "problem");
        cJSON_AddStringToObject(o, "value_template", "{{ 'ON' if value_json.leak_now else 'OFF' }}");
        announce("binary_sensor", object, topic, o, meter_device(m, slug));
    }
}

/* ----------------------------------------------------------------- readings */

/* M-Bus: tells Home Assistant about values that this meter has not sent before. */
static void announce_extras(const meter_config_t *m, const reading_t *msg, const char *slug, const char *topic)
{
    if (s_tell_again) {
        s_tell_again = false;
        memset(s_extras, 0, sizeof(s_extras));
    }
    int at = 0;
    while (at < MAX_METERS && s_extras[at].id && !(s_extras[at].id == m->id && s_extras[at].origin == m->origin)) {
        at++;
    }
    if (at == MAX_METERS) { /* cannot happen: a change of the meters empties the list */
        return;
    }
    s_extras[at].id = m->id;
    s_extras[at].origin = m->origin;
    const uint32_t all = msg->known | (uint32_t)msg->can_warn << TELLS_WARNING | (uint32_t)msg->has_billed << TELLS_BILLED |
                         (uint32_t)(msg->billed_on != 0) << TELLS_BILLED_ON;
    const uint32_t news = all & ~s_extras[at].told;
    s_extras[at].told |= all;
    for (int i = 0; i < TELLS_COUNT; i++) {
        if (!(news >> i & 1)) {
            continue;
        }
        const bool warning = i >= TELLS_WARNING && i < TELLS_BILLED;
        const char *key, *name, *class, *unit = NULL, *state_class = NULL;
        if (warning) {
            key = WARNINGS[i - TELLS_WARNING].object;
            name = WARNINGS[i - TELLS_WARNING].name;
            class = WARNINGS[i - TELLS_WARNING].device_class;
        } else if (i < WMBUS_VALUES) {
            key = EXTRAS[i].key;
            name = EXTRAS[i].name;
            class = EXTRAS[i].device_class;
            unit = EXTRAS[i].unit;
            state_class = EXTRAS[i].state_class;
        } else {
            const bool date = i == TELLS_BILLED_ON;
            key = date ? "billing_date" : "billing_reading";
            name = date ? "Billing date" : "Billing reading";
            class = date ? "date" : meter_class(m);
            unit = date ? NULL : m->unit;
        }
        char object[OBJECT_SIZE], value[80];
        cJSON *o = cJSON_CreateObject();
        snprintf(object, sizeof(object), "%s_%s", slug, key);
        if (warning) {
            snprintf(value, sizeof(value), "{{ 'ON' if value_json.%s else 'OFF' }}", WARNINGS[i - TELLS_WARNING].key);
        } else {
            snprintf(value, sizeof(value), "{{ value_json.%s }}", key);
        }
        cJSON_AddStringToObject(o, "name", name);
        if (class) {
            cJSON_AddStringToObject(o, "device_class", class);
        }
        if (state_class) {
            cJSON_AddStringToObject(o, "state_class", state_class);
        }
        if (unit) {
            cJSON_AddStringToObject(o, "unit_of_measurement", unit);
        }
        if (i == TELLS_WARNING + WMBUS_LOW_BATTERY) {
            cJSON_AddStringToObject(o, "entity_category", "diagnostic");
        }
        cJSON_AddStringToObject(o, "value_template", value);
        announce(warning ? "binary_sensor" : "sensor", object, topic, o, meter_device(m, slug));
    }
}

/* Rounding hides binary noise such as 1234.5600000000001. */
static double tidy(double v)
{
    return round(v * 1e6) / 1e6;
}

bool mqtt_ha_publish_reading(const meter_config_t *meter, const reading_t *msg, uint32_t raw, double value,
                             uint32_t age_s)
{
    if (!s_connected) {
        return false;
    }
    char slug[SLUG_SIZE], topic[128];
    meter_slug(meter, slug, sizeof(slug));
    snprintf(topic, sizeof(topic), "%s/meter/%s", s_cfg->base_topic, slug);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "value", tidy(value));
    cJSON_AddNumberToObject(o, "raw", raw);
    cJSON_AddStringToObject(o, "protocol", protocol_name(msg->protocol));
    if (msg->protocol == PROTO_MBUS) {
        char number[16], letters[5];
        meter_number(meter, number, sizeof(number));
        cJSON_AddStringToObject(o, "meter_id", number); /* may start with zeros */
        cJSON_AddStringToObject(o, "maker", meter_maker(meter, letters));
        for (int i = 0; i < WMBUS_WARNINGS; i++) {
            if (msg->can_warn >> i & 1) {
                cJSON_AddBoolToObject(o, WARNINGS[i].key, msg->warnings >> i & 1);
            }
        }
        for (int i = 0; i < WMBUS_VALUES; i++) {
            if (msg->known >> i & 1) {
                cJSON_AddNumberToObject(o, EXTRAS[i].key, round(msg->extra[i] * 1e3) / 1e3);
            }
        }
        if (msg->has_billed) {
            cJSON_AddNumberToObject(o, "billing_reading", tidy(msg->billed * meter->scale));
        }
        if (msg->billed_on) {
            char date[DATE_SIZE];
            date_text(msg->billed_on, date);
            cJSON_AddStringToObject(o, "billing_date", date);
        }
        announce_extras(meter, msg, slug, topic);
    } else {
        cJSON_AddNumberToObject(o, "meter_id", msg->id);
        cJSON_AddNumberToObject(o, "endpoint_type", msg->type);
    }
    if (msg->protocol == AMR_PROTO_R900) {
        cJSON_AddNumberToObject(o, "leak_now", msg->leak_now);
        cJSON_AddNumberToObject(o, "leak", msg->leak);
        cJSON_AddNumberToObject(o, "backflow", msg->backflow);
        cJSON_AddNumberToObject(o, "no_use", msg->no_use);
    } else if (msg->protocol == PROTO_ORION_ENDPOINT) {
        cJSON_AddNumberToObject(o, "leak_now", msg->leak_now);
    } else if (msg->protocol == AMR_PROTO_SCM || msg->protocol == AMR_PROTO_SCM_PLUS) {
        cJSON_AddNumberToObject(o, "tamper", msg->tamper);
    }
    cJSON_AddNumberToObject(o, "snr_db", round(msg->snr_db * 10) / 10);
    add_time(o, "last_seen", age_s);
    return publish_json(topic, o, true);
}

void mqtt_ha_publish_raw(const meter_config_t *meter, const uint8_t *data, size_t len)
{
    char slug[SLUG_SIZE], topic[128], hex[2 * WMBUS_FRAME_MAX + 1] = "";
    if (!s_connected || len > WMBUS_FRAME_MAX) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        sprintf(hex + 2 * i, "%02X", data[i]);
    }
    meter_slug(meter, slug, sizeof(slug));
    snprintf(topic, sizeof(topic), "%s/raw/%s", s_cfg->base_topic, slug);
    publish(topic, hex, 0, false);
}

/* ------------------------------------------------------------------- reader */

static void announce_reader(void)
{
    static const struct {
        const char *component, *topic, *object, *name, *key, *device_class, *unit, *state_class;
    } ITEMS[] = {
        { "binary_sensor", "receiver", "receiving", "Receiver", "receiving", "running", NULL, NULL },
        { "sensor", "receiver", "messages", "Messages decoded", "messages", NULL, NULL, "total_increasing" },
        { "sensor", "receiver", "level", "Input level", "level_dbfs", NULL, "dBFS", "measurement" },
        { "sensor", "receiver", "sample_rate", "Samples received", "rate_percent", NULL, "%", "measurement" },
        { "binary_sensor", "system", "problem", "Health problem", "problem", "problem", NULL, NULL },
        { "sensor", "receiver", "cpu_radio", "Processor load, radio", "dsp_load_percent", NULL, "%", "measurement" },
        { "sensor", "system", "uptime", "Uptime", "uptime_h", "duration", "h", "measurement" },
    };
    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        char topic[96], value[64];
        snprintf(topic, sizeof(topic), "%s/%s", s_cfg->base_topic, ITEMS[i].topic);
        snprintf(value, sizeof(value), "{{ value_json.%s }}", ITEMS[i].key);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", ITEMS[i].name);
        cJSON_AddStringToObject(o, "value_template", value);
        cJSON_AddStringToObject(o, "entity_category", "diagnostic");
        if (ITEMS[i].device_class) {
            cJSON_AddStringToObject(o, "device_class", ITEMS[i].device_class);
        }
        if (ITEMS[i].unit) {
            cJSON_AddStringToObject(o, "unit_of_measurement", ITEMS[i].unit);
        }
        if (ITEMS[i].state_class) {
            cJSON_AddStringToObject(o, "state_class", ITEMS[i].state_class);
        }
        if (!strcmp(ITEMS[i].object, "problem")) { /* so that an alert can say what is wrong */
            cJSON_AddStringToObject(o, "json_attributes_topic", topic);
            cJSON_AddStringToObject(o, "json_attributes_template", "{{ {'details': value_json.details} | tojson }}");
        }
        announce(ITEMS[i].component, ITEMS[i].object, topic, o, reader_device());
    }
}

static void publish_receiver(void)
{
    airspy_status_t st;
    airspy_get_status(&st);
    uint32_t total = 0;
    for (int i = 0; i < PACKET_TYPES; i++) {
        total += st.decoder.messages[i];
    }
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/receiver", s_cfg->base_topic);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "receiving", st.streaming ? "ON" : "OFF");
    cJSON_AddStringToObject(o, "state", st.state);
    cJSON_AddNumberToObject(o, "messages", total);
    cJSON_AddNumberToObject(o, "level_dbfs", round(st.decoder.level_dbfs * 10.0) / 10);
    cJSON_AddNumberToObject(o, "clip_percent", round(st.decoder.clip_percent * 100.0) / 100);
    cJSON_AddNumberToObject(o, "rate_percent", round(st.rate_percent * 10.0) / 10);
    cJSON_AddNumberToObject(o, "dsp_load_percent", roundf(st.dsp_load));
    publish_json(topic, o, false);
}

static void publish_system(void)
{
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/system", s_cfg->base_topic);
    char *details = health_details();
    if (!details) {
        return;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "problem", details[0] ? "ON" : "OFF");
    cJSON_AddStringToObject(o, "details", details);
    free(details);
    cJSON_AddNumberToObject(o, "uptime_h", round(esp_timer_get_time() / 360e6) / 10);
    publish_json(topic, o, false);
}

void mqtt_ha_forget_removed(const app_config_t *next)
{
    if (!s_connected) {
        return;
    }
    for (int i = 0; i < s_cfg->meter_count; i++) {
        const meter_config_t *m = &s_cfg->meters[i];
        bool kept = !strcmp(next->ha_prefix, s_cfg->ha_prefix);
        bool found = false;
        for (int k = 0; k < next->meter_count; k++) {
            found |= SAME_METER(&next->meters[k], m);
        }
        if (kept && found) {
            continue;
        }
        char slug[SLUG_SIZE], object[OBJECT_SIZE], topic[128];
        meter_slug(m, slug, sizeof(slug));
        clear_discovery("sensor", slug);
        snprintf(object, sizeof(object), "%s_id", slug);
        clear_discovery("sensor", object);
        snprintf(object, sizeof(object), "%s_last_seen", slug);
        clear_discovery("sensor", object);
        if (warns_of_leaks(m)) {
            snprintf(object, sizeof(object), "%s_leak_warning", slug);
            clear_discovery("binary_sensor", object);
        }
        if (m->protocol == PROTO_MBUS) {
            for (int k = 0; k < WMBUS_VALUES; k++) {
                snprintf(object, sizeof(object), "%s_%s", slug, EXTRAS[k].key);
                clear_discovery("sensor", object);
            }
            for (int k = 0; k < WMBUS_WARNINGS; k++) {
                snprintf(object, sizeof(object), "%s_%s", slug, WARNINGS[k].object);
                clear_discovery("binary_sensor", object);
            }
            static const char *const BILLING[] = { "billing_reading", "billing_date" };
            for (int k = 0; k < 2; k++) {
                snprintf(object, sizeof(object), "%s_%s", slug, BILLING[k]);
                clear_discovery("sensor", object);
            }
        }
        snprintf(topic, sizeof(topic), "%s/meter/%s", s_cfg->base_topic, slug);
        publish(topic, "", 1, true);
    }
}

void mqtt_ha_meters_changed(void)
{
    s_tell_again = true;
    /* The MQTT client must not be called with the settings locked: its own thread
     * takes both locks the other way round. */
    for (int i = 0; s_connected && i < MAX_METERS; i++) {
        app_config_lock();
        meter_config_t m = s_cfg->meters[i];
        bool used = i < s_cfg->meter_count;
        app_config_unlock();
        if (used) {
            announce_meter(&m);
        }
    }
}

/* ----------------------------------------------------------------- brokers */

/* Takes apart mqtt://host:port and mqtts://host:port. An IPv6 address is in brackets. */
static bool parse_uri(const char *uri, broker_t *out)
{
    out->tls = !strncmp(uri, "mqtts://", 8);
    out->port = out->tls ? 8883 : 1883;
    const char *host = uri + (out->tls ? 8 : 7), *end;
    if (*host == '[') {
        host++;
        end = strchr(host, ']');
        if (!end) {
            return false;
        }
    } else {
        end = host + strcspn(host, ":/");
    }
    const size_t len = (size_t)(end - host);
    if (!len || len >= sizeof(out->host)) {
        return false;
    }
    memcpy(out->host, host, len);
    out->host[len] = 0;
    end += *end == ']';
    if (*end == ':') {
        char *rest;
        const long port = strtol(end + 1, &rest, 10);
        if (rest == end + 1 || port < 1 || port > 65535) {
            return false;
        }
        out->port = (int)port;
        end = rest;
    }
    return !*end || !strcmp(end, "/");
}

static bool copy_text(const cJSON *json, const char *key, char *out, size_t size)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, key);
    const char *text = cJSON_IsString(item) ? item->valuestring : "";
    return (size_t)snprintf(out, size, "%s", text) < size;
}

/* Asks Home Assistant for its broker. */
static bool ask_for_broker(broker_t *out)
{
    FILE *f = s_command ? popen(s_command, "r") : NULL;
    if (!f) {
        return false;
    }
    char text[4096];
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    pclose(f);
    cJSON *json = cJSON_Parse(text);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(json, "data");
    const cJSON *port = cJSON_GetObjectItemCaseSensitive(data, "port");
    const bool ok = copy_text(data, "host", out->host, sizeof(out->host)) && out->host[0] &&
                    copy_text(data, "username", out->user, sizeof(out->user)) &&
                    copy_text(data, "password", out->pass, sizeof(out->pass));
    out->tls = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data, "ssl"));
    out->port = cJSON_IsNumber(port) ? port->valueint : cJSON_IsString(port) ? atoi(port->valuestring) : 1883;
    cJSON_Delete(json);
    return ok;
}

static const char NO_ANSWER[] = "The broker does not answer. Check its address.";
static const char NO_BROKER[] = "Home Assistant has no MQTT broker yet. Install the app Mosquitto broker, or enter "
                                "another broker under Settings.";
static const char BAD_ADDRESS[] = "This is not a valid address.";

/* Whether there is something at this address. The MQTT library does not tell what is wrong,
 * and would wait for minutes. Returns NULL, or a text for the user. */
static const char *probe(const broker_t *b)
{
    char port[8];
    snprintf(port, sizeof(port), "%d", b->port);
    struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *list;
    if (getaddrinfo(b->host, port, &hints, &list)) {
        return "No device with this name was found. Try the broker's IP address.";
    }
    const char *problem = NO_ANSWER;
    for (struct addrinfo *a = list; a && problem; a = a->ai_next) {
        const int s = socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (s < 0) {
            continue;
        }
        int err = connect(s, a->ai_addr, a->ai_addrlen) ? errno : 0;
        if (err == EINPROGRESS) {
            struct pollfd wait = { .fd = s, .events = POLLOUT };
            socklen_t len = sizeof(err);
            if (poll(&wait, 1, PROBE_MS) != 1 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len)) {
                err = ETIMEDOUT;
            }
        }
        close(s);
        if (!err) {
            problem = NULL;
        } else if (err == ECONNREFUSED) {
            problem = "There is a device at this address, but no MQTT broker on this port.";
        }
    }
    freeaddrinfo(list);
    return problem;
}

/* `code`: what the broker has answered, see section 3.2.2.3 of the MQTT 3.1.1 standard. */
static const char *explain_refusal(int code)
{
    return code == 4 || code == 5 ? "The broker does not accept this user name and password."
                                  : "The broker refused the connection.";
}

/* `own`: the user has added a certificate. */
static const char *explain_loss(const broker_t *b, bool bad_certificate, bool own)
{
    if (bad_certificate) {
        return own ? "The broker's certificate was not signed by the one under Advanced, or it was made for another address."
                   : "The broker's certificate is not from a public authority, or it was made for another address. "
                     "If it is your own, add the certificate that signed it under Advanced.";
    }
    return b->tls ? "No secure connection. If the broker does not use TLS, start the address with mqtt://."
                  : "The device at this address is not an MQTT broker.";
}

/* The library tells more in its log than in its error codes. */
static bool tells_bad_certificate(int level, const char *text)
{
    return level == MOSQ_LOG_ERR && (strstr(text, "certificate verify failed") || strstr(text, "host name verification failed"));
}

static int use_certificate(struct mosquitto *client, const char *file)
{
    return file ? mosquitto_tls_set(client, file, NULL, NULL, NULL, NULL)
                : mosquitto_int_option(client, MOSQ_OPT_TLS_USE_OS_CERTS, 1);
}

/* -------------------------------------------------------------- connection */

static void tell(const char *problem)
{
    if (strcmp(s_problem, problem)) {
        ESP_LOGE(TAG, "%s", problem);
    }
    s_problem = problem;
}

static void on_connect(struct mosquitto *client, void *arg, int code)
{
    (void)client;
    (void)arg;
    if (code) {
        s_refused = true;
        tell(explain_refusal(code));
        return;
    }
    ESP_LOGI(TAG, "connected to %s:%d", s_broker.host, s_broker.port);
    s_problem = "";
    publish(s_status_topic, "online", 1, true);
    announce_reader();
    s_connected_at = (uint32_t)(esp_timer_get_time() / 1000000);
    s_connected = true;
    mqtt_ha_meters_changed();
    s_connections++; /* the readings follow */
}

static void on_publish(struct mosquitto *client, void *arg, int mid)
{
    (void)client;
    (void)arg;
    s_delivered = mid;
}

static void on_log(struct mosquitto *client, void *arg, int level, const char *text)
{
    (void)client;
    (void)arg;
    if (tells_bad_certificate(level, text)) {
        s_bad_certificate = true;
    }
}

/* From connecting to losing the connection. Returns how long to wait for the next try. */
static int connection(void)
{
    static bool tls_ready;
    broker_t b = { 0 };
    app_config_lock();
    const bool own = s_cfg->mqtt_uri[0];
    const bool valid = !own || parse_uri(s_cfg->mqtt_uri, &b);
    if (own) {
        snprintf(b.user, sizeof(b.user), "%s", s_cfg->mqtt_user);
        snprintf(b.pass, sizeof(b.pass), "%s", s_cfg->mqtt_pass);
    }
    app_config_unlock();
    if (!valid) {
        tell(BAD_ADDRESS);
        return SEARCH_MS; /* changing it restarts the program */
    }
    if (!own && !ask_for_broker(&b)) {
        tell(NO_BROKER);
        return SEARCH_MS;
    }
    const char *problem = probe(&b);
    if (problem) {
        tell(problem);
        return RETRY_MS;
    }
    if (tls_ready && !b.tls) {
        esp_restart(); /* the library cannot go back to connections without encryption */
    }
    if (b.tls && !tls_ready) {
        char file[512], *pem = app_config_load_ca();
        s_own_certificate = pem;
        free(pem);
        storage_path("mqtt_ca.pem", file, sizeof(file));
        if (use_certificate(s_client, s_own_certificate ? file : NULL)) {
            tell("The certificate under Advanced cannot be used.");
            return SEARCH_MS;
        }
        tls_ready = true;
    }
    s_broker = b;
    s_bad_certificate = s_refused = false;
    const uint32_t before = s_connections;
    mosquitto_username_pw_set(s_client, b.user[0] ? b.user : NULL, b.pass[0] ? b.pass : NULL);
    int err = mosquitto_connect(s_client, b.host, b.port, KEEPALIVE_S);
    const int64_t start = esp_timer_get_time();
    while (!err) {
        err = mosquitto_loop(s_client, 1000, 1);
        if (!err && s_connections == before && esp_timer_get_time() - start > ANSWER_MS * 1000LL) {
            mosquitto_disconnect(s_client);
            err = MOSQ_ERR_CONN_LOST;
        }
    }
    if (s_connected) {
        ESP_LOGW(TAG, "disconnected");
    } else if (!s_refused && !s_stop) {
        tell(explain_loss(&b, s_bad_certificate, s_own_certificate));
    }
    s_connected = false;
    return RETRY_MS;
}

static void connection_task(void *arg)
{
    (void)arg;
    while (true) {
        const int wait = connection();
        if (s_stop) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}

static void reader_task(void *arg)
{
    (void)arg;
    uint32_t connection = 0;
    for (int seconds = 0; !s_stop; seconds++) {
        if (s_connected && (seconds >= 60 || connection != s_connections)) {
            connection = s_connections;
            seconds = 0;
            publish_receiver();
            publish_system();
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* Home Assistant should know at once, not only when the connection times out. */
static void stop(void)
{
    s_stop = true;
    if (s_connected) {
        int mid;
        s_connected = false; /* nothing else is sent from now on */
        if (!mosquitto_publish(s_client, &mid, s_status_topic, 7, "offline", 1, true)) {
            for (int waited = 0; s_delivered != mid && waited < STOP_MS; waited += 20) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }
        mosquitto_disconnect(s_client);
    }
}

/* -------------------------------------------------------------------- test */

typedef struct {
    bool finished, bad_certificate;
    int code;
} test_t;

static void on_test_connect(struct mosquitto *client, void *arg, int code)
{
    (void)client;
    test_t *t = arg;
    t->finished = true;
    t->code = code;
}

static void on_test_log(struct mosquitto *client, void *arg, int level, const char *text)
{
    (void)client;
    test_t *t = arg;
    t->bad_certificate |= tells_bad_certificate(level, text);
}

const char *mqtt_ha_check_certificate(const char *pem)
{
    if (strstr(pem, "PRIVATE KEY")) {
        return "This is a private key, which must stay secret. The app needs the certificate.";
    }
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    const int err = mbedtls_x509_crt_parse(&crt, (const unsigned char *)pem, strlen(pem) + 1);
    mbedtls_x509_crt_free(&crt);
    return err ? "This is not a certificate. It starts with -----BEGIN CERTIFICATE-----." : NULL;
}

/* The library only takes certificates from files. */
static bool write_certificate(const char *pem, char path[32])
{
    strcpy(path, "/tmp/certificate-XXXXXX");
    const int f = mkstemp(path);
    if (f < 0) {
        return false;
    }
    const size_t len = strlen(pem);
    const bool ok = write(f, pem, len) == (ssize_t)len;
    return !close(f) && ok;
}

const char *mqtt_ha_test(const char *uri, const char *user, const char *pass, const char *certificate)
{
    broker_t b = { 0 };
    if (!parse_uri(uri, &b)) {
        return BAD_ADDRESS;
    }
    const char *problem = probe(&b);
    if (problem) {
        return problem;
    }
    test_t t = { 0 };
    char path[32] = "";
    const bool own = b.tls && certificate && certificate[0];
    struct mosquitto *client = mosquitto_new(NULL, true, &t); /* with an ID that nobody else has */
    if (!client || (own && !write_certificate(certificate, path)) ||
            mosquitto_username_pw_set(client, user[0] ? user : NULL, pass[0] ? pass : NULL) ||
            (b.tls && use_certificate(client, own ? path : NULL))) {
        problem = own ? "The certificate under Advanced cannot be used." : "Out of memory";
    } else {
        mosquitto_connect_callback_set(client, on_test_connect);
        mosquitto_log_callback_set(client, on_test_log);
        const int64_t start = esp_timer_get_time();
        int err = mosquitto_connect(client, b.host, b.port, KEEPALIVE_S);
        while (!err && !t.finished && esp_timer_get_time() - start < ANSWER_MS * 1000LL) {
            err = mosquitto_loop(client, 200, 1);
        }
        if (!t.finished) {
            problem = explain_loss(&b, t.bad_certificate, own);
        } else if (t.code) {
            problem = explain_refusal(t.code);
        }
        mosquitto_disconnect(client);
    }
    if (client) {
        mosquitto_destroy(client);
    }
    if (path[0]) {
        unlink(path);
    }
    return problem;
}

/* ------------------------------------------------------------------- start */

/* Home Assistant recognizes the reader by this, so it is made only once. */
static bool load_node_id(void)
{
    char *saved = storage_load(NODE_FILE, NULL);
    const bool ok = saved && !strncmp(saved, "sdrmeter_", 9) && strspn(saved + 9, "0123456789abcdef") == 6 && !saved[15];
    if (ok) {
        strcpy(s_node, saved);
    }
    free(saved);
    if (ok) {
        return true;
    }
    uint8_t random[3];
    if (getentropy(random, sizeof(random))) {
        return false;
    }
    snprintf(s_node, sizeof(s_node), "sdrmeter_%02x%02x%02x", random[0], random[1], random[2]);
    return storage_save(NODE_FILE, s_node, strlen(s_node));
}

esp_err_t mqtt_ha_start(const app_config_t *cfg, const char *command)
{
    s_cfg = cfg;
    s_command = command;
    snprintf(s_status_topic, sizeof(s_status_topic), "%s/status", cfg->base_topic);
    ESP_RETURN_ON_FALSE(load_node_id(), ESP_FAIL, TAG, "no ID for Home Assistant");
    mosquitto_lib_init();
    s_client = mosquitto_new(s_node, true, NULL);
    ESP_RETURN_ON_FALSE(s_client, ESP_ERR_NO_MEM, TAG, "out of memory");
    mosquitto_threaded_set(s_client, true);
    mosquitto_will_set(s_client, s_status_topic, 7, "offline", 1, true);
    mosquitto_connect_callback_set(s_client, on_connect);
    mosquitto_publish_callback_set(s_client, on_publish);
    mosquitto_log_callback_set(s_client, on_log);
    ESP_RETURN_ON_FALSE(xTaskCreate(connection_task, "mqtt", 0, NULL, 0, NULL) == pdPASS &&
                        xTaskCreate(reader_task, "reader", 0, NULL, 0, NULL) == pdPASS, ESP_ERR_NO_MEM, TAG, "out of memory");
    return esp_register_shutdown_handler(stop);
}
