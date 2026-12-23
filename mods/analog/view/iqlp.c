// SPDX-License-Identifier: AGPL-3.0-or-later
#include "iqlp.h"
#include "iq_pack.h"
#include <string.h>

/* 7 taps, a Hamming-windowed sinc at 6 MHz: in the picture flat to 3.6 MHz and 0.82 at 4.2 MHz. Q15, the side taps
 * doubled because they take halving sums of a pair. On recordings of a weak link with four antennas: about 1 dB on top
 * of the click filter, ~0.3 dB of it what the plain loss above 4 MHz would give (FM-CLICKS.md). */
static const int16_t TAP[4] = { 25541, 2 * 5712, 2 * -2756, 2 * 657 };

void iqlp_reset(iqlp_t *s) { s->have = 0; }

static inline int32_t sat16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static inline int32_t rdmulh(int32_t a, int32_t b) { return sat16((2 * a * b + 0x8000) >> 16); }   /* SQRDMULH */

/* x[-3 .. 3] into one output, exactly as the vector code */
static inline int32_t fir(const int16_t *x)
{
    int32_t y = rdmulh(x[0], TAP[0]);
    for (int j = 1; j < 4; j++) y = sat16(y + rdmulh((x[-j] + x[j]) >> 1, TAP[j]));
    return y;
}

static inline uint8_t phase_of(int32_t yi, int32_t yq, const uint8_t *lut)
{
    const int32_t sg = yq < 0 ? -1 : 0;
    const int32_t fi = yi ^ sg, fq = yq ^ sg;
    const uint32_t big = (uint32_t)(fi < 0 ? -fi : fi) | (uint32_t)fq;
    uint32_t sh = 0;
    if (big > 63u) sh = 32u - (uint32_t)__builtin_clz(big) - 6u;
    /* not iqp_phase_byte: a component at the 16-bit limit needs a shift of 10, where Q's bits would reach I's index */
    return (uint8_t)(lut[((uint32_t)(fi >> sh) & 127u) << 6 | ((uint32_t)fq >> sh & 63u)] ^ (sg & 128));
}

#if defined(__aarch64__)
#include "neon.h"
static inline int16x8_t fir8(const int16_t *x)
{
    int16x8_t y = vqrdmulhq_n_s16(vld1q_s16(x), TAP[0]);
    for (int j = 1; j < 4; j++) y = mla15(y, vhaddq_s16(vld1q_s16(x - j), vld1q_s16(x + j)), vdupq_n_s16(TAP[j]));
    return y;
}
#endif

void iqlp_phase(iqlp_t *s, int n, const uint8_t *lut, uint8_t *ph)
{
    if (n <= 0) return;
    if (!s->have) {             /* the stream begins: as if its first sample had come before */
        for (int k = 0; k < 8; k++) { s->i[k] = s->i[8]; s->q[k] = s->q[8]; }
        s->have = 1;
    }
    /* output k: sample k - 3, which is at [k + 5], from [k + 2 .. k + 8] */
    const int16_t *xi = s->i + 5, *xq = s->q + 5;
    int k = 0;
#if defined(__aarch64__)
    for (; k + 16 <= n; k += 16) {
        const int16x8_t yi[2] = { fir8(xi + k), fir8(xi + k + 8) }, yq[2] = { fir8(xq + k), fir8(xq + k + 8) };
        phase16(yi, yq, lut, ph + k);
    }
#endif
    for (; k < n; k++) ph[k] = phase_of(fir(xi + k), fir(xq + k), lut);
    memmove(s->i, s->i + n, 8 * sizeof *s->i);
    memmove(s->q, s->q + n, 8 * sizeof *s->q);
}
