// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "hdz_tables.h"

// Fold prefix correlations by OFDM symbol time. Fractional lags matter here:
// at 15.36 MS/s the Wide FFT spans 582.54 input samples. Even a partial band
// can preserve this repetition. It cannot recover the missing subcarriers.
static double prefix_score(FILE *in, size_t pairs, unsigned rate, unsigned native) {
    if (pairs > rate * 16u / 1000u) pairs = rate * 16u / 1000u;
    const unsigned fs = rate / 1000, nominal = native / 1000;
    const unsigned period = HDZ_T * fs, bins = (period + nominal - 1) / nominal;
    const unsigned lag = HDZ_N * fs / nominal;
    const double frac = (double)(HDZ_N * fs % nominal) / nominal;
    if (pairs < 8 * bins) return 0;
    typedef struct { double re, im, a, b; } bin_t;
    bin_t *v = calloc(bins, sizeof *v);
    int16_t (*iq)[2] = malloc(pairs * sizeof *iq);
    double score = -1;
    if (!v || !iq || fread(iq, sizeof *iq, pairs, in) != pairs || fseek(in, 0, SEEK_SET)) goto done;
    unsigned phase = 0;
    for (size_t i = 0; i + lag + 1 < pairs; ++i) {
        size_t j = i + lag;
        double x = iq[i][0], y = iq[i][1];
        double u = iq[j][0] + frac * (iq[j+1][0] - iq[j][0]);
        double w = iq[j][1] + frac * (iq[j+1][1] - iq[j][1]);
        bin_t *b = v + phase / nominal;
        b->re += x*u + y*w;
        b->im += y*u - x*w;
        b->a += x*x + y*y;
        b->b += u*u + w*w;
        phase += nominal;
        if (phase >= period) phase -= period;
    }
    // Leave a guard on either side for filtering at the prefix boundaries.
    const unsigned span = (HDZ_CP - 10) * fs / nominal;
    score = 0;
    for (unsigned k = 0; k < bins; ++k) {
        bin_t sum = {0};
        for (unsigned i = 0; i < span; ++i) {
            bin_t b = v[(k+i) % bins];
            sum.re += b.re;
            sum.im += b.im;
            sum.a += b.a;
            sum.b += b.b;
        }
        double power = sum.a * sum.b;
        if (power > 0) score = fmax(score, (sum.re*sum.re + sum.im*sum.im) / power);
    }
    score = sqrt(score);
done:
    free(v);
    free(iq);
    return score;
}
