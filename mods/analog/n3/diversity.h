// SPDX-License-Identifier: AGPL-3.0-or-later
/* Signed, simultaneous I0 Q0 ... I3 Q3 at the decoder sample rate. Keep the
 * combined I/Q intact through the channel filter before taking phase. */
#pragma once
#include "../view/iq_pack.h"
#include "../view/mrc4.h"
#include "../view/iqlp.h"
#include <string.h>

typedef struct {
    mrc4_t combiner;
    iqlp_t filter;
    unsigned active;
    uint8_t lut[IQP_LUT_SIZE];
} n3_diversity_t;

static inline void n3_diversity_init(n3_diversity_t *s)
{
    s->active = 0;
    mrc4_reset(&s->combiner);
    iqlp_reset(&s->filter);
    iqp_build_phase_lut(s->lut);
}

/* A disconnected lane can stick at a nonzero value and win the power
 * comparison. Remove stuck lanes before estimating weights. A feed with
 * only ANT2/3 left then reduces to the same weighted sum as a dual feed. */
static inline unsigned n3_diversity_phase(n3_diversity_t *s, int8_t *iq, unsigned n, uint8_t *phase)
{
    if (!n || n > IQLP_MAX) return 0;
    unsigned mask = 0;
    for (unsigned i = 1; i < n && mask != 15; i++) {
        for (unsigned a = 0; a < 4; a++) {
            const int8_t *p = iq + 2 * a;
            if (p[8*i] != p[0] || p[8*i+1] != p[1]) mask |= 1u << a;
        }
    }
    if (mask != s->active) {
        mrc4_reset(&s->combiner);
        iqlp_reset(&s->filter);
        s->active = mask;
    }
    if (!mask) { memset(phase, 0, n); return 0; }
    if (mask != 15) {
        for (unsigned a = 0; a < 4; a++) if (!(mask & (1u << a)))
            for (unsigned i = 0; i < n; i++) iq[8*i+2*a] = iq[8*i+2*a+1] = 0;
    }
    mrc4_iq(&s->combiner, iq, (int)n, iqlp_i(&s->filter), iqlp_q(&s->filter));
    iqlp_phase(&s->filter, (int)n, s->lut, phase);
    return mask;
}
