// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "radio_iqp.h"

// Does this channel carry HDZero Narrow, and is it the camera's own channel?
// Every OFDM symbol begins with a copy of its end: samples 1024/17 us apart
// agree during 32 of 1056 samples, at the same place of every symbol. As on
// G3 the score is the best place's correlation above the median's, so a
// carrier or an analog picture, alike at every place, scores nothing.
// Channels lie as close as 6 MHz and a camera scores on its neighbours too.
// On its own channel it fills the band evenly, next to it one side only:
// `tilt` is the correlation from one sample to the next.
enum { HDZ_BINS = 64, HDZ_LAG = 925 };
#define HDZ_SYMBOL (1056 * 15.36f / 17)
#define HDZ_CAMERA 0.2f  // an epoch of noise scores below 0.1, a signal as strong as the noise 0.35
typedef struct {
    float re[HDZ_BINS], im[HDZ_BINS], power[HDZ_BINS];
    float next_re, next_im, all, place;
    uint32_t level, packets;
} hdz_probe_t;

// Packets must follow each other without a gap.
static inline void hdz_probe_packet(hdz_probe_t *p, const uint8_t *packet) {
    const int8_t *iq = (const int8_t *)packet + HDZ_HEADER_BYTES;
    int si = 0, sq = 0;
    for (unsigned i = 0; i < HDZ_PAIRS; ++i) si += iq[2*i], sq += iq[2*i + 1];
    const float mi = (float)si / HDZ_PAIRS, mq = (float)sq / HDZ_PAIRS;
    float place = p->place;
    for (unsigned i = 0; i + HDZ_LAG < HDZ_PAIRS; i += 3) {
        const int8_t *a = iq + 2*i, *c = a + 2 * HDZ_LAG;
        const float ai = a[0] - mi, aq = a[1] - mq, bi = a[2] - mi, bq = a[3] - mq, ci = c[0] - mi, cq = c[1] - mq;
        const unsigned b = (unsigned)(place * (HDZ_BINS / HDZ_SYMBOL)) & (HDZ_BINS - 1);
        const float own = ai*ai + aq*aq;
        p->re[b] += ai*ci + aq*cq;
        p->im[b] += ai*cq - aq*ci;
        p->power[b] += own + ci*ci + cq*cq;
        p->next_re += ai*bi + aq*bq;
        p->next_im += ai*bq - aq*bi;
        p->all += own;
        place += 3;
        if (place >= HDZ_SYMBOL) place -= HDZ_SYMBOL;
    }
    p->place += HDZ_PAIRS;
    while (p->place >= HDZ_SYMBOL) p->place -= HDZ_SYMBOL;
    p->level += hdz_radio_level(packet);
    ++p->packets;
}

static inline float hdz_probe_score(const hdz_probe_t *p) {
    float sorted[HDZ_BINS];
    for (int i = 0; i < HDZ_BINS; ++i) {
        const float r = __builtin_sqrtf(p->re[i]*p->re[i] + p->im[i]*p->im[i]);
        const float v = p->power[i] > 0 ? 2 * r / p->power[i] : 0;
        int j = i;
        for (; j && sorted[j - 1] > v; --j) sorted[j] = sorted[j - 1];
        sorted[j] = v;
    }
    return sorted[HDZ_BINS - 1] - sorted[HDZ_BINS / 2];
}

static inline float hdz_probe_tilt(const hdz_probe_t *p) {
    return p->all > 0 ? __builtin_sqrtf(p->next_re*p->next_re + p->next_im*p->next_im) / p->all : 1;
}
