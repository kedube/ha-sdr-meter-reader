/* SPDX-License-Identifier: Apache-2.0
 *
 * Writes what an Airspy would send near a few made-up meters, for --replay.
 *   make_signal america|europe <bandwidth in Hz> <seconds> <file>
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
        fwrite(out, 1, transmit(&ch, chips, n, out, 0.05, 0.2 - n / 32768.0), s_file);
    }
    signal_t s = { .rate = rate, .max = rate, .noise = NOISE, .random = 0x9E3779B97F4A7C15u };
    s.out = malloc(s.max * sizeof(*s.out));
    signal_quiet(&s, 0.05);
    signal_orion(&s, (signal_key_t) { 300, rate / 4 + 0.5e6, 50e3, 100e3, 0 }, 7654321, 45100);
    signal_quiet(&s, 0.05);
    s.count -= s.count % 4096;
    fwrite(out, 1, signal_pack(s.out, s.count, true, out), s_file);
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
        fwrite(out, 1, signal_pack(s.out, s.count, true, out), s_file);
    }
    free(s.out);
    free(out);
}

int main(int argc, char **argv)
{
    s_file = argc == 5 ? fopen(argv[4], "wb") : NULL;
    if (!s_file) {
        fputs("make_signal america|europe <bandwidth in Hz> <seconds> <file>\n", stderr);
        return 1;
    }
    const uint32_t rate = 2 * (uint32_t)atoi(argv[2]);
    (argv[1][0] == 'a' ? america : europe)(rate, atof(argv[3]));
    return fclose(s_file) ? 1 : 0;
}
