// SPDX-License-Identifier: AGPL-3.0-or-later
// 15.36 to 17 MS/s for the radio's 8+8-bit pairs. The Narrow signal takes
// 14.76 of the 15.36 MHz, and there the shared resampler's four taps cost
// 3 dB of EVM (docs/safety.md). Eight taps of 8 bits: N3's CPU multiplies and
// adds the 16 values of an output in one instruction.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "hdz_resample.h"
#if defined(__ARM_FEATURE_DOTPROD)
#include <arm_neon.h>
#endif

enum { RS8_UP = 425, RS8_DOWN = 384, RS8_TAPS = 8, RS8_PAIRS = 4088, RS8_OUT = RS8_PAIRS * RS8_UP / RS8_DOWN + 2,
       RS8_OFFSETS = (RS8_OUT + 3) / 4 };

typedef struct {
    int8_t h[RS8_UP][RS8_TAPS];         // for each of 425 outputs; a row adds up to about 128
    uint16_t at[RS8_UP];                // its oldest sample among 384, in bytes
    int8_t last[2 * (RS8_TAPS - 1)];    // the last packet's end and its shift
    unsigned shift;
    int next, from;                     // the next output, and where its 384 samples begin
} rs8_t;

static void rs8_init(rs8_t *rs) {
    // A Kaiser window (beta 2.5) on a sinc that ends at 0.48 of the input rate.
    const double mid = (RS8_UP * RS8_TAPS - 1) / 2.0;
    memset(rs, 0, sizeof *rs);
    for (int n = 0; n < RS8_UP; ++n) {
        const int ph = n * RS8_DOWN % RS8_UP;
        double p[RS8_TAPS], sum = 0;
        for (int k = 0; k < RS8_TAPS; ++k) {
            const double t = ph + RS8_UP * (RS8_TAPS - 1 - k) - mid;  // never 0: mid ends in .5
            const double r = t / mid, a = 2.5 * 2.5 * (1 - r * r) / 4;
            double i0 = 1, term = 1;
            for (int j = 1; j < 20; ++j) i0 += term *= a / (j * j);
            sum += p[k] = i0 * sin(2 * M_PI * 0.48 / RS8_UP * t) / t;
        }
        for (int k = 0; k < RS8_TAPS; ++k) rs->h[n][k] = (int8_t)lrint(p[k] / sum * 128);
        rs->at[n] = (uint16_t)(n * RS8_DOWN / RS8_UP * 2);
    }
}

// iq: RS8_PAIRS pairs, I before Q. shift is the packet's. off: what to take away, one
// value for every four outputs. Returns the count written to out.
static size_t rs8_process(rs8_t *rs, const int8_t *iq, unsigned shift, const hdz_cf_t *off, hdz_cf_t *out) {
    enum { OLD = RS8_TAPS - 1 };
    const float half = (float)(1 << shift >> 1) / 32768.0f, k = (float)(1 << shift) / (128 * 32768.0f);  // the radio rounds down
    int n = rs->next, from = rs->from;       // samples count from the last packet's end
    hdz_cf_t *o = out;
    // The outputs that still use the last packet. Its scale may differ.
    int8_t edge[4 * OLD];
    memcpy(edge, rs->last, 2 * OLD);
    memcpy(edge + 2 * OLD, iq, 2 * OLD);
    for (; from + rs->at[n] / 2 < OLD; from += ++n == RS8_UP ? RS8_DOWN : 0, n %= RS8_UP) {
        float y[2] = { 0, 0 };
        for (int j = 0; j < 2 * RS8_TAPS; ++j) {
            const int i = 2 * from + rs->at[n] + j, s = 1 << (i < 2 * OLD ? rs->shift : shift);
            y[j & 1] += (float)((edge[i] * s + (s >> 1)) * rs->h[n][j / 2]);
        }
        const hdz_cf_t away = off[(o - out) / 4];
        *o++ = (hdz_cf_t){ y[0] / (128 * 32768.0f) - away.re, y[1] / (128 * 32768.0f) - away.im };
    }
    while (from + rs->at[n] / 2 < RS8_PAIRS) {
        const int8_t *v = iq + 2 * (from - OLD);
        const int fit = ((RS8_PAIRS - from) * RS8_UP + RS8_DOWN - 1) / RS8_DOWN, end = fit < RS8_UP ? fit : RS8_UP;
        const hdz_cf_t *away = off + (o - out) / 4;
#if defined(__ARM_FEATURE_DOTPROD)
        static const uint8_t split[16] = { 0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15 };
        const uint8x16_t order = vld1q_u8(split);
#define RS8_DOT(i) vdotq_s32(vdupq_n_s32(0), vqtbl1q_s8(vld1q_s8(v + rs->at[n + (i)]), order), \
                             vreinterpretq_s8_s64(vld1q_dup_s64((const int64_t *)(const void *)rs->h[n + (i)])))
        for (; n + 4 <= end; n += 4, o += 4, ++away) {
            const float32x2_t one = vld1_f32(&away->re);
            const float32x4_t zero = vsubq_f32(vdupq_n_f32(half), vcombine_f32(one, one));
            const int32x4_t a = RS8_DOT(0), b = RS8_DOT(1), c = RS8_DOT(2), d = RS8_DOT(3);
            vst1q_f32(&o[0].re, vfmaq_n_f32(zero, vcvtq_f32_s32(vpaddq_s32(a, b)), k));
            vst1q_f32(&o[2].re, vfmaq_n_f32(zero, vcvtq_f32_s32(vpaddq_s32(c, d)), k));
        }
#undef RS8_DOT
#endif
        for (; n < end; ++n) {
            int re = 0, im = 0;
            for (int j = 0; j < RS8_TAPS; ++j) {
                re += v[rs->at[n] + 2*j] * rs->h[n][j];
                im += v[rs->at[n] + 2*j + 1] * rs->h[n][j];
            }
            away = off + (o - out) / 4;
            *o++ = (hdz_cf_t){ (float)re * k + half - away->re, (float)im * k + half - away->im };
        }
        if (n == RS8_UP) { n = 0; from += RS8_DOWN; }
    }
    rs->next = n;
    rs->from = from - RS8_PAIRS;
    memcpy(rs->last, iq + 2 * (RS8_PAIRS - OLD), sizeof rs->last);
    rs->shift = shift;
    return (size_t)(o - out);
}
