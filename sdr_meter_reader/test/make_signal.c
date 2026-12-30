/* SPDX-License-Identifier: Apache-2.0
 *
 * Writes what an Airspy would send near a few made-up meters, for --replay.
 *   make_signal america|europe <bandwidth in Hz> <seconds> <file>
 * Or what an RTL-SDR would send there:
 *   make_signal america|europe rtlsdr <seconds> <file>
 *
 * The meters are those that test_app.py expects. The transmitters are the ones of the
 * decoders' own tests. */
#define main decoder_tests
#include "../src/upstream/test/host/test_decoder.c"
#undef main
#include "../src/upstream/test/host/aes.h"
#include "../src/upstream/test/host/fsk_signal.h"

/* The same all the time: the decoders take a sudden change for a signal. */
#define NOISE 30

static FILE *s_file;
static bool s_rtlsdr;

/* An RTL-SDR's I and Q, from an Airspy with 6 MHz bandwidth: moves the middle of the band to
 * zero, and keeps every fifth sample after a low-pass. */
static void write_iq(const uint32_t *packed, size_t bytes)
{
    enum { TAPS = 101 };
    static double taps[TAPS], i[TAPS], q[TAPS], sum;
    static size_t at;
    for (int k = 0; k < TAPS && at == 0; k++) {
        const double t = k - (TAPS - 1) / 2.0, x = 2 * M_PI * 1.05e6 / 12e6 * t;
        taps[k] = (t ? sin(x) / x : 1) * (0.54 + 0.46 * cos(2 * M_PI * t / (TAPS - 1)));
        sum += taps[k];
    }
    for (; bytes >= 12; bytes -= 12, packed += 3) {
        const uint32_t a = packed[0], b = packed[1], c = packed[2];
        const uint32_t sample[8] = { a >> 20, a >> 8 & 0xFFF, (a & 0xFF) << 4 | b >> 28, b >> 16 & 0xFFF,
                                     b >> 4 & 0xFFF, (b & 0xF) << 8 | c >> 24, c >> 12 & 0xFFF, c & 0xFFF };
        for (int s = 0; s < 8; s++, at++) {
            static const int COS[4] = { 1, 0, -1, 0 }, SIN[4] = { 0, -1, 0, 1 }; /* of -90 degrees each */
            const double x = (sample[s] - 2048.0) / 2048;
            i[at % TAPS] = x * COS[at % 4];
            q[at % TAPS] = x * SIN[at % 4];
            if (at % 5) {
                continue;
            }
            double re = 0, im = 0;
            for (size_t k = 0; k < TAPS; k++) {
                re += taps[k] * i[(at + 1 + k) % TAPS];
                im += taps[k] * q[(at + 1 + k) % TAPS];
            }
            /* Half of the energy is at the negative frequency, which is gone now. */
            fputc((int)fmin(255, fmax(0, 127.5 + 255 * re / sum + 0.5)), s_file);
            fputc((int)fmin(255, fmax(0, 127.5 + 255 * im / sum + 0.5)), s_file);
        }
    }
}

static void write_samples(const uint32_t *packed, size_t bytes)
{
    if (s_rtlsdr) {
        write_iq(packed, bytes);
    } else {
        fwrite(packed, 1, bytes, s_file);
    }
}

static void america(uint32_t rate, double seconds)
{
    static const amr_message_t METERS[] = {
        { .protocol = AMR_PROTO_SCM, .id = 12345678, .type = 7, .consumption = 4452670 },
        { .protocol = AMR_PROTO_SCM_PLUS, .id = 87001234, .type = 12, .consumption = 73120 },
        { .protocol = AMR_PROTO_R900, .id = 1550000001, .type = 1, .consumption = 946730, .leak_now = 1, .leak = 2 },
        { .protocol = AMR_PROTO_IDM, .id = 55512345, .type = 7, .consumption = 1029384 },
    };
    const channel_t ch = { rate, AMR_FORMAT_PACKED12, 500, NOISE, 0, 100e3, 0 };
    uint32_t *out = malloc((size_t)(rate * 0.4) * 2);
    uint8_t chips[1472];
    for (int i = 0; i * 0.25 < seconds; i++) {
        const size_t n = encode(&METERS[i % 4], chips);
        write_samples(out, transmit(&ch, chips, n, out, 0.05, 0.2 - n / 32768.0));
    }
    signal_t s = { .rate = rate, .max = rate, .noise = NOISE, .random = 0x9E3779B97F4A7C15u };
    s.out = malloc(s.max * sizeof(*s.out));
    signal_quiet(&s, 0.05);
    signal_orion(&s, (signal_key_t) { 300, rate / 4 + 0.5e6, 50e3, 100e3, 0 }, 7654321, 45100);
    signal_quiet(&s, 0.05);
    s.count -= s.count % 4096;
    write_samples(out, signal_pack(s.out, s.count, true, out));
    free(s.out);
    free(out);
}

/* A water meter with 123.456 m³ or so. With `key`, it encrypts that (security mode 5). */
static size_t water_meter(uint8_t *f, uint32_t number, uint32_t litres, const uint8_t *key)
{
    const uint8_t head[15] = {
        30, 0x44, 0x2D, 0x2C, (uint8_t)number, (uint8_t)(number >> 8), (uint8_t)(number >> 16), (uint8_t)(number >> 24), 0x1B, 0x07,
        0x7A, 42, 0, key ? 0x10 : 0, key ? 0x05 : 0,
    };
    const uint8_t plain[16] = {
        0x2F, 0x2F, 0x04, 0x13, (uint8_t)litres, (uint8_t)(litres >> 8), (uint8_t)(litres >> 16), (uint8_t)(litres >> 24),
        0x2F, 0x2F, 0x2F, 0x2F, 0x2F, 0x2F, 0x2F, 0x2F,
    };
    memcpy(f, head, sizeof(head));
    memcpy(f + 15, plain, sizeof(plain));
    if (key) {
        uint8_t block[16];
        memcpy(block, head + 2, 8);
        memset(block + 8, head[11], 8);
        for (int i = 0; i < 16; i++) {
            block[i] ^= plain[i];
        }
        test_aes(key, false, block);
        memcpy(f + 15, block, sizeof(block));
    }
    return 31;
}

static void europe(uint32_t rate, double seconds)
{
    static const uint8_t KEY[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    signal_t s = { .rate = rate, .max = rate, .noise = NOISE, .random = 0x9E3779B97F4A7C15u };
    s.out = malloc(s.max * sizeof(*s.out));
    uint32_t *out = malloc(s.max * 2);
    for (int i = 0; i * 0.25 < seconds; i++) {
        uint8_t frame[64];
        const size_t n = i % 2 ? water_meter(frame, 0x87654321, 98765, KEY) : water_meter(frame, 0x12345678, 123456, NULL);
        s.count = 0;
        signal_quiet(&s, 0.12);
        signal_wmbus(&s, (signal_key_t) { 200, rate / 4.0, 50e3, 100e3, 0 }, 'T', 'A', frame, n);
        signal_quiet(&s, 0.12);
        s.count -= s.count % 4096;
        write_samples(out, signal_pack(s.out, s.count, true, out));
    }
    free(s.out);
    free(out);
}

int main(int argc, char **argv)
{
    s_file = argc == 5 ? fopen(argv[4], "wb") : NULL;
    if (!s_file) {
        fputs("make_signal america|europe <bandwidth in Hz>|rtlsdr <seconds> <file>\n", stderr);
        return 1;
    }
    s_rtlsdr = !strcmp(argv[2], "rtlsdr");
    const uint32_t rate = s_rtlsdr ? 12000000 : 2 * (uint32_t)atoi(argv[2]);
    (argv[1][0] == 'a' ? america : europe)(rate, atof(argv[3]));
    return fclose(s_file) ? 1 : 0;
}
