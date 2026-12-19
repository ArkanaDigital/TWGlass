// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "hdz_tables.h"

// Squaring a comb carrier loses its sign. Resolve the two possible roots
// together so a deep fade cannot flip every carrier beyond it. Each known
// pilot votes for its nearest comb carrier (both when exactly between them).
static void pilot_signs(const float *amp, float *ur, float *ui, turn_t t, const float pilots[][2]) {
    float score[112] = {0}, edge[112], strength = 0;
    for (int n = 0; n < 112; n++) strength += amp[n];
    for (int i = 0; i < 24; i++) {
        int at = HDZ_PILOTS[i] + 444;
        for (int n = at / 8; n <= (at + 7) / 8; n++)
            score[n] += amp[n] * (ur[n] * pilots[i][0] + ui[n] * pilots[i][1]);
    }
    // Half the score difference between paths ending in + and - suffices.
    // Neighbour agreement can carry at most the weaker carrier's evidence.
    strength *= 2.0f / 112;
    for (int n = 1; n < 112; n++) {
        float re = ur[n-1] * t.r - ui[n-1] * t.i;
        float im = ur[n-1] * t.i + ui[n-1] * t.r;
        float link = strength * fminf(amp[n-1], amp[n]) * (ur[n] * re + ui[n] * im);
        edge[n] = link;
        float limit = fabsf(link);
        float carry = fminf(limit, fmaxf(-limit, score[n-1]));
        score[n] += link < 0 ? -carry : carry;
    }
    float vote = score[111];
    for (int n = 111; n >= 0; n--) {
        float sign = vote < 0 ? -1.0f : 1.0f;
        ur[n] *= sign;
        ui[n] *= sign;
        if (n) vote = score[n-1] + edge[n] * sign;
    }
}
