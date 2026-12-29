// SPDX-License-Identifier: AGPL-3.0-or-later
/* TinkerGlass IQ8_MRC4 payload -> analog-n3 FM-S8, both at 15.36 MS/s.
 * FIR and phase lookup adapted from tinkerglass-mod-analog/view/{iqlp.c,phase16.h}
 * (61d6bfc). Keep six samples of overlap in registers on ARM, with no scratch
 * frame, allocation or extra pass over the incoming radio block. */
#ifndef N3_IQ_FM_H
#define N3_IQ_FM_H
#include <stdint.h>
#include "../../../view/iq_pack.h"

typedef struct {
    int16_t i[8], q[8];
    uint8_t prev, have, ready;
    uint8_t lut[IQP_LUT_SIZE];
} n3_iq_fm_t;

/* Initialize once before streaming, or start from zeroed storage. A gap breaks
 * phase and filter continuity but does not require rebuilding the angle table. */
static inline void n3_iq_fm_reset(n3_iq_fm_t *s)
{
    s->prev = s->have = 0;
}

static inline void n3_iq_fm_init(n3_iq_fm_t *s)
{
    iqp_build_phase_lut(s->lut);
    s->ready = 1;
    n3_iq_fm_reset(s);
}

/* Symmetric 6 MHz low-pass, delay three samples. With |x| <= 16384 even the
 * absolute sum of the taps stays inside int16. Round each product as SQRDMULH. */
static inline int n3_iq_fm_tap(int x, int c)
{
    return (x * c + 16384) >> 15;
}

static inline int n3_iq_fm_push(int16_t *h, int16_t x)
{
    for (unsigned j = 0; j < 7; j++) h[j] = h[j+1];
    h[7] = x;
    return n3_iq_fm_tap(h[4], 25541)
         + n3_iq_fm_tap((h[3] + h[5]) >> 1, 11424)
         + n3_iq_fm_tap((h[2] + h[6]) >> 1, -5512)
         + n3_iq_fm_tap((h[1] + h[7]) >> 1, 1314);
}

#if defined(__aarch64__) && !defined(CVBS_NO_NEON)
#include "../../../view/neon.h"

static inline int16x8_t n3_iq_fm_fir8(int16x8_t a, int16x8_t b)
{
    int16x8_t y = vqrdmulhq_n_s16(vextq_s16(a, b, 5), 25541);
    y = mla15(y, vhaddq_s16(vextq_s16(a, b, 4), vextq_s16(a, b, 6)), vdupq_n_s16(11424));
    y = mla15(y, vhaddq_s16(vextq_s16(a, b, 3), vextq_s16(a, b, 7)), vdupq_n_s16(-5512));
    return mla15(y, vhaddq_s16(vextq_s16(a, b, 2), b), vdupq_n_s16(1314));
}

static inline uint8x8_t n3_iq_fm_phase8(int16x8_t i, int16x8_t q, const uint8_t *lut)
{
    const int16x8_t sign = vshrq_n_s16(q, 15);
    i = veorq_s16(i, sign);
    q = veorq_s16(q, sign);
    const uint16x8_t big = vreinterpretq_u16_s16(vorrq_s16(vabsq_s16(i), q));
    const int16x8_t shift = vminq_s16(vsubq_s16(vreinterpretq_s16_u16(vclzq_u16(big)), vdupq_n_s16(10)),
                                        vdupq_n_s16(0));
    const uint16x8_t cells = vsliq_n_u16(vreinterpretq_u16_s16(vshlq_s16(q, shift)),
                                          vreinterpretq_u16_s16(vshlq_s16(i, shift)), 6);
    const uint64x2_t idx = vreinterpretq_u64_u16(vandq_u16(cells, vdupq_n_u16(8191)));
    uint64_t packed = phase_four(vgetq_lane_u64(idx, 0), lut) |
                      phase_four(vgetq_lane_u64(idx, 1), lut) << 32;
    __asm__("" : "+r"(packed)); /* Keep clang from serializing the eight LUT lookups as lane loads. */
    return veor_u8(vcreate_u8(packed), vand_u8(vreinterpret_u8_s8(vmovn_s16(sign)), vdup_n_u8(128)));
}
#endif

/* n signed I/Q pairs after the power prelude, up = its 2-bit precision shift.
 * Scale each sample before storing history because up may change every packet.
 * A single-byte output per pair permits the caller to reuse iq in place. */
static inline int n3_iq_fm_process(n3_iq_fm_t *s, const int8_t *iq, unsigned n, unsigned up, int8_t *fm)
{
    if (!s || up > 3 || n > UINT32_MAX / 2u || (n && (!iq || !fm))) return -1;
    if (!n) return 0;
    if (!s->ready) n3_iq_fm_init(s);
    const int scale = 128 >> up;
    const int first = !s->have;
    if (first) {
        for (unsigned j = 0; j < 8; j++) {
            s->i[j] = (int16_t)(iq[0] * scale);
            s->q[j] = (int16_t)(iq[1] * scale);
        }
        s->have = 1;
    }
    unsigned k = 0;
#if defined(__aarch64__) && !defined(CVBS_NO_NEON)
    int16x8_t ip = vld1q_s16(s->i), qp = vld1q_s16(s->q);
    uint8x8_t prev = vdup_n_u8(s->prev);
    for (; k + 8 <= n; k += 8) {
        const int8x8x2_t pair = vld2_s8(iq + 2*k);
        const int16x8_t i = vmulq_n_s16(vmovl_s8(pair.val[0]), scale);
        const int16x8_t q = vmulq_n_s16(vmovl_s8(pair.val[1]), scale);
        const uint8x8_t ph = n3_iq_fm_phase8(n3_iq_fm_fir8(ip, i), n3_iq_fm_fir8(qp, q), s->lut);
        const int8x8_t d = vreinterpret_s8_u8(vsub_u8(ph, vext_u8(prev, ph, 7)));
        /* Round signed differences from 128 to 127 codes/pi, ties toward +infinity. */
        const int8x8_t pos = vreinterpret_s8_u8(vcgt_s8(d, vdup_n_s8(64)));
        const int8x8_t neg = vreinterpret_s8_u8(vcle_s8(d, vdup_n_s8(-64)));
        vst1_s8(fm + k, vadd_s8(vsub_s8(d, neg), pos));
        ip = i; qp = q; prev = ph;
    }
    vst1q_s16(s->i, ip);
    vst1q_s16(s->q, qp);
    s->prev = vget_lane_u8(prev, 7);
#endif
    for (; k < n; k++) {
        int i = n3_iq_fm_push(s->i, (int16_t)(iq[2*k] * scale));
        int q = n3_iq_fm_push(s->q, (int16_t)(iq[2*k+1] * scale));
        const int sign = q < 0 ? -1 : 0;
        i ^= sign; q ^= sign;
        const unsigned big = (unsigned)((i < 0 ? -i : i) | q);
        const unsigned shift = big > 63 ? 26u - (unsigned)__builtin_clz(big) : 0;
        const unsigned idx = (((unsigned)(i >> shift) & 127u) << 6) | ((unsigned)q >> shift);
        const uint8_t ph = (uint8_t)(s->lut[idx] ^ (sign & 128));
        const int d = (int8_t)(uint8_t)(ph - s->prev);
        fm[k] = (int8_t)(d - (d > 64) + (d <= -64));
        s->prev = ph;
    }
    if (first) fm[0] = 0;
    return 0;
}
#endif
