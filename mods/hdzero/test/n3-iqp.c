// SPDX-License-Identifier: AGPL-3.0-or-later
// The radio's packets in plain C. n3-iqp-asm.c holds the assembly against the same arithmetic.
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "../n3/radio_iqp.h"

enum { PAIRS = 65536 };
static uint32_t ring[4 * PAIRS], words[PAIRS / 2 + 2];

static int reference(int value, int step) {
    const int code = value / step - (value % step < 0);
    return code < -128 ? -128 : code > 127 ? 127 : code;
}

static void every_value(void) {
    for (int i = 0; i < PAIRS; ++i) {
        ring[4*i] = (uint32_t)(uint16_t)(32767 - i) << 16 | (uint16_t)(i - 32768);
        ring[4*i + 1] = ring[4*i + 2] = ring[4*i + 3] = ~ring[4*i];  // ANT3, and the sample between
    }
    assert(hdz_radio_shift(ring, PAIRS) == 8);
    words[0] = words[PAIRS / 2 + 1] = 0xa55a1234u;
    for (unsigned shift = 0; shift <= 8; shift += 2) {
        hdz_radio_pack(words + 1, ring, PAIRS, shift);
        const int8_t *out = (const int8_t *)(words + 1);
        for (int i = 0; i < PAIRS; ++i)
            assert(out[2*i] == reference(i - 32768, 1 << shift) && out[2*i + 1] == reference(32767 - i, 1 << shift));
        assert(words[0] == 0xa55a1234u && words[PAIRS / 2 + 1] == 0xa55a1234u);
    }
}

static void scale(void) {
    static const struct { uint32_t peak; unsigned shift; } want[] = {
        {0, 0}, {127, 0}, {128, 2}, {511, 2}, {512, 4}, {2047, 4}, {2048, 6}, {8191, 6}, {8192, 8}, {32767, 8}, {0x8000, 8},
    };
    for (unsigned i = 0; i < sizeof want / sizeof *want; ++i)
        for (int half = 0; half < 2; ++half) {
            uint32_t two[8 * 32] = { [1] = 0x80007fffu };  // ANT3 does not count
            two[4 * 32] = want[i].peak << 16 * half;
            assert(hdz_radio_shift(two, 64) == want[i].shift);
        }
}

static void ring_wrap(void) {
    static uint32_t tail[4 * 4], head[4 * (HDZ_PAIRS - 4)], packet[HDZ_PACKET_BYTES / 4];
    tail[0] = 0x00010002;
    tail[2] = 0x7fff7fff;       // the sample between is not used
    head[0] = 0x80007fff;       // one scale, from the peak of both parts
    head[4] = 0xff00ffff;
    hdz_radio_packet(packet, 65535, tail, 4, head);
    assert(packet[0] == 0x31505149 && packet[1] == 0x0828ffff);
    assert(packet[2] == HDZ_PAIRS && packet[3] == 0);
    assert(packet[4] == 0 && packet[5] == 0 && packet[6] == 0xffff807fu);
}

// The gain follows this number, so it has to mean the same at every shift
static void level(void) {
    static uint32_t src[4 * HDZ_PAIRS], packet[HDZ_PACKET_BYTES / 4];
    for (int peak = 100; peak < 32768; peak *= 2) {
        unsigned seed = 1;
        for (unsigned i = 0; i < HDZ_PAIRS; ++i) {
            seed = seed * 1103515245u + 12345u;
            const int a = (int)(seed >> 16) % (2 * peak + 1) - peak, b = (int)(seed >> 8 & 0xffff) % (2 * peak + 1) - peak;
            src[4*i] = (uint32_t)(uint16_t)b << 16 | (uint16_t)a;
        }
        hdz_radio_packet(packet, 0, src, HDZ_PAIRS, src);
        const int got = (int)hdz_radio_level((const uint8_t *)packet);
        assert(got > peak * 0.42 && got < peak * 0.58);   // evenly spread samples: half the peak
    }
}

int main(void) {
    every_value();
    scale();
    ring_wrap();
    level();
    return 0;
}
