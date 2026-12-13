// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef TG_ANALOG_NOISE_H
#define TG_ANALOG_NOISE_H
#include <stdint.h>

#if defined(__aarch64__) && !defined(NOISE_NO_NEON)
#include <arm_neon.h>
#endif

/* Keep the original modulo-256 phase difference and strict threshold.
 * Do not count a step across radio blocks; the decoder's noise thresholds rely on this. */
static inline unsigned noise_jumps(const uint8_t *ph, int n) {
    if (n <= 1) return 0;
    unsigned k = 0;
    int i = 1;
#if defined(__aarch64__) && !defined(NOISE_NO_NEON)
    const uint8x16_t bias = vdupq_n_u8(64), threshold = vdupq_n_u8(128);
    while (n - i >= 16) {
        /* Accumulate at most 128 groups before reducing, so byte lanes cannot wrap. */
        const int groups = (n - i) / 16;
        const int end = i + 16 * (groups > 128 ? 128 : groups);
        uint8x16_t count = vdupq_n_u8(0);
        for (; i < end; i += 16) {
            const uint8x16_t delta = vsubq_u8(vld1q_u8(ph + i), vld1q_u8(ph + i - 1));
            const uint8x16_t jump = vcgtq_u8(vaddq_u8(delta, bias), threshold);
            count = vsubq_u8(count, jump); /* true is 0xff, hence +1 modulo 256 */
        }
        k += vaddlvq_u8(count);
    }
#endif
    for (; i < n; i++) k += (uint8_t)(ph[i] - ph[i - 1] + 64) > 128;
    return k;
}
#endif
