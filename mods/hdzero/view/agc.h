// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <math.h>
#include <stdint.h>
#include "radio.h"

/* The gain that follows from the peaks of the radio's 12-bit samples. An aircraft that takes off loses 25 dB within
 * two seconds, and the picture gets speckles below a peak of about 250. One step straight to the middle keeps up with
 * that in few changes: each has a small chance of restarting the radio (radio.c). */
typedef struct {
    uint64_t at;        /* us: the level was last judged */
    uint32_t high;      /* the highest peak since the gain of then is in the samples */
} hdz_agc_t;

static inline int hdz_agc(hdz_agc_t *a, uint32_t peak, int gain, int locked, uint64_t now) {
    const uint64_t age = now - a->at;
    if (age < 100000u) return gain;
    if (peak > a->high) a->high = peak;
    int to = gain;
    if (peak >= 1850u) to -= 9;
    else if (age < (locked ? 200000u : 150000u)) return gain;
    else if (locked) to += a->high < 350u ? (int)lrint(20 * log10(900.0 / (a->high > 100u ? a->high : 100u))) : 0;
    else if (peak > 1200u) to -= 6;
    else if (peak < 200u) to += 6;
    a->at = now;
    a->high = 0;
    return to < RADIO_GAIN_MIN ? RADIO_GAIN_MIN : to > 35 ? 35 : to;
}
