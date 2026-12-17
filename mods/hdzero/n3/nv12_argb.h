// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "sdr_shm3.h"

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
static inline int16x8_t hdz_chroma(uint8x16x2_t uv, uint8x8_t ix) {
    return vreinterpretq_s16_u16(vsubl_u8(vqtbl2_u8(uv, ix), vdup_n_u8(128)));
}
#else
static unsigned hdz_byte(int n) { return n < 0 ? 0 : n > 255 ? 255 : (unsigned)n; }
#endif

// Scale full-range NV12 directly into the presenter's progressive ARGB slot.
// Pixel centres select the Y sample. Its UV pair always comes from the same block.
static void hdz_argb(unsigned *dst, const uint8_t *src, unsigned w, unsigned h, unsigned rows) {
    const uint8_t *uv = src + w * h;
#if defined(__aarch64__) && defined(__ARM_NEON)
    // Eight destination pixels span at most 18 source bytes. Anchor both
    // vector loads inside the row, including the very last chroma row.
    struct { unsigned base; uint8x8_t y, u; } map[SHM3_MAX_W / 8];
    for (unsigned i = 0; i < SHM3_MAX_W / 8; ++i) {
        unsigned base = (8*i*w / SHM3_MAX_W) & ~1u;
        if (base > w - 32) base = w - 32;
        uint8_t ix[8];
        for (unsigned k = 0; k < 8; ++k)
            ix[k] = ((2*(8*i + k) + 1)*w) / (2*SHM3_MAX_W) - base;
        map[i].base = base;
        map[i].y = vld1_u8(ix);
        map[i].u = vand_u8(map[i].y, vdup_n_u8(0xfe));
    }
#endif
    for (unsigned y = 0; y < rows; ++y) {
        unsigned sy = (2*y + 1) * h / (2*rows);
        const uint8_t *luma = src + sy*w, *chroma = uv + sy/2*w;
#if defined(__aarch64__) && defined(__ARM_NEON)
        for (unsigned i = 0; i < SHM3_MAX_W / 8; ++i) {
            uint8x16x2_t yy = vld1q_u8_x2(luma + map[i].base);
            uint8x16x2_t cc = vld1q_u8_x2(chroma + map[i].base);
            int16x8_t l = vreinterpretq_s16_u16(vmovl_u8(vqtbl2_u8(yy, map[i].y)));
            int16x8_t u = hdz_chroma(cc, map[i].u);
            int16x8_t v = hdz_chroma(cc, vadd_u8(map[i].u, vdup_n_u8(1)));
            // Split off whole multiples of 256 to keep all products in 16 bits.
            int16x8_t r = vrsraq_n_s16(vaddq_s16(l, v), vmulq_n_s16(v, 103), 8);
            int16x8_t g = vrsraq_n_s16(vsubq_s16(l, v), vmlsq_n_s16(vmulq_n_s16(v, 73), u, 88), 8);
            int16x8_t b = vrsraq_n_s16(vaddq_s16(l, vaddq_s16(u, u)), vmulq_n_s16(u, -58), 8);
            uint8x8x4_t out = {{vqmovun_s16(b), vqmovun_s16(g), vqmovun_s16(r), vdup_n_u8(255)}};
            vst4_u8((uint8_t *)(dst + 8*i), out);
        }
#else
        for (unsigned x = 0; x < SHM3_MAX_W; ++x) {
            unsigned sx = (2*x + 1) * w / (2*SHM3_MAX_W);
            const uint8_t *pair = chroma + (sx & ~1u);
            int l = luma[sx] * 256 + 128, u = pair[0] - 128, v = pair[1] - 128;
            unsigned r = hdz_byte((l + 359*v) >> 8);
            unsigned g = hdz_byte((l - 88*u - 183*v) >> 8);
            unsigned b = hdz_byte((l + 454*u) >> 8);
            dst[x] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
#endif
        dst += SHM3_MAX_W;
    }
}
