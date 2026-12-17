// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>

// N3 bench stream. Each USB slot holds exactly one complete little-endian IQP1
// packet. Keeping the existing 8 KiB transfer size avoids a short USB packet.
#define CMD_HDZ_IQP       0x485au
#define HDZ_HEADER_BYTES  16u
#define HDZ_PACKET_BYTES  8192u
#define HDZ_PAIRS         (HDZ_PACKET_BYTES - HDZ_HEADER_BYTES)
#define HDZ_PACKETS       32u
#define HDZ_WIRE_TOTAL    (HDZ_PACKETS * HDZ_PACKET_BYTES)

// Extract the ANT2 pair at the start of each eight-byte RX sample. Pick the
// scale once per packet, even when it straddles the end of the receive ring.
static inline unsigned hdz_radio_shift(const volatile uint32_t *src, uint32_t count) {
    unsigned peak = 0;
    for (uint32_t i = 0; i < count; i += 16) {
        uint32_t w = src[2*i];
        int a = (int16_t)w, b = (int16_t)(w >> 16);
        unsigned x = a < 0 ? -a : a, y = b < 0 ? -b : b;
        if (x > peak) peak = x;
        if (y > peak) peak = y;
    }
    unsigned shift = 0;
    while ((peak >> shift) > 10u) ++shift;
    return shift;
}

static inline void hdz_radio_header(uint32_t *out, uint16_t seq, unsigned shift) {
    out[0] = 0x31505149u;  // IQP1
    out[1] = seq | (0x22u << 16) | (shift << 24);  // ANT2, IQ44
    out[2] = HDZ_PAIRS;
    out[3] = 0;
}

static inline unsigned hdz_radio_nibble(int16_t s, unsigned shift) {
    int v = s >> shift;
#if defined(__ARM_FEATURE_DSP) && defined(__GNUC__)
    v = __builtin_arm_ssat(v, 4);
#else
    v = v < -8 ? -8 : v > 7 ? 7 : v;
#endif
    return (unsigned)v & 15u;
}

// The ring and packet are word aligned. The caller supplies multiples of four
// pairs, with no FM filtering or decimation between the radio and resampler.
static inline void hdz_radio_pack(uint32_t *out, const volatile uint32_t *src,
                                  uint32_t count, unsigned shift) {
#if defined(__thumb2__) && defined(__GNUC__)
    // One load per sample ran the N3's M7 at half the sample clock on its
    // uncached receive ring. Load four samples in one burst, as the FM path does.
#define HDZ_NIB(w, bit) \
    "sxth r5, " w "\n asr r5, r5, %[s]\n asr " w ", " w ", r11\n" \
    "ssat r5, #4, r5\n ssat " w ", #4, " w "\n" \
    "bfi r8, " w ", #" bit ", #4\n bfi r8, r5, #" bit "+4, #4\n"
    if (!count) return;
    __asm__ volatile(
        "add r11, %[s], #16\n"
        "1: ldmia %[src]!, {r4, r5, r6, r8, r9, r10, r12, lr}\n"
        HDZ_NIB("r4", "0") HDZ_NIB("r6", "8") HDZ_NIB("r9", "16") HDZ_NIB("r12", "24")
        "str r8, [%[out]], #4\n subs %[n], %[n], #4\n bhi 1b\n"
        : [out] "+r"(out), [src] "+r"(src), [n] "+r"(count)
        : [s] "r"(shift)
        : "r4", "r5", "r6", "r8", "r9", "r10", "r11", "r12", "lr", "cc", "memory");
#undef HDZ_NIB
#else
    for (uint32_t i = 0; i < count; i += 4) {
        uint32_t word = 0;
        for (unsigned j = 0; j < 4; ++j) {
            uint32_t w = src[2*(i+j)];
            unsigned a = hdz_radio_nibble((int16_t)w, shift);
            unsigned b = hdz_radio_nibble((int16_t)(w >> 16), shift);
            word |= (a << 4 | b) << (8*j);
        }
        *out++ = word;
    }
#endif
}

// The producer waits for a full packet. Scan both parts before packing, as
// the first part can be just four pairs at the end of the DMA ring.
static inline void hdz_radio_packet(uint32_t *out, uint16_t seq,
                                    const volatile uint32_t *src, uint32_t first,
                                    const volatile uint32_t *wrap) {
    uint32_t rest = HDZ_PAIRS - first;
    unsigned shift = hdz_radio_shift(src, first);
    if (rest) {
        unsigned other = hdz_radio_shift(wrap, rest);
        if (other > shift) shift = other;
    }
    hdz_radio_header(out, seq, shift);
    out += HDZ_HEADER_BYTES / 4u;
    hdz_radio_pack(out, src, first, shift);
    if (rest) hdz_radio_pack(out + first / 4u, wrap, rest, shift);
}
