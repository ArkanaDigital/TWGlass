// SPDX-License-Identifier: MIT
// Copyright (c) 2026 OpenN3Display Contributors
// Adapted from n3_analog_disp.c (matrix_row and expand_nv12), OpenN3Display
// 016d653b10208eb74a65771df4c1348b0698a79f. See host/web/static/OpenN3Display-MIT.txt.
// Keep the original field size over USB. Average chroma over each 2x2 block
// instead of scaling to the panel width.
#pragma once
#include <stdint.h>

#if defined(__aarch64__) && !defined(N3_SCALAR)
#include <arm_neon.h>
/* BT.601 studio range. Decoder ARGB words are B,G,R,A in memory.
 * Negative chroma wraps in unsigned lanes until the bias is added. */
static inline uint8x16_t matrix_row(uint8x16_t a, uint8x16_t b, uint8x16_t c,
                                    int ca, int cb, int cc, unsigned offset)
{
    uint8x16_t wa = vdupq_n_u8(ca), wb = vdupq_n_u8(__builtin_abs(cb)), wc = vdupq_n_u8(__builtin_abs(cc));
    uint16x8_t lo = vmull_u8(vget_low_u8(a), vget_low_u8(wa));
    uint16x8_t hi = vmull_high_u8(a, wa);
    if (cb < 0) {
        lo = vmlsl_u8(lo, vget_low_u8(b), vget_low_u8(wb));
        hi = vmlsl_high_u8(hi, b, wb);
        lo = vmlsl_u8(lo, vget_low_u8(c), vget_low_u8(wc));
        hi = vmlsl_high_u8(hi, c, wc);
    } else {
        lo = vmlal_u8(lo, vget_low_u8(b), vget_low_u8(wb));
        hi = vmlal_high_u8(hi, b, wb);
        lo = vmlal_u8(lo, vget_low_u8(c), vget_low_u8(wc));
        hi = vmlal_high_u8(hi, c, wc);
    }
    return vaddq_u8(vrshrn_high_n_u16(vrshrn_n_u16(lo, 8), hi, 8), vdupq_n_u8(offset));
}

static inline uint8x16_t nv12_row(const uint32_t *src, uint8_t *y) {
    uint8x16x4_t p = vld4q_u8((const uint8_t *)src);
    uint8x16_t b = p.val[0], g = p.val[1], r = p.val[2];
    vst1q_u8(y, matrix_row(r, g, b, 66, 129, 25, 16));
    uint8x16_t u = matrix_row(b, r, g, 112, -38, -74, 128);
    uint8x16_t v = matrix_row(r, g, b, 112, -94, -18, 128);
    uint8x16_t left = vzip1q_u8(vuzp1q_u8(u, u), vuzp1q_u8(v, v));
    uint8x16_t right = vzip1q_u8(vuzp2q_u8(u, u), vuzp2q_u8(v, v));
    return vrhaddq_u8(left, right);
}
#endif

/* Source width is a multiple of 16, height is even. The scalar reference
 * rounds in the same order as the NEON path. */
static void n3_nv12(const uint32_t *src, uint8_t *out, unsigned width, unsigned height) {
    uint8_t *uv = out + width * height;
    for (unsigned row = 0; row < height; row += 2) {
#if defined(__aarch64__) && !defined(N3_SCALAR)
        for (unsigned x = 0; x < width; x += 16) {
            uint8x16_t a = nv12_row(src + x, out + x);
            uint8x16_t b = nv12_row(src + width + x, out + width + x);
            vst1q_u8(uv + x, vrhaddq_u8(a, b));
        }
#else
        for (unsigned x = 0; x < width; x += 2) {
            unsigned u[2] = {0}, v[2] = {0};
            for (unsigned j = 0; j < 2; j++) {
                for (unsigned i = 0; i < 2; i++) {
                    unsigned at = j * width + x + i;
                    uint32_t p = src[at];
                    int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    out[at] = 16 + ((66*r + 129*g + 25*b + 128) >> 8);
                    u[j] += 128 + ((112*b - 38*r - 74*g + 128) >> 8);
                    v[j] += 128 + ((112*r - 94*g - 18*b + 128) >> 8);
                }
            }
            uv[x] = ((u[0]+1)/2 + (u[1]+1)/2 + 1)/2;
            uv[x+1] = ((v[0]+1)/2 + (v[1]+1)/2 + 1)/2;
        }
#endif
        src += 2 * width;
        out += 2 * width;
        uv += width;
    }
}
