/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * RTL-SDR on a USB port of the computer, by way of librtlsdr. Made for the RTL-SDR Blog V3
 * and V4L.
 *
 * One thread belongs to librtlsdr and only copies what arrives. This one converts and
 * decodes it, and can be late by as much as all blocks together hold.
 *
 * librtlsdr is under the GNU GPL; see THIRD_PARTY_NOTICES.md.
 */
#include "rtlsdr.h"

#include <libusb.h>
#include <pthread.h>
#include <rtl-sdr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "iq_to_real.h"

static const char *TAG = "rtlsdr";

#define BLOCK_BYTES 16384 /* a multiple of the 512-byte USB packet and of IQ_GROUP */
#define BLOCKS 64         /* 218 ms */
#define TRANSFERS 16
#define SILENCE_MS 1000
#define STOP_MS 5000

_Static_assert(RTLSDR_BANDWIDTH == IQ_RATE && BLOCK_BYTES % IQ_GROUP == 0, "see iq_to_real.h");

typedef struct {
    uint32_t bytes;
    uint8_t data[BLOCK_BYTES];
} block_t;

static rtlsdr_dev_t *s_dev;
static int s_gains[64], s_gain_count; /* in tenths of a dB */
static block_t *s_blocks;
static QueueHandle_t s_free, s_full;  /* block_t *; NULL: that was all */
static atomic_bool s_over;            /* librtlsdr is done */

/* ------------------------------------------------------------ device set-up */

/* Gets hold of the first RTL-SDR that nobody else uses. */
static result_t open_device(void)
{
    const uint32_t count = rtlsdr_get_device_count();
    int problem = 0;
    for (uint32_t i = 0; i < count; i++) {
        s_dev = NULL;
        const int err = rtlsdr_open(&s_dev, i);
        if (!err && s_dev) {
            return RESULT_AGAIN;
        }
        /* If Linux's own driver does not let go, there is no error, but no device either. */
        const int why = err ? err : LIBUSB_ERROR_BUSY;
        if (why != LIBUSB_ERROR_NO_DEVICE && problem != LIBUSB_ERROR_BUSY) {
            problem = why;
        }
    }
    s_dev = NULL;
    switch (problem) {
    case 0:
        return RESULT_ABSENT; /* or unplugged just now */
    case LIBUSB_ERROR_BUSY:
        receiver_set_state("Another app is using the RTL-SDR", false);
        return RESULT_USELESS;
    case LIBUSB_ERROR_ACCESS:
        receiver_set_state("No access to the RTL-SDR's USB port", false);
        return RESULT_USELESS;
    default:
        ESP_LOGE(TAG, "opening the RTL-SDR: %d", problem);
        return RESULT_FAILED;
    }
}

/* Works while receiving, too. */
static bool tune(void)
{
    const receiver_tuning_t t = receiver_tuning();
    /* Tuners have different numbers of steps: 29 in the case of the R820T. */
    const int gain = s_gains[(t.gain * (unsigned)(s_gain_count - 1) + RECEIVER_GAIN_MAX / 2) / RECEIVER_GAIN_MAX];
    ESP_LOGI(TAG, "%.3f MHz, gain %u (%.1f dB)", t.freq_hz / 1e6, t.gain, gain / 10.0);
    return rtlsdr_set_center_freq(s_dev, t.freq_hz) >= 0 && rtlsdr_set_tuner_gain(s_dev, gain) >= 0 &&
           rtlsdr_set_bias_tee(s_dev, t.bias_tee) >= 0;
}

static const char *tuner_name(enum rtlsdr_tuner type)
{
    switch (type) {
    case RTLSDR_TUNER_E4000:
        return "E4000";
    case RTLSDR_TUNER_FC0012:
        return "FC0012";
    case RTLSDR_TUNER_FC0013:
        return "FC0013";
    case RTLSDR_TUNER_FC2580:
        return "FC2580";
    case RTLSDR_TUNER_R820T: /* its successors R820T2 and R860 look the same */
        return "R820T";
    case RTLSDR_TUNER_R828D:
        return "R828D";
    default:
        return NULL;
    }
}

static bool configure(void)
{
    char maker[256] = "", product[256] = "", details[64];
    const char *tuner = tuner_name(rtlsdr_get_tuner_type(s_dev));
    if (!tuner) { /* it does not answer, or is of a kind that nobody has any more */
        ESP_LOGE(TAG, "the tuner does not answer");
        return false;
    }
    rtlsdr_get_usb_strings(s_dev, maker, product, NULL);
    if (!strcmp(maker, "RTLSDRBlog") && !strcmp(product, "Blog V4L")) {
        tuner = "R828S"; /* looks like an R820T; librtlsdr goes by the names, too */
    }
    snprintf(details, sizeof(details), "%.24s %.24s, %s", maker, product, tuner);
    ESP_LOGI(TAG, "%s", details);
    receiver_set_device("RTL-SDR", details);

    const int count = rtlsdr_get_tuner_gains(s_dev, NULL);
    if (count < 1 || count > (int)(sizeof(s_gains) / sizeof(s_gains[0]))) {
        return false;
    }
    s_gain_count = rtlsdr_get_tuner_gains(s_dev, s_gains);
    if (rtlsdr_set_sample_rate(s_dev, IQ_RATE) < 0 || rtlsdr_set_tuner_gain_mode(s_dev, 1) < 0 ||
            rtlsdr_set_agc_mode(s_dev, 0) < 0 || !tune() || rtlsdr_reset_buffer(s_dev) < 0) {
        receiver_set_state("RTL-SDR did not accept its settings", false);
        return false;
    }
    return receiver_start_decoder(IQ_REAL_RATE, AMR_FORMAT_U16, IQ_RATE);
}

/* --------------------------------------------------------------- streaming */

/* Its buffer goes back to the USB port right after this. */
static void on_data(unsigned char *data, uint32_t bytes, void *ctx)
{
    (void)ctx;
    block_t *b;
    if (bytes > BLOCK_BYTES || !xQueueReceive(s_free, &b, 0)) {
        return; /* too late: this shows as missing samples */
    }
    memcpy(b->data, data, bytes);
    b->bytes = bytes;
    xQueueSend(s_full, &b, 0); /* has room for all of them */
}

static void *usb_reader(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "usb");
    rtlsdr_read_async(s_dev, on_data, NULL, TRANSFERS, BLOCK_BYTES); /* until it is cancelled or unplugged */
    s_over = true;
    block_t *none = NULL;
    xQueueSend(s_full, &none, 0);
    return NULL;
}

/* Returns whether anything was received. */
static bool receive(iq_to_real_t *converter, uint16_t *samples)
{
    period_t period = { .start = esp_timer_get_time() };
    bool received = false;
    while (!receiver_stops()) {
        block_t *b;
        if (!xQueueReceive(s_full, &b, pdMS_TO_TICKS(SILENCE_MS))) {
            receiver_set_state("RTL-SDR stopped sending; restarting", false);
            return received;
        }
        if (!b) {
            receiver_set_state(received ? "RTL-SDR disconnected; restarting" : "Could not start USB transfers", false);
            return received;
        }
        const size_t count = iq_to_real(converter, b->data, b->bytes, samples, &period.clipped);
        period.inspected += b->bytes;
        xQueueSend(s_free, &b, 0);
        if (!received) {
            received = true;
            receiver_set_state("Receiving", true);
        }
        if (!receiver_take(&period, samples, count * sizeof(samples[0]))) {
            return true;
        }
        if (receiver_retuned() && !tune()) {
            receiver_set_state("RTL-SDR did not accept its settings", false);
            return true;
        }
    }
    return true;
}

/* All blocks are free again after this. The memory is kept for the next time. */
static bool prepare_blocks(void)
{
    if (!s_blocks) {
        s_free = xQueueCreate(BLOCKS, sizeof(block_t *));
        s_full = xQueueCreate(BLOCKS + 1, sizeof(block_t *));
        s_blocks = s_free && s_full ? malloc(BLOCKS * sizeof(*s_blocks)) : NULL;
        if (!s_blocks) {
            ESP_LOGE(TAG, "out of memory");
            return false;
        }
    }
    block_t *b;
    while (xQueueReceive(s_free, &b, 0) || xQueueReceive(s_full, &b, 0)) {
    }
    for (int i = 0; i < BLOCKS; i++) {
        b = &s_blocks[i];
        xQueueSend(s_free, &b, 0);
    }
    return true;
}

static bool stream(void)
{
    static iq_to_real_t converter;
    static uint32_t samples[BLOCK_BYTES / IQ_GROUP * IQ_GROUP_REAL / 2]; /* two in each; the decoders want this alignment */
    iq_to_real_init(&converter);
    s_over = false;
    pthread_t reader;
    if (!prepare_blocks() || pthread_create(&reader, NULL, usb_reader, NULL)) {
        return false;
    }
    const bool received = receive(&converter, (uint16_t *)samples);
    /* Again and again, as it has no effect while librtlsdr is still starting. */
    for (int waited = 0; !s_over; waited += 10) {
        if (waited >= STOP_MS) {
            /* The kernel may still write to its buffers. */
            ESP_LOGE(TAG, "the USB transfers never returned");
            _exit(2);
        }
        rtlsdr_cancel_async(s_dev);
        usleep(10000);
    }
    pthread_join(reader, NULL);
    return received;
}

result_t rtlsdr_session(void)
{
    result_t result = open_device();
    if (result != RESULT_AGAIN) {
        return result;
    }
    if (receiver_stops()) {
        result = RESULT_AGAIN;
    } else if (!configure() || !stream()) {
        result = RESULT_FAILED;
    }
    rtlsdr_close(s_dev);
    s_dev = NULL;
    return result;
}
