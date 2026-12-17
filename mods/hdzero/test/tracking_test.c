// SPDX-License-Identifier: AGPL-3.0-or-later
/* Exercise the AP timing loop after the DSP gathers the 24 continual pilots.
 * The second antenna sees the same ideal signal at half amplitude and +90°. */
#include <assert.h>
#include <math.h>
#include "s2_hdz_demod.h"
#include "s2_levels.h"

static int track(struct s2_hdz_demod *d, double offset) {
    int16_t a[2 * S2_HDZ_GATHER_PRE_FULL_N] = {0}, b[2 * S2_HDZ_GATHER_PRE_FULL_N] = {0};
    const double step = 2.0 * M_PI / S2_DEMOD_N;
    for (int i = 0; i < 24; i++) {
        int k = k_s2_hdz_pilots[i];
        double angle = step * (S2_DEMOD_BACK * (k + 1) + offset * k) + 0.037 * d->sym_in;
        double amp = 12000.0 * k_s2_hdz_pilot_signs[i];
        int re = (int)lround(amp * cos(angle)), im = (int)lround(amp * sin(angle));
        a[2*i] = 2 * re;
        a[2*i+1] = 2 * im;
        b[2*i] = -im;
        b[2*i+1] = re;
    }
    float c, g, power;
    uint32_t index;
    uint8_t phase;
    int good, update, slip;
    s2_hdz_demod_pre_mrc_gathered(d, a, b, 1, 0, &c, &g, &good, &phase, &power, &update, &slip, &index);
    assert(good);
    return slip;
}

int main(void) {
    struct s2_hdz_sym_pkt pkt[3] = {0};
    for (int i = 0; i < 3; i++) pkt[i].magic = S2_HDZ_SYM_PKT_MAGIC;
    hdz_levels levels = {0};
    hdz_write_levels(pkt, -6, 330, 720);
    hdz_read_levels(&levels, pkt, 2, 1);
    assert(!levels.peak);
    hdz_read_levels(&levels, pkt, 3, 1);
    assert(levels.gain == -6 && levels.a2 == 330 && levels.peak == 720);
    hdz_read_levels(&levels, pkt, 3, 0);
    assert(levels.peak == 330 && !levels.a3);
    pkt[1].magic = 0;
    hdz_read_levels(&levels, pkt, 3, 1);
    assert(levels.peak == 330);

    struct s2_hdz_demod d;
    for (int sign = -1; sign <= 1; sign += 2) {
        s2_hdz_demod_init(&d, 2);
        track(&d, 0);
        track(&d, sign);
        assert(fabs(d.timing_err_samps - sign) < 0.001);

        // About five seconds at 27 MS/s, 1056 samples/symbol and ±1 ppm clock error.
        // The AP processes the preceding four-symbol bank while the DSP works on the next.
        s2_hdz_demod_init(&d, 2);
        double offset = 0;
        int pending = 0, bank = 0;
        for (int n = 0; n < 131072; n++) {
            if (n % 4 == 0) {
                offset += pending;
                pending = bank;
                bank = 0;
            }
            bank += track(&d, offset);
            // A moving reference can hide drift even when the reported error stays small.
            assert(fabs(offset - d.timing_err_samps) < 0.05);
            offset += sign * 1056e-6;
        }
    }
    return 0;
}
