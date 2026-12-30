/* SPDX-License-Identifier: Apache-2.0
 *
 * Takes the place of librtlsdr in test_app.py: as much of it as rtlsdr.c uses, without any USB.
 * In the folder $FAKE_RTLSDR, "signal" has what the stick receives, "state" what is the matter
 * with it, and the calls are added to "calls". */
#include <rtl-sdr.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct rtlsdr_dev {
    atomic_bool running, cancel;
};

static const char *path(const char *name)
{
    static _Thread_local char text[512];
    snprintf(text, sizeof(text), "%s/%s", getenv("FAKE_RTLSDR"), name);
    return text;
}

static bool state_is(const char *what)
{
    char now[32] = "";
    FILE *f = fopen(path("state"), "r");
    if (f) {
        now[fread(now, 1, sizeof(now) - 1, f)] = 0;
        fclose(f);
    }
    return !strcmp(now, what);
}

static int call(const char *format, ...)
{
    FILE *f = fopen(path("calls"), "a");
    va_list ap;
    va_start(ap, format);
    vfprintf(f, format, ap);
    va_end(ap);
    fclose(f);
    return 0;
}

uint32_t rtlsdr_get_device_count(void)
{
    return !state_is("absent");
}

int rtlsdr_open(rtlsdr_dev_t **dev, uint32_t index)
{
    if (index || state_is("busy")) {
        return index ? -1 : -6;
    }
    if (state_is("kept by Linux")) {
        return 0; /* this is what the real one does, too */
    }
    *dev = calloc(1, sizeof(**dev));
    return call("open\n");
}

int rtlsdr_close(rtlsdr_dev_t *dev)
{
    if (dev->running) {
        abort();
    }
    free(dev);
    return call("close\n");
}

int rtlsdr_get_usb_strings(rtlsdr_dev_t *dev, char *maker, char *product, char *serial)
{
    (void)dev;
    (void)serial;
    strcpy(maker, "RTLSDRBlog");
    strcpy(product, state_is("V4L") ? "Blog V4L" : "Blog V3");
    return 0;
}

enum rtlsdr_tuner rtlsdr_get_tuner_type(rtlsdr_dev_t *dev)
{
    (void)dev;
    return state_is("hangs") ? RTLSDR_TUNER_UNKNOWN : RTLSDR_TUNER_R820T;
}

int rtlsdr_get_tuner_gains(rtlsdr_dev_t *dev, int *gains)
{
    static const int GAINS[] = { 0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372,
                                 386, 402, 421, 434, 439, 445, 480, 496 };
    (void)dev;
    if (gains) {
        memcpy(gains, GAINS, sizeof(GAINS));
    }
    return sizeof(GAINS) / sizeof(GAINS[0]);
}

#define SETTING(name, type) \
    int rtlsdr_##name(rtlsdr_dev_t *dev, type value) \
    { \
        (void)dev; \
        return call(#name " %d\n", (int)value); \
    }
SETTING(set_center_freq, uint32_t)
SETTING(set_tuner_gain, int)
SETTING(set_tuner_gain_mode, int)
SETTING(set_agc_mode, int)
SETTING(set_bias_tee, int)
SETTING(set_sample_rate, uint32_t)

int rtlsdr_reset_buffer(rtlsdr_dev_t *dev)
{
    (void)dev;
    return 0;
}

int rtlsdr_read_async(rtlsdr_dev_t *dev, rtlsdr_read_async_cb_t cb, void *ctx, uint32_t count, uint32_t bytes)
{
    (void)count;
    unsigned char *data = malloc(bytes);
    FILE *f = fopen(path("signal"), "rb");
    if (!data || !f) {
        abort();
    }
    usleep(20000); /* cancelling has no effect before this */
    dev->running = true;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    while (!dev->cancel && !state_is("absent")) {
        if (state_is("silent")) {
            usleep(10000);
            clock_gettime(CLOCK_MONOTONIC, &next);
            continue;
        }
        if (fread(data, 1, bytes, f) < bytes) {
            rewind(f);
            continue;
        }
        cb(data, bytes, ctx);
        next.tv_nsec += (long)(bytes / 4.8e6 * 1e9);
        if (next.tv_nsec >= 1000000000) {
            next.tv_nsec -= 1000000000;
            next.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    }
    fclose(f);
    free(data);
    dev->running = false;
    return 0;
}

int rtlsdr_cancel_async(rtlsdr_dev_t *dev)
{
    if (!dev->running) {
        return -2;
    }
    dev->cancel = true;
    return 0;
}
