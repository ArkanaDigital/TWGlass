// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>

// N3 live stream. Each USB slot holds exactly one complete little-endian IQP1
// packet. Keeping the existing 8 KiB transfer size avoids a short USB packet.
#define CMD_HDZ_IQP       0x485au
#define HDZ_HEADER_BYTES  16u
#define HDZ_PACKET_BYTES  8192u
#define HDZ_PAIRS         ((HDZ_PACKET_BYTES - HDZ_HEADER_BYTES) / 2u)  // I, then Q, 8 bits each
#define HDZ_PACKETS       64u
#define HDZ_WIRE_TOTAL    (HDZ_PACKETS * HDZ_PACKET_BYTES)

// On its second scan slot the radio fills the ring at 30.72 MS/s through a
// 20 MHz filter (N3 2026-12-18, docs/safety.md). Every second sample is sent:
// 15.36 MS/s, and only noise from 7.68 to 9.6 MHz folds in. A sample is one
// word of ANT2 and one of ANT3, so the pairs to send are four words apart.

// The packet's scale. Only even shifts, as each needs its own packing loop: a
// step of two instead of one costs less than 1 dB of EVM (docs/safety.md).
static inline unsigned hdz_radio_shift(const volatile uint32_t *src, uint32_t count) {
    unsigned peak = 0, shift = 0;
    for (uint32_t i = 0; i < count; i += 32) {
        uint32_t w = src[4*i];
        int a = (int16_t)w, b = (int16_t)(w >> 16);
        unsigned x = a < 0 ? -a : a, y = b < 0 ? -b : b;
        if (x > peak) peak = x;
        if (y > peak) peak = y;
    }
    while (shift < 8u && (peak >> shift) > 127u) shift += 2;
    return shift;
}

#if defined(__thumb2__) && defined(__GNUC__)
// The receive ring is uncached and one load per sample was too slow for it (N3
// 2026-12-17). A burst of five words holds the first and the third of four
// samples. The halves are sorted into I and Q, limited, and shifted together.
#define HDZ_TWO(to, bits, lsr) \
    "ldmia %[src], {r4, r5, r6, r8, r9}\n add %[src], %[src], #32\n" \
    "pkhbt r5, r4, r9, lsl #16\n pkhtb r6, r9, r4, asr #16\n" \
    "ssat16 r5, #" bits ", r5\n ssat16 r6, #" bits ", r6\n" \
    "and r5, %[mask], r5" lsr "\n and r6, %[mask], r6" lsr "\n orr " to ", r5, r6, lsl #8\n"
#define HDZ_PACK(bits, lsr) \
    __asm__ volatile("1: " HDZ_TWO("r10", bits, lsr) HDZ_TWO("r11", bits, lsr) \
        "stmia %[out]!, {r10, r11}\n subs %[n], %[n], #4\n bhi 1b\n" \
        : [out] "+r"(out), [src] "+r"(src), [n] "+r"(count) : [mask] "r"(0x00ff00ffu) \
        : "r4", "r5", "r6", "r8", "r9", "r10", "r11", "cc", "memory")
#else
static inline uint32_t hdz_radio_byte(uint32_t w, unsigned shift) {
    int v = (int16_t)w >> shift;
    return (uint32_t)(v < -128 ? -128 : v > 127 ? 127 : v) & 255u;
}
#endif

// The ring and the packet are word aligned and count is a multiple of four pairs.
static inline void hdz_radio_pack(uint32_t *out, const volatile uint32_t *src, uint32_t count, unsigned shift) {
    if (!count) return;
#if defined(__thumb2__) && defined(__GNUC__)
    switch (shift) {
        case 0: HDZ_PACK("8", ""); break;
        case 2: HDZ_PACK("10", ", lsr #2"); break;
        case 4: HDZ_PACK("12", ", lsr #4"); break;
        case 6: HDZ_PACK("14", ", lsr #6"); break;
        default: HDZ_PACK("16", ", lsr #8");
    }
#else
    for (uint32_t i = 0; i < count; i += 2) {
        const uint32_t a = src[4*i], b = src[4*i + 4];
        *out++ = hdz_radio_byte(a, shift) | hdz_radio_byte(a >> 16, shift) << 8 |
                 hdz_radio_byte(b, shift) << 16 | hdz_radio_byte(b >> 16, shift) << 24;
    }
#endif
}

// A packet's mean level in the radio's counts. 64 pairs tell it to about 1 dB.
static inline uint32_t hdz_radio_level(const uint8_t *packet) {
    uint32_t sum = 0;
    for (unsigned i = 0; i < 128u; ++i) {
        const int v = (int8_t)packet[HDZ_HEADER_BYTES + i];
        sum += (uint32_t)(v < 0 ? -v : v);
    }
    return (sum << (packet[7] & 15u)) >> 7;
}

// The producer waits for a full packet. Scan both parts before packing, as
// the first part can be just four pairs at the end of the DMA ring.
static inline void hdz_radio_packet(uint32_t *out, uint16_t seq, const volatile uint32_t *src,
                                    uint32_t first, const volatile uint32_t *wrap) {
    unsigned shift = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const unsigned s = pass ? hdz_radio_shift(wrap, HDZ_PAIRS - first) : hdz_radio_shift(src, first);
        if (s > shift) shift = s;
    }
    out[0] = 0x31505149u;  // IQP1
    out[1] = seq | (0x28u << 16) | (shift << 24);  // ANT2, IQ88
    out[2] = HDZ_PAIRS;
    out[3] = 0;
    out += HDZ_HEADER_BYTES / 4u;
    hdz_radio_pack(out, src, first, shift);
    hdz_radio_pack(out + first / 2u, wrap, HDZ_PAIRS - first, shift);
}
