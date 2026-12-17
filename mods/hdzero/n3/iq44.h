// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

static inline unsigned hdz_n3_iq4(const uint8_t *p, unsigned shift) {
    unsigned bits = p[0] | ((unsigned)p[1] << 8);
    // Shift in offset binary for floor division even on C targets with logical signed shifts.
    int32_t code = (int32_t)((bits ^ 0x8000u) >> shift) - (int32_t)(0x8000u >> shift);
    // A fixed shift can overload on peaks. Saturate before masking to avoid sign reversals.
    code = code < -8 ? -8 : code > 7 ? 7 : code;
    return (unsigned)code & 15u;
}

// src points to the selected antenna's first little-endian s16 I,Q pair, unaligned OK.
// Stride is 8 bytes for two interleaved antennas or 4 for contiguous CS16.
// hdz_resampler_process_iq44 takes one byte per pair (I high, Q low) and the same shift.
static inline void hdz_n3_pack_iq44(uint8_t *dst, const void *src, size_t pairs,
                                    size_t stride_bytes, unsigned shift) {
    if (shift > 12u) shift = 12u;
    for (size_t i = 0; i < pairs; ++i) {
        const uint8_t *p = (const uint8_t *)src + i * stride_bytes;
        dst[i] = (uint8_t)((hdz_n3_iq4(p, shift) << 4) | hdz_n3_iq4(p + 2, shift));
    }
}
