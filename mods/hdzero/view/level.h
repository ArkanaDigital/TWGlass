// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The factor that brings a symbol to unit strength, from its 24 pilots.
// Averaging the channel cannot follow a hand waved before the aircraft or a
// step of the radio's gain: symbols 2 dB off the average carried most of the
// wrong 16QAM decisions (docs/safety.md, "2026-12-25"). weight[i] is
// |received| * |reference| of pilot i, as hdz_pilot_fit takes it.
static float hdz_level(const hdz_frontend_t *fe, const float *weight) {
    float along = 0, ref = 0;
    for (int i = 0; i < 24; i++) {
        along += weight[i];
#if defined(__aarch64__)
        ref += fe->pref_r[i] * fe->pref_r[i] + fe->pref_i[i] * fe->pref_i[i];
#else
        ref += fe->pref[i].re * fe->pref[i].re + fe->pref[i].im * fe->pref[i].im;
#endif
    }
    return along > 0 ? sqrtf(ref) / along : fe->level;
}
