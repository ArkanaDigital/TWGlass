// SPDX-License-Identifier: AGPL-3.0-or-later
/* NEON shared by the analog decoder's loops. Each gives the same bits as the plain C beside it. */
#ifndef ANALOG_NEON_H
#define ANALOG_NEON_H
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

/* SQADD(a, SQRDMULH(b, c)): one instruction from Armv8.1 on. The same bits as long as b and c are not both -32768;
 * the callers' c never is. */
static inline int16x8_t mla15(int16x8_t a, int16x8_t b, int16x8_t c)
{
#ifdef __ARM_FEATURE_QRDMX
    return vqrdmlahq_s16(a, b, c);
#else
    return vqaddq_s16(a, vqrdmulhq_s16(b, c));
#endif
}

#ifdef __aarch64__
static inline uint64_t phase_four(uint64_t w, const uint8_t *lut)
{
    return lut[w & 0xffffu] | (uint64_t)lut[w >> 16 & 0xffffu] << 8 | (uint64_t)lut[w >> 32 & 0xffffu] << 16 | (uint64_t)lut[w >> 48] << 24;
}

/* The phase bytes of 16 samples: the table's index as iqp_phase_byte (iq_pack.h) forms it, with the shift that brings
 * |I|, |Q| under 64. Four indices at a time go to a general register: lane by lane took a third longer on a Cortex-A55
 * (llvm-mca), and 16 samples let it look up one half beside the vectors of the other. */
static inline __attribute__((always_inline)) void phase16(const int16x8_t yi[2], const int16x8_t yq[2], const uint8_t *lut, uint8_t *ph)
{
    uint64_t lo[2], hi[2], neg[2];
    for (int j = 0; j < 2; j++) {
        const int16x8_t sg = vshrq_n_s16(yq[j], 15);
        const int16x8_t fi = veorq_s16(yi[j], sg), fq = veorq_s16(yq[j], sg);
        const uint16x8_t big = vorrq_u16(vreinterpretq_u16_s16(vabsq_s16(fi)), vreinterpretq_u16_s16(fq));
        const int16x8_t sh = vnegq_s16(vmaxq_s16(vsubq_s16(vdupq_n_s16(10), vreinterpretq_s16_u16(vclzq_u16(big))), vdupq_n_s16(0)));
        const uint16x8_t ri = vreinterpretq_u16_s16(vshlq_s16(fi, sh)), rq = vreinterpretq_u16_s16(vshlq_s16(fq, sh));
        const uint64x2_t idx = vreinterpretq_u64_u16(vorrq_u16(vshlq_n_u16(vandq_u16(ri, vdupq_n_u16(127)), 6), vandq_u16(rq, vdupq_n_u16(63))));
        lo[j] = vgetq_lane_u64(idx, 0);
        hi[j] = vgetq_lane_u64(idx, 1);
        neg[j] = vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vandq_u16(vreinterpretq_u16_s16(sg), vdupq_n_u16(128)))), 0);
    }
    for (int j = 0; j < 2; j++) {
        const uint64_t out = (phase_four(lo[j], lut) | phase_four(hi[j], lut) << 32) ^ neg[j];
        memcpy(ph + 8 * j, &out, sizeof out);
    }
}
#endif
#endif
