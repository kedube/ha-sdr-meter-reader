/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The radio: an Airspy Mini / R2 on a USB port of the computer, by way of libusb, and what
 * it shares with an RTL-SDR, which rtlsdr.c takes care of. That is all from the samples on,
 * and looking for either of them.
 *
 * One thread takes what the Airspy sends out of the USB buffers and decodes it. Another
 * one only passes finished buffers on, so that the first one can be late by as much as
 * all buffers together hold.
 *
 * Everything starts over after an error or when the Airspy was unplugged, including
 * libusb: in a container it is not told about devices that come and go.
 *
 * Vendor request numbers and the gain table follow libairspy (BSD-3-Clause, see
 * THIRD_PARTY_NOTICES.md).
 */
#include "airspy.h"

#include <endian.h>
#include <errno.h>
#include <libusb.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "orion_rx.h"
#include "quiet.h"
#include "receiver.h"
#include "rtlsdr.h"

static const char *TAG = "radio";

#define AIRSPY_VID 0x1D50
#define AIRSPY_PID 0x60A1
#define AIRSPY_EP_IN 0x81
#define GPIO_BIAS_TEE ((1 << 5) | 13) /* port 1, pin 13 */

enum {
    REQ_REBOOT = 0,
    REQ_RECEIVER_MODE = 1,
    REQ_VERSION_STRING = 10,
    REQ_SET_SAMPLERATE = 12,
    REQ_SET_FREQ = 13,
    REQ_SET_LNA_GAIN = 14,
    REQ_SET_MIXER_GAIN = 15,
    REQ_SET_VGA_GAIN = 16,
    REQ_SET_LNA_AGC = 17,
    REQ_SET_MIXER_AGC = 18,
    REQ_GPIO_WRITE = 21,
    REQ_GET_SAMPLERATES = 25,
    REQ_SET_PACKING = 26,
};

/* "Linearity" presets: raise gain where it causes the least intermodulation. */
static const uint8_t GAINS[RECEIVER_GAIN_MAX + 1][3] = { /* LNA, mixer, VGA */
    { 0, 0, 4 },  { 0, 0, 5 },  { 0, 1, 6 },  { 0, 1, 7 },   { 0, 1, 8 },   { 0, 1, 9 },
    { 0, 2, 10 }, { 1, 2, 10 }, { 3, 0, 10 }, { 5, 0, 10 },  { 6, 1, 10 },  { 8, 0, 10 },
    { 9, 0, 10 }, { 8, 5, 10 }, { 9, 6, 10 }, { 9, 6, 11 },  { 10, 7, 11 }, { 12, 8, 11 },
    { 13, 9, 11 }, { 14, 11, 11 }, { 14, 12, 12 }, { 14, 12, 13 },
};

/* A multiple of the 512-byte USB packet, of the 12-byte packed sample group and of the
 * Airspy's own 6144-byte blocks. 32 buffers hold 262 ms at 6 MHz, for when the computer is
 * busy with something else. Linux allows 16 MB for all USB devices together. */
#define XFER_BYTES (8 * STEP)
#define STEP 18432           /* what the decoders get at once, as on the ESP32 */
#define XFER_MAX 32
#define XFER_MIN 8
#define CTRL_TIMEOUT_MS 1000
#define STATS_PERIOD_US 10000000
#define SEARCH_MS 2000       /* how often to look for a radio */
#define USELESS_MS 30000     /* the same after trying in vain */
#define REBOOT_MS 5000       /* it is back after less */
#define UNRESPONSIVE 3       /* attempts in a row, after which the user is asked to help */
#define STOP_TIMEOUT_MS 5000

static pthread_mutex_t s_tuning = PTHREAD_MUTEX_INITIALIZER; /* for the three settings of tune() */
static app_config_t s_cfg;
static const char *s_replay;

static libusb_context *s_usb;
static libusb_device_handle *s_dev;
static struct libusb_transfer *s_xfer[XFER_MAX];
static int s_xfer_count;
static int s_in_flight;            /* only used by the signal-processing thread */
static atomic_bool s_handle_events;
static QueueHandle_t s_done;       /* struct libusb_transfer * */

static atomic_bool s_stop;         /* the program is about to end */
static atomic_bool s_retune;       /* the settings changed */
static SemaphoreHandle_t s_wake, s_stopped;
static bool s_is_rtlsdr;           /* what the latest session() was about */

static void *s_decoder_mem;
static amr_decoder_t *s_decoder;      /* one of these two, depending on the region */
static wmbus_radio_t *s_mbus;
static uint32_t s_adc_rate, s_device_rate;
static amr_message_cb_t s_on_message;
static wmbus_frame_cb_t s_on_frame;
static const amr_monitor_t *_Atomic s_monitor; /* what is wanted */
static const amr_monitor_t *s_monitoring;      /* what the decoder has */

static pthread_mutex_t s_status_lock = PTHREAD_MUTEX_INITIALIZER;
static airspy_status_t s_status = { .state = "Looking for a radio", .device = "" };
static int64_t s_received_at;     /* uptime; protected by the same lock */
static quiet_t s_quiet;           /* kept while the radio restarts */

void receiver_set_state(const char *state, bool streaming)
{
    pthread_mutex_lock(&s_status_lock);
    const bool news = strcmp(s_status.state, state);
    s_status.state = state;
    s_status.streaming = streaming;
    if (!streaming) {
        s_status.rate_msps = s_status.rate_percent = s_status.dsp_load = 0;
    }
    pthread_mutex_unlock(&s_status_lock);
    if (news) {
        ESP_LOGI(TAG, "%s", state);
    }
}

void receiver_set_device(const char *name, const char *details)
{
    pthread_mutex_lock(&s_status_lock);
    s_status.device = name;
    snprintf(s_status.firmware, sizeof(s_status.firmware), "%s", details);
    pthread_mutex_unlock(&s_status_lock);
}

bool receiver_stops(void)
{
    return s_stop;
}

int airspy_packet_types(uint8_t out[PACKET_TYPES])
{
    return packet_types(s_cfg.region, s_cfg.orion, out);
}

void airspy_get_status(airspy_status_t *out)
{
    pthread_mutex_lock(&s_status_lock);
    *out = s_status;
    out->idle_s = (uint32_t)((esp_timer_get_time() - s_received_at) / 1000000);
    pthread_mutex_unlock(&s_status_lock);
}

/* ---------------------------------------------------------- control requests */

/* Returns the number of data bytes transferred, or a negative libusb error. */
static int vendor_in(uint8_t request, uint16_t index, void *data, uint16_t len)
{
    return libusb_control_transfer(s_dev, LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR, request, 0, index, data, len,
                                   CTRL_TIMEOUT_MS);
}

static bool vendor_out(uint8_t request, uint16_t value, uint16_t index, void *data, uint16_t len)
{
    return libusb_control_transfer(s_dev, LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR, request, value, index, data, len,
                                   CTRL_TIMEOUT_MS) == len;
}

/* Several settings are sent as IN requests that return one status byte. */
static bool vendor_set(uint8_t request, uint16_t value)
{
    uint8_t reply;
    return vendor_in(request, value, &reply, 1) == 1;
}

/* ------------------------------------------------------------ device set-up */

static libusb_device *find_airspy(libusb_device **list, ssize_t count)
{
    for (ssize_t i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (!libusb_get_device_descriptor(list[i], &desc) && desc.idVendor == AIRSPY_VID && desc.idProduct == AIRSPY_PID) {
            return list[i];
        }
    }
    return NULL;
}

/* Whether there is one, no matter who uses it. */
static bool airspy_is_there(void)
{
    libusb_context *usb;
    libusb_device **list;
    if (libusb_init(&usb)) {
        return false;
    }
    const ssize_t count = libusb_get_device_list(usb, &list);
    const bool there = find_airspy(list, count);
    if (count >= 0) {
        libusb_free_device_list(list, 1);
    }
    libusb_exit(usb);
    return there;
}

/* Finds the first Airspy and gets hold of it. */
static result_t open_device(void)
{
    libusb_device **list;
    const ssize_t count = libusb_get_device_list(s_usb, &list);
    libusb_device *const found = find_airspy(list, count);
    const int speed = found ? libusb_get_device_speed(found) : LIBUSB_SPEED_UNKNOWN;
    const int err = found ? libusb_open(found, &s_dev) : 0;
    if (count >= 0) {
        libusb_free_device_list(list, 1);
    }
    if (!found) {
        return RESULT_ABSENT;
    }
    if (err) {
        s_dev = NULL;
        if (err == LIBUSB_ERROR_NO_DEVICE) {
            return RESULT_ABSENT; /* unplugged just now */
        }
        ESP_LOGE(TAG, "opening the Airspy: %s", libusb_error_name(err));
        receiver_set_state("No access to the Airspy's USB port", false);
        return RESULT_USELESS;
    }
    if (speed == LIBUSB_SPEED_LOW || speed == LIBUSB_SPEED_FULL) {
        receiver_set_state("Airspy did not connect at USB high speed; try another port or cable", false);
        return RESULT_USELESS;
    }
    /* Linux has a driver of its own for the Airspy, which some systems load. It is not
     * attached again later, because it would then send requests to the Airspy. */
    libusb_detach_kernel_driver(s_dev, 0);
    const int claim = libusb_claim_interface(s_dev, 0);
    if (claim == LIBUSB_ERROR_BUSY) {
        receiver_set_state("Another app is using the Airspy", false);
        return RESULT_USELESS;
    }
    if (claim) {
        ESP_LOGE(TAG, "USB interface: %s", libusb_error_name(claim));
        return RESULT_FAILED;
    }
    return RESULT_AGAIN;
}

static void close_device(void)
{
    if (s_dev) {
        libusb_release_interface(s_dev, 0);
        libusb_close(s_dev);
        s_dev = NULL;
    }
}

/* Whether the program is still wanted after a while. */
static bool rest(int ms)
{
    return !s_stop && !(xSemaphoreTake(s_wake, pdMS_TO_TICKS(ms)) && s_stop);
}

/* The Airspy may still be receiving, for example because this program was killed. Its
 * firmware can then end up in a state in which it locks up as soon as it is configured
 * or started again, and only unplugging it helps. A reboot always gives it a clean start.
 * The Airspy does not answer the request, but disappears and comes back as a new device. */
static result_t reboot_device(void)
{
    libusb_device *before = libusb_ref_device(libusb_get_device(s_dev));
    const int bus = libusb_get_bus_number(before), address = libusb_get_device_address(before);
    libusb_unref_device(before);
    vendor_out(REQ_REBOOT, 0, 0, NULL, 0);
    close_device();

    bool gone = false;
    for (int waited = 0; waited < REBOOT_MS; waited += 100) {
        if (!rest(100)) {
            return RESULT_AGAIN;
        }
        libusb_exit(s_usb); /* see the top of this file */
        s_usb = NULL;
        if (libusb_init(&s_usb)) {
            return RESULT_FAILED;
        }
        const result_t result = open_device();
        if (result == RESULT_ABSENT) {
            gone = true;
            continue;
        }
        if (!s_dev) {
            continue; /* it takes a moment until the new device can be opened */
        }
        libusb_device *dev = libusb_get_device(s_dev);
        const bool same = libusb_get_bus_number(dev) == bus && libusb_get_device_address(dev) == address;
        if (gone || !same || waited >= 2000) { /* by then, it has ignored the request */
            return result;
        }
        close_device();
    }
    return gone ? RESULT_ABSENT : RESULT_FAILED;
}

receiver_tuning_t receiver_tuning(void)
{
    s_retune = false; /* first, so that a change from now on is not missed */
    pthread_mutex_lock(&s_tuning);
    const receiver_tuning_t t = {
        .freq_hz = s_cfg.freq_hz,
        .gain = s_cfg.gain < RECEIVER_GAIN_MAX ? s_cfg.gain : RECEIVER_GAIN_MAX,
        .bias_tee = s_cfg.bias_tee,
    };
    pthread_mutex_unlock(&s_tuning);
    return t;
}

bool receiver_retuned(void)
{
    if (!s_retune) {
        return false;
    }
    s_quiet = (quiet_t) { 0 }; /* other meters may be heard now */
    return true;
}

/* Works while receiving, too. */
static bool tune(void)
{
    const receiver_tuning_t t = receiver_tuning();
    uint32_t freq = htole32(t.freq_hz);
    const uint8_t *g = GAINS[t.gain];
    ESP_LOGI(TAG, "%.3f MHz, gain %u (LNA %u, mixer %u, VGA %u)", t.freq_hz / 1e6, t.gain, g[0], g[1], g[2]);
    return vendor_out(REQ_SET_FREQ, 0, 0, &freq, 4) &&
           vendor_set(REQ_SET_LNA_AGC, 0) && vendor_set(REQ_SET_MIXER_AGC, 0) &&
           vendor_set(REQ_SET_LNA_GAIN, g[0]) && vendor_set(REQ_SET_MIXER_GAIN, g[1]) &&
           vendor_set(REQ_SET_VGA_GAIN, g[2]) &&
           vendor_out(REQ_GPIO_WRITE, t.bias_tee, GPIO_BIAS_TEE, NULL, 0);
}

void airspy_retune(const app_config_t *cfg)
{
    pthread_mutex_lock(&s_tuning);
    if (cfg->freq_hz != s_cfg.freq_hz || cfg->gain != s_cfg.gain || cfg->bias_tee != s_cfg.bias_tee) {
        s_cfg.freq_hz = cfg->freq_hz;
        s_cfg.gain = cfg->gain;
        s_cfg.bias_tee = cfg->bias_tee;
        s_retune = true;
    }
    pthread_mutex_unlock(&s_tuning);
}

void airspy_monitor(const amr_monitor_t *monitor)
{
    s_monitor = monitor;
}

uint32_t airspy_tuning_bandwidth(void)
{
    /* Tries for 3 MHz are 1.5 MHz apart. That also suits an RTL-SDR, which hears 2.4 MHz. */
    pthread_mutex_lock(&s_status_lock);
    const uint32_t bandwidth = s_status.bandwidth;
    pthread_mutex_unlock(&s_status_lock);
    return bandwidth > 3000000 ? bandwidth : 3000000;
}

bool receiver_start_decoder(uint32_t adc_rate, amr_format_t format, uint32_t device_rate)
{
    s_adc_rate = adc_rate;
    s_device_rate = device_rate;
    pthread_mutex_lock(&s_status_lock);
    s_status.bandwidth = s_is_rtlsdr ? RTLSDR_BANDWIDTH : s_cfg.iq_rate;
    pthread_mutex_unlock(&s_status_lock);
    if (s_cfg.region == REGION_EUROPE) {
        s_mbus = wmbus_radio_init(s_decoder_mem, adc_rate, format == AMR_FORMAT_PACKED12, s_on_frame, NULL);
        return s_mbus;
    }
    s_decoder = amr_decoder_init(s_decoder_mem, adc_rate, format, s_on_message, NULL);
    if (!s_decoder) {
        return false;
    }
    s_monitoring = NULL;
    if (s_cfg.orion) {
        orion_rx_begin(adc_rate, format);
        amr_decoder_watch(s_decoder, orion_rx_burst, NULL);
    }
    return true;
}

static result_t configure(void)
{
    char version[64] = "";
    if (vendor_in(REQ_VERSION_STRING, 0, version, sizeof(version) - 1) > 0) {
        ESP_LOGI(TAG, "firmware: %s", version);
    }
    receiver_set_device("Airspy", version);

    /* The device lists its sample rates; they are selected by position. */
    uint32_t rates[16] = { 0 }, count = 0;
    int index = -1;
    if (vendor_in(REQ_GET_SAMPLERATES, 0, &count, 4) != 4) {
        return RESULT_FAILED;
    }
    count = le32toh(count);
    if (count >= 1 && count <= 16 && vendor_in(REQ_GET_SAMPLERATES, count, rates, count * 4) == (int)count * 4) {
        for (uint32_t i = 0; i < count; i++) {
            ESP_LOGI(TAG, "supported bandwidth: %.1f MHz", le32toh(rates[i]) / 1e6);
            if (le32toh(rates[i]) == s_cfg.iq_rate) {
                index = (int)i;
            }
        }
    }
    if (index < 0) {
        receiver_set_state("This Airspy does not offer the selected bandwidth", false);
        return RESULT_USELESS;
    }

    bool ok = vendor_out(REQ_RECEIVER_MODE, 0, 0, NULL, 0);
    /* Firmware without 12-bit packing refuses this request. */
    const bool packed = ok && vendor_set(REQ_SET_PACKING, 1);
    ok = ok && vendor_set(REQ_SET_SAMPLERATE, (uint16_t)index) && tune();
    if (!ok) {
        receiver_set_state("Airspy did not accept its settings", false);
        return RESULT_FAILED;
    }
    ESP_LOGI(TAG, "%.0f MHz wide, %s samples", s_cfg.iq_rate / 1e6, packed ? "packed" : "16-bit");
    const uint32_t adc_rate = s_cfg.iq_rate * 2;
    return receiver_start_decoder(adc_rate, packed ? AMR_FORMAT_PACKED12 : AMR_FORMAT_U16, adc_rate) ? RESULT_AGAIN : RESULT_FAILED;
}

/* ------------------------------------------------------------------ decoding */

static void decode_step(const void *data, size_t bytes)
{
    if (s_mbus) {
        wmbus_radio_process(s_mbus, data, bytes);
        return;
    }
    const amr_monitor_t *monitor = s_monitor;
    if (monitor != s_monitoring) {
        amr_decoder_monitor(s_decoder, monitor);
        s_monitoring = monitor;
    }
    if (s_cfg.orion) {
        orion_rx_samples(data, bytes);
    }
    amr_decoder_process(s_decoder, data, bytes);
}

static void decode(const uint8_t *data, size_t bytes)
{
    for (size_t at = 0; at < bytes; at += STEP) {
        decode_step(data + at, bytes - at < STEP ? bytes - at : STEP);
    }
}

/* Returns the number of samples so far. */
static uint64_t get_stats(radio_stats_t *out)
{
    *out = (radio_stats_t) { 0 };
    if (s_mbus) {
        wmbus_radio_stats_t st;
        wmbus_radio_get_stats(s_mbus, &st);
        out->candidates = st.candidates;
        out->messages[PACKET_T1] = st.frames_t;
        out->messages[PACKET_C1] = st.frames_c;
        out->level_dbfs = st.level_dbfs;
        out->clip_percent = st.clip_percent;
        return st.samples;
    }
    amr_stats_t st;
    uint32_t orion[2];
    amr_decoder_get_stats(s_decoder, &st);
    orion_rx_count(orion);
    out->candidates = st.candidates;
    memcpy(out->messages, st.messages, sizeof(st.messages));
    out->messages[PACKET_ORION] = orion[0];
    out->messages[PACKET_ORION_ENDPOINT] = orion[1];
    out->level_dbfs = st.level_dbfs;
    out->clip_percent = st.clip_percent;
    return st.samples;
}

static void log_stats(const radio_stats_t *stats, float msps, float load)
{
    uint8_t types[PACKET_TYPES];
    char text[96] = "";
    const int count = airspy_packet_types(types);
    for (int i = 0, n = 0; i < count && n < (int)sizeof(text); i++) {
        n += snprintf(text + n, sizeof(text) - n, "%s%s %u", i ? ", " : "", packet_name(types[i]), stats->messages[types[i]]);
    }
    ESP_LOGI(TAG, "%.2f MS/s, level %.1f dBFS, clipping %.2f%%, DSP %.0f%%, messages: %s", msps, stats->level_dbfs,
             stats->clip_percent, load, text);
}

bool receiver_take(period_t *p, const void *data, size_t bytes)
{
    const int64_t before = esp_timer_get_time();
    decode(data, bytes);
    const int64_t now = esp_timer_get_time();
    p->busy += now - before;
    if (now - p->start < STATS_PERIOD_US) {
        return true;
    }
    radio_stats_t stats;
    const uint64_t samples = get_stats(&stats);
    if (p->inspected) {
        stats.clip_percent = 100.0f * p->clipped / p->inspected;
    }
    const float seconds = (now - p->start) / 1e6f;
    const float share = (samples - p->samples) / seconds / s_adc_rate, msps = share * s_device_rate / 1e6f;
    const float load = p->busy / seconds / 1e4f;
    uint32_t packets = 0;
    for (int i = 0; i < PACKET_TYPES; i++) {
        packets += stats.messages[i];
    }
    const bool restart = quiet_listened(&s_quiet, lroundf(seconds), packets - p->packets);
    pthread_mutex_lock(&s_status_lock);
    s_received_at = now;
    s_status.silent = quiet_too_long(&s_quiet);
    s_status.decoder = stats;
    s_status.rate_msps = msps;
    s_status.rate_percent = 100.0f * share;
    s_status.dsp_load = load;
    pthread_mutex_unlock(&s_status_lock);
    const bool lossy = p->measured && share < 0.98f;
    if (lossy) {
        ESP_LOGW(TAG, "losing samples: %.1f%% received", 100.0f * share);
    }
    /* The page shows this all the time, so the log only has it now and then. */
    if (lossy || !p->measured || now - p->logged >= 15 * 60 * 1000000LL) {
        log_stats(&stats, msps, load);
        p->logged = now;
    }
    p->samples = samples;
    p->packets = packets;
    p->start = now;
    p->busy = 0;
    p->clipped = p->inspected = 0;
    p->measured = true;
    if (restart) {
        ESP_LOGW(TAG, "no meter heard for %u s", s_quiet.silent_s);
        receiver_set_state("No meters heard any more; restarting", false);
    }
    return !restart;
}

/* --------------------------------------------------------------- streaming */

static void LIBUSB_CALL transfer_done(struct libusb_transfer *t)
{
    xQueueSend(s_done, &t, 0); /* the queue has room for every transfer */
}

static void *usb_events(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "usb");
    while (s_handle_events) {
        struct timeval wait = { .tv_usec = 100000 };
        libusb_handle_events_timeout_completed(s_usb, &wait, NULL);
    }
    return NULL;
}

static bool submit(struct libusb_transfer *t)
{
    libusb_fill_bulk_transfer(t, s_dev, AIRSPY_EP_IN, t->buffer, XFER_BYTES, transfer_done, NULL, 0);
    const int err = libusb_submit_transfer(t);
    if (err) {
        if (err != LIBUSB_ERROR_NO_DEVICE) {
            ESP_LOGE(TAG, "USB transfer: %s", libusb_error_name(err));
        }
        return false;
    }
    s_in_flight++;
    return true;
}

/* Returns whether anything was received. */
static bool receive(void)
{
    /* Resets the Airspy's data toggle, and the one of the computer. */
    libusb_clear_halt(s_dev, AIRSPY_EP_IN);
    /* The Airspy's data endpoint only answers while the receiver is on. Reads queued
     * earlier fail and halt the endpoint. */
    if (!vendor_out(REQ_RECEIVER_MODE, 1, 0, NULL, 0)) {
        receiver_set_state("Airspy did not start receiving", false);
        return false;
    }
    for (int i = 0; i < s_xfer_count; i++) {
        if (!submit(s_xfer[i])) {
            if (i >= XFER_MIN) {
                ESP_LOGW(TAG, "only %d USB buffers: other devices use the rest", i);
                break;
            }
            receiver_set_state("Could not start USB transfers", false);
            return false;
        }
    }

    period_t period = { .start = esp_timer_get_time() };
    bool received = false;
    while (!s_stop) {
        struct libusb_transfer *t;
        if (!xQueueReceive(s_done, &t, pdMS_TO_TICKS(1000))) {
            receiver_set_state("Airspy stopped sending; restarting", false);
            return received;
        }
        s_in_flight--;
        if (t->status == LIBUSB_TRANSFER_NO_DEVICE) {
            return received;
        }
        if (t->status != LIBUSB_TRANSFER_COMPLETED || t->actual_length != XFER_BYTES) {
            ESP_LOGE(TAG, "USB transfer status %d, %d bytes", t->status, t->actual_length);
            receiver_set_state("USB error; restarting", false);
            return received;
        }
        if (!received) {
            received = true;
            receiver_set_state("Receiving", true);
        }
        const bool go_on = receiver_take(&period, t->buffer, XFER_BYTES);
        if (!submit(t) || !go_on) {
            return true;
        }
        if (receiver_retuned() && !tune()) {
            receiver_set_state("Airspy did not accept its settings", false);
            return true;
        }
    }
    return true;
}

static bool stream(void)
{
    pthread_t events;
    s_handle_events = true;
    if (pthread_create(&events, NULL, usb_events, NULL)) {
        return false;
    }
    const bool received = receive();
    vendor_out(REQ_RECEIVER_MODE, 0, 0, NULL, 0); /* fails if it was unplugged */
    for (int i = 0; i < s_xfer_count; i++) {
        libusb_cancel_transfer(s_xfer[i]); /* fails for those that are not in flight */
    }
    while (s_in_flight) {
        struct libusb_transfer *t;
        if (!xQueueReceive(s_done, &t, pdMS_TO_TICKS(3000))) {
            /* The kernel may still write to these buffers. */
            ESP_LOGE(TAG, "%d transfers never returned", s_in_flight);
            _exit(2);
        }
        s_in_flight--;
    }
    s_handle_events = false;
    pthread_join(events, NULL);
    return received;
}

/* From finding the Airspy to losing it. */
static result_t airspy_session(void)
{
    if (libusb_init(&s_usb)) {
        s_usb = NULL;
        receiver_set_state("USB is not available", false);
        return RESULT_USELESS;
    }
    result_t result = open_device();
    if (result == RESULT_AGAIN) {
        ESP_LOGI(TAG, "rebooting the Airspy");
        result = reboot_device();
    }
    if (result == RESULT_AGAIN && !s_stop) {
        result = configure();
    }
    if (result == RESULT_AGAIN && !s_stop && !stream()) {
        result = RESULT_FAILED;
    }
    close_device();
    if (s_usb) {
        libusb_exit(s_usb);
        s_usb = NULL;
    }
    return result;
}

/* The same for the radio that the user chose. "Automatic" prefers the Airspy, as an RTL-SDR
 * may also be there for something else. */
static result_t session(void)
{
    s_is_rtlsdr = false;
    result_t result = s_cfg.receiver == RECEIVER_RTLSDR ? RESULT_ABSENT : airspy_session();
    if (result == RESULT_ABSENT && s_cfg.receiver != RECEIVER_AIRSPY && !s_stop) {
        s_is_rtlsdr = true;
        result = rtlsdr_session();
    }
    return result;
}

static void receive_all(void)
{
    static const char *const WAITING[RECEIVER_COUNT] = {
        [RECEIVER_AUTO] = "Waiting for a radio", [RECEIVER_AIRSPY] = "Waiting for Airspy", [RECEIVER_RTLSDR] = "Waiting for RTL-SDR",
    };
    int failed = 0;
    while (!s_stop) {
        const result_t result = session();
        if (s_stop) {
            break;
        }
        failed = result == RESULT_FAILED ? failed + 1 : 0;
        if (result == RESULT_ABSENT) {
            receiver_set_state(WAITING[s_cfg.receiver], false);
        } else if (failed >= UNRESPONSIVE) {
            receiver_set_state(s_is_rtlsdr ? "RTL-SDR is not responding; unplug it and plug it in again"
                                           : "Airspy is not responding; unplug it and plug it in again", false);
        }
        if (result == RESULT_AGAIN) {
            pthread_mutex_lock(&s_status_lock);
            s_status.restarts++;
            pthread_mutex_unlock(&s_status_lock);
        }
        const int wait = result == RESULT_USELESS || failed >= UNRESPONSIVE ? USELESS_MS : SEARCH_MS;
        const bool airspy_helps = s_is_rtlsdr && s_cfg.receiver == RECEIVER_AUTO;
        for (int waited = 0; waited < wait && rest(SEARCH_MS); waited += SEARCH_MS) {
            if (airspy_helps && airspy_is_there()) {
                break;
            }
        }
    }
}

/* Samples from a file, as fast as an Airspy would send them. */
static void replay(void)
{
    FILE *f = fopen(s_replay, "rb");
    uint8_t *data = malloc(XFER_BYTES);
    const uint32_t adc_rate = s_cfg.iq_rate * 2;
    if (!f || !data || !receiver_start_decoder(adc_rate, AMR_FORMAT_PACKED12, adc_rate)) {
        ESP_LOGE(TAG, "%s: %s", s_replay, strerror(errno));
        receiver_set_state("The recording cannot be played", false);
    } else {
        receiver_set_state("Receiving", true);
        period_t period = { .start = esp_timer_get_time() };
        const int64_t start = period.start;
        for (uint64_t bytes = 0; !s_stop;) {
            const size_t n = fread(data, 1, XFER_BYTES, f);
            if (n < XFER_BYTES) {
                rewind(f);
            }
            receiver_take(&period, data, n / 12 * 12);
            bytes += n;
            const int64_t due = start + (int64_t)(bytes / 1.5 / adc_rate * 1e6);
            const int64_t early = due - esp_timer_get_time();
            if (!n || early > 1000) {
                rest(n ? (int)(early / 1000) : 1000);
            }
        }
    }
    free(data);
    if (f) {
        fclose(f);
    }
}

static void sdr_task(void *arg)
{
    (void)arg;
    if (s_replay) {
        replay();
    } else {
        receive_all();
    }
    if (s_stop) {
        receiver_set_state("Stopped", false);
    }
    xSemaphoreGive(s_stopped);
}

/* Also runs before the program ends: an Airspy that is left sending may lock up. */
void airspy_stop(void)
{
    if (!atomic_exchange(&s_stop, true)) {
        xSemaphoreGive(s_wake);
        xSemaphoreTake(s_stopped, pdMS_TO_TICKS(STOP_TIMEOUT_MS));
    }
}

/* ------------------------------------------------------------------- start */

esp_err_t airspy_start(const app_config_t *cfg, const char *file, amr_message_cb_t on_message, wmbus_frame_cb_t on_frame)
{
    s_cfg = *cfg;
    s_cfg.orion = cfg->orion && cfg->region == REGION_AMERICA;
    s_replay = file;
    s_on_message = on_message;
    s_on_frame = on_frame;
    s_done = xQueueCreate(XFER_MAX, sizeof(struct libusb_transfer *));
    s_wake = xSemaphoreCreateBinary();
    s_stopped = xSemaphoreCreateBinary();
    s_decoder_mem = malloc(cfg->region == REGION_EUROPE ? wmbus_radio_size() : amr_decoder_size());
    ESP_RETURN_ON_FALSE(s_done && s_wake && s_stopped && s_decoder_mem, ESP_ERR_NO_MEM, TAG, "out of memory");

    while (!file && s_xfer_count < XFER_MAX) {
        struct libusb_transfer *t = libusb_alloc_transfer(0);
        ESP_RETURN_ON_FALSE(t && (t->buffer = malloc(XFER_BYTES)), ESP_ERR_NO_MEM, TAG, "out of memory");
        s_xfer[s_xfer_count++] = t;
    }
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(sdr_task, "sdr", 0, NULL, 0, NULL, 0) == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "out of memory");
    return esp_register_shutdown_handler(airspy_stop);
}
