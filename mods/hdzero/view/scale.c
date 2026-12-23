// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scale.h"
#include "tg_contract.h"
#include <string.h>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define HDZ_NEON 1
#endif

void hdz_dimensions(int sw, int sh, int shape, int *dw, int *dh)
{
    /* 720 x 536 fits twice. Larger 4:3 frames reach the panel height first. */
    if (shape == HDZ_SHAPE_2X && sw <= TG_SCREEN_W / 2 && sh <= TG_SCREEN_H / 2) {
        *dw = 2 * sw;
        *dh = 2 * sh;
    } else {
        *dw = shape == HDZ_SHAPE_169 ? TG_SCREEN_W : TG_SCREEN_H * 4 / 3;
        *dh = TG_SCREEN_H;
    }
}

/* Nearest sample to the output pixel's centre. U and V travel as one sample. */
static inline int sample(int x, int in, int out)
{
    return ((2 * x + 1) * in) / (2 * out);
}

#ifdef HDZ_NEON
/* 540p on the 4:3 canvas. Write repeated lines together so we never read
 * back from display memory. All decoder widths are multiples of 16. */
static inline void twice(const uint8_t *src, uint8_t *dst, uint8_t *next, int sw, int uv)
{
    for (int x = 0; x < sw; x += 16) {
        uint8x16_t a = vld1q_u8(src + x);
        uint8x16_t lo, hi;
        if (uv) {
            uint16x8_t pair = vreinterpretq_u16_u8(a);
            lo = vreinterpretq_u8_u16(vzip1q_u16(pair, pair));
            hi = vreinterpretq_u8_u16(vzip2q_u16(pair, pair));
        } else {
            lo = vzip1q_u8(a, a);
            hi = vzip2q_u8(a, a);
        }
        vst1q_u8(dst + 2*x, lo);
        vst1q_u8(dst + 2*x + 16, hi);
        if (next) {
            vst1q_u8(next + 2*x, lo);
            vst1q_u8(next + 2*x + 16, hi);
        }
    }
}
#endif

static void plane(const uint8_t *src, int ss, int sw, int sh,
                  uint8_t *dst, int ds, int dw, int dh, int unit, int part, int parts)
{
    const int top = dh * part / parts, end = dh * (part + 1) / parts;
    if (sw == dw && sh == dh) {
        for (int y = top; y < end; y++) memcpy(dst + ds*y, src + ss*y, dw);
        return;
    }

#ifdef HDZ_NEON
    /* For every other ratio, a run of 16 output bytes fits in one source
     * vector. Anchor the last load inside the row even with no padding. */
    uint16_t base[TG_SCREEN_W / 16];
    uint8x16_t index[TG_SCREEN_W / 16];
    if (dw != 2*sw) {
        for (int x = 0; x < dw; x += 16) {
            int first = sample(x / unit, sw, dw) * unit;
            if (first > sw - 16) first = sw - 16;
            uint8_t lanes[16];
            for (int i = 0; i < 16; i++)
                lanes[i] = sample((x+i) / unit, sw, dw) * unit + i % unit - first;
            base[x/16] = first;
            index[x/16] = vld1q_u8(lanes);
        }
    }
#endif

    for (int y = top; y < end;) {
        const int row = sample(y, sh, dh);
        const uint8_t *s = src + ss*row;
        uint8_t *d = dst + ds*y;
        uint8_t *next = y + 1 < end && sample(y + 1, sh, dh) == row ? d + ds : NULL;
#ifdef HDZ_NEON
        if (dw == 2*sw) {
            twice(s, d, next, sw, unit == 2);
        } else {
            for (int i = 0; i < dw/16; i++) {
                uint8x16_t v = vqtbl1q_u8(vld1q_u8(s + base[i]), index[i]);
                vst1q_u8(d + i*16, v);
                if (next) vst1q_u8(next + i*16, v);
            }
        }
#else
        for (int x = 0; x < dw; x += unit) {
            int off = sample(x / unit, sw, dw) * unit;
            d[x] = s[off];
            if (unit == 2) d[x+1] = s[off+1];
        }
        if (next) memcpy(next, d, dw);
#endif
        y += next ? 2 : 1;
    }
}

void hdz_scale_nv12(const uint8_t *sy, const uint8_t *suv, int ss, int sw, int sh,
                    uint8_t *dy, uint8_t *duv, int ds, int dw, int dh, int part, int parts)
{
    plane(sy, ss, sw, sh, dy, ds, dw, dh, 1, part, parts);
    plane(suv, ss, sw, sh / 2, duv, ds, dw, dh / 2, 2, part, parts);
}
