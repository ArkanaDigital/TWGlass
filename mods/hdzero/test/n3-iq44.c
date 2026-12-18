// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <limits.h>
#include <string.h>
#include "../n3/iq44.h"
#include "../n3/radio_iqp.h"

static void interleaved(void) {
    const uint8_t raw[] = {
        0xff, // deliberately unaligned
        0xff, 0xff, 0x00, 0x00,  0xff, 0x7f, 0x00, 0x80,
        0x70, 0x00, 0x80, 0xff,  0x80, 0x00, 0x7f, 0xff,
        0x1f, 0x00, 0xef, 0xff,  0xf0, 0xff, 0x20, 0x00,
    };
    uint8_t out[5] = {0xa5, 0, 0, 0, 0x5a};
    hdz_n3_pack_iq44(out + 1, raw + 1, 3, 8, 4);
    assert(out[1] == 0xf0 && out[2] == 0x78 && out[3] == 0x1e);
    hdz_n3_pack_iq44(out + 1, raw + 5, 3, 8, 4);
    assert(out[1] == 0x78 && out[2] == 0x78 && out[3] == 0xf2);
    assert(out[0] == 0xa5 && out[4] == 0x5a);
    hdz_n3_pack_iq44(NULL, NULL, 0, 8, 4);
}

static unsigned reference(int value, int step) {
    int code = value / step - (value % step < 0);
    if (code < -8) return 8;
    if (code > 7) return 7;
    return code < 0 ? code + 16 : code;
}

static void radio(void) {
    enum { PAIRS = 65536 };
    static uint32_t src[2 * PAIRS], words[PAIRS / 4 + 2];
    static uint8_t expected[PAIRS];
    src[1] = 0x80007fffu;
    assert(hdz_radio_shift(src, PAIRS) == 0); // ignore ANT3 peaks
    for (int i = 0; i < PAIRS; ++i) {
        uint16_t iv = (uint16_t)(i - 32768), qv = (uint16_t)(32767 - i);
        src[2*i] = (uint32_t)qv << 16 | iv;
        src[2*i+1] = ~src[2*i];
    }
    assert(hdz_radio_shift(src, PAIRS) == 12);
    words[0] = words[PAIRS / 4 + 1] = 0xa55a1234u;
    for (unsigned shift = 0; shift <= 12; ++shift) {
        hdz_n3_pack_iq44(expected, src, PAIRS, 8, shift);
        hdz_radio_pack(words + 1, src, PAIRS, shift);
        assert(!memcmp(words + 1, expected, PAIRS));
        assert(words[0] == 0xa55a1234u && words[PAIRS / 4 + 1] == 0xa55a1234u);
    }
    // Every second sample gives the bytes of the even pairs.
    hdz_n3_pack_iq44(expected, src, PAIRS / 2, 16, 3);
    hdz_radio_pack2(words + 1, src, PAIRS / 2, 3);
    assert(!memcmp(words + 1, expected, PAIRS / 2));
}

static void ring_wrap(void) {
    static uint32_t tail[8], head[(HDZ_PAIRS - 4)*2], packet[HDZ_PACKET_BYTES / 4];
    tail[0] = 0x00010002;
    head[0] = 0x80007fff;
    hdz_radio_packet(packet, 65535, tail, 4, head);
    assert(packet[0] == 0x31505149 && packet[1] == 0x0c22ffff);
    assert(packet[2] == HDZ_PAIRS && packet[3] == 0);
    assert(packet[4] == 0 && packet[5] == 0x78);
    // The same packet from a ring at twice the rate. The sample between is not used.
    static uint32_t tail2[16], head2[(HDZ_PAIRS - 4)*4];
    tail2[0] = 0x00010002;
    tail2[2] = 0x7fff7fff;
    head2[0] = 0x80007fff;
    hdz_radio_packet_at(packet, 65535, tail2, 4, head2, 1);
    assert(packet[1] == 0x0c22ffff && packet[4] == 0 && packet[5] == 0x78);
}

int main(void) {
    ring_wrap();
    interleaved();
    radio();
    // Exercise each signed 16-bit value in both nibbles at every supported shift.
    static uint8_t pairs[65536 * 4], out[65536];
    for (int i = 0; i < 65536; ++i) {
        uint16_t iv = (uint16_t)(i - 32768), qv = (uint16_t)(32767 - i);
        pairs[4*i] = (uint8_t)iv;
        pairs[4*i+1] = iv >> 8;
        pairs[4*i+2] = (uint8_t)qv;
        pairs[4*i+3] = qv >> 8;
    }
    for (unsigned shift = 0; shift <= 13; ++shift) {
        hdz_n3_pack_iq44(out, pairs, sizeof out, 4, shift == 13 ? UINT_MAX : shift);
        int step = 1 << (shift > 12 ? 12 : shift);
        for (int i = 0; i < 65536; ++i) {
            unsigned hi = reference(i - 32768, step), lo = reference(32767 - i, step);
            assert(out[i] == (hi << 4 | lo));
        }
    }
    return 0;
}
