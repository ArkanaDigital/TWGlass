// SPDX-License-Identifier: AGPL-3.0-or-later
/* agc.h with the radio's delay behind it: a hover near the pilot, a take-off that loses 24 dB in two seconds and 15
 * more in the next four, as on 2026-12-25, a hover far away and the way back. */
#include <assert.h>
#include <stdio.h>
#include "agc.h"

static double path_dbm(double s) {
    static const double at[][2] = { {0, -15}, {20, -15}, {22, -39}, {26, -54}, {46, -54}, {50, -15}, {60, -15} };
    int i = 1;
    while (s > at[i][0]) i++;
    return at[i-1][1] + (at[i][1] - at[i-1][1]) * (s - at[i-1][0]) / (at[i][0] - at[i-1][0]);
}

int main(void) {
    enum { PACKET_US = 782, LANDS_US = 80000 };
    hdz_agc_t agc = {0};
    int gain = -15, radio = gain, changes = 0;
    uint64_t lands = 0;
    uint32_t seed = 1;
    double small = 0, clipped = 0;
    for (uint64_t now = 1; now < 60000000u; now += PACKET_US) {
        if (lands && now >= lands) { radio = gain; lands = 0; }
        seed = seed * 1664525u + 1013904223u;
        const double fade = -3 + 6 * (seed >> 16) / 65536.0;
        const double peak = fmin(2047, pow(10, (path_dbm(now / 1e6) + 95 + radio + fade) / 20));
        small += peak < 120 ? PACKET_US / 1e3 : 0;
        clipped += peak >= 1850 ? PACKET_US / 1e3 : 0;
        const int to = hdz_agc(&agc, (uint32_t)peak, gain, 1, now);
        if (to != gain) { gain = to; changes++; lands = now + LANDS_US; }
    }
    printf("%d changes, %.0f ms too small, %.0f ms clipped, gain %d dB at the end\n", changes, small, clipped, gain);
    assert(small < 100 && clipped < 400 && changes <= 12);

    /* While it looks for a signal: 6 dB every 150 ms, 9 when the samples clip, inside the radio's range */
    agc = (hdz_agc_t){0};
    assert(hdz_agc(&agc, 100, 12, 0, 150000) == 18 && hdz_agc(&agc, 100, 18, 0, 299999) == 18);
    assert(hdz_agc(&agc, 1300, 18, 0, 300000) == 12 && hdz_agc(&agc, 2000, 12, 0, 400000) == 3);
    assert(hdz_agc(&agc, 100, 33, 0, 550000) == 35 && hdz_agc(&agc, 2000, -38, 1, 650000) == RADIO_GAIN_MIN);
    return 0;
}
