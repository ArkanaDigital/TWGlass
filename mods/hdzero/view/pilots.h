// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Follow a changing channel over roughly 16 symbols instead of 64.
#define HDZ_PILOT_ALPHA (1.0f / 16.0f)

// Included by the CPU frontend after its phase and FFT helpers. Weight each
// pilot by |received| * |reference|. A null in either must lose influence.
static int hdz_pilot_fit(const float *k, float *phase, const float *weight, double *c, double *g) {
    *c = *g = 0;
    // Estimate the slope from neighbours on the same side of DC. The gap
    // across DC is wide enough to wrap even for a plausible timing change.
    float turn = 0, span = 0;
    for (int i = 1; i < 24; i++) {
        if (k[i-1] < 0 && k[i] > 0) continue;
        float pair = fminf(weight[i-1], weight[i]);
        turn += pair * wrap_fast(phase[i] - phase[i-1]);
        span += pair * (k[i] - k[i-1]);
    }
    if (!(span > 0)) return 0;
    float slope = turn / span;
    float re = 0, im = 0, sum = 0, sk = 0, skk = 0;
    for (int i = 0; i < 24; i++) {
        float sn, cs;
        phase[i] = wrap_fast(phase[i] - slope * k[i]);
        sincos_fast(phase[i], &sn, &cs);
        re += weight[i] * cs;
        im += weight[i] * sn;
        sum += weight[i];
        sk += weight[i] * k[i];
        skk += weight[i] * k[i] * k[i];
    }
    float det = sum * skk - sk * sk;
    if (!(det > 0)) return 0;
    float offset = atan2_fast(im, re);
    float error = 0, moment = 0;
    for (int i = 0; i < 24; i++) {
        float e = weight[i] * wrap_fast(phase[i] - offset);
        error += e;
        moment += e * k[i];
    }
    *g = slope + (sum * moment - sk * error) / det;
    *c = offset + (skk * error - sk * moment) / det;
    // A coherent but distant window after a gap must go through prefix
    // recovery instead of dragging the clock and pilot reference with it.
    return re * re + im * im >= 0.25f * sum * sum && fabs(*g) * HDZ_N < 6.0 * (2.0 * M_PI);
}
