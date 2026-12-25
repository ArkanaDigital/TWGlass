// SPDX-License-Identifier: AGPL-3.0-or-later
/* The picture's 16QAM symbols while their strength changes within milliseconds, as reflections make it for an aircraft
 * in flight. Decisions go wrong from an EVM of about -17 dB on. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "cpu_radio.h"
#include "hdz_fft.h"
#include "hdz_frontend.h"
#include "hdz_tables.h"

enum { SYMBOLS = 1200 };
static hdz_cf_t sent[SYMBOLS * HDZ_T], got[SYMBOLS * HDZ_T];

static unsigned dice(void) {
    static uint32_t seed = 1;
    seed = seed * 1664525u + 1013904223u;
    return seed >> 28;
}

/* Every eighth carrier belongs to the comb, a quarter of them in each symbol, one place lower in the next */
static void transmit(void) {
    static const float level[4] = { -0.894f, -0.447f, 0.447f, 0.894f };
    for (int s = 0; s < SYMBOLS; s++) {
        float re[HDZ_N] = {0}, im[HDZ_N] = {0}, tr[HDZ_N], ti[HDZ_N];
        for (int k = -444, comb = 0; k <= 444; k++) {
            const int on_comb = (k & 7) == 4 && comb++ % 4 == (-s & 3), at = k & (HDZ_N - 1);
            if (k >= -8 && k <= 3) continue;
            re[at] = level[dice() & 3];
            im[at] = level[dice() & 3];
            if (on_comb) { re[at] = dice() & 1 ? 4/3.f : -4/3.f; im[at] = 0; }
            for (int p = 0; p < 24; p++) if (HDZ_PILOTS[p] == k) { re[at] = HDZ_PILOT_SIGNS[p] * 4/3.f; im[at] = 0; }
            im[at] = -im[at];           /* the inverse transform is the conjugate of the conjugate's */
        }
        hdz_fft1024(re, im, tr, ti);
        for (int i = 0; i < HDZ_T; i++) {
            const int from = (i - HDZ_CP) & (HDZ_N - 1);
            sent[s * HDZ_T + i] = (hdz_cf_t){ tr[from] / 32, -ti[from] / 32 };
        }
    }
}

static void no_frame(void *ctx, const uint8_t *cells, size_t n, const hdz_mode_t *mode) {
    (void)ctx; (void)cells; (void)n; (void)mode;
}

static double steady(double ms) { (void)ms; return 0; }
static double waves(double ms) { return 3 * sin(2 * M_PI * ms / 3); }
static double steps(double ms) { return -6 * ((int)(ms / 9) % 3); }

/* echo: the same signal by a way 11 to 18 m longer, which changes by 10 m/s */
static double evm(hdz_band_t band, const char *name, double (*db)(double ms), float echo) {
    for (size_t i = 1; i < sizeof sent / sizeof *sent; i++) {
        const double ms = i / (hdz_band_msps(band) * 1e3), turn = 2 * M_PI * 0.19 * ms;
        const float a = (float)pow(10, db(ms) / 20), c = echo * (float)cos(turn), d = echo * (float)sin(turn);
        const hdz_cf_t x = sent[i], y = sent[i - 1];
        got[i] = (hdz_cf_t){ a * (x.re + c * y.re - d * y.im), a * (x.im + c * y.im + d * y.re) };
    }
    hdz_frontend_t *fe = hdz_frontend_create(RADIO_RATE_HDZ27, 0, HDZ_AVERAGE, band);
    assert(fe);
    hdz_frontend_push_resampled(fe, got, sizeof got / sizeof *got, no_frame, NULL);
    hdz_status_t st;
    hdz_frontend_status(fe, &st);
    printf("%s, %s: locked %d, EVM %.1f dB\n", hdz_band_name(band), name, st.locked, st.evm_db);
    assert(st.locked);
    hdz_frontend_destroy(fe);
    return st.evm_db;
}

int main(void) {
    hdz_fft_init();
    transmit();
    for (hdz_band_t band = HDZ_BAND_WIDE; band <= HDZ_BAND_NARROW; band++) {
        assert(evm(band, "steady", steady, 0) < -45);
        assert(evm(band, "3 dB up and down every 3 ms", waves, 0) < -30);
        assert(evm(band, "steps of 6 dB", steps, 0) < -30);
        assert(evm(band, "an echo of half the strength", steady, 0.5f) < -21);
    }
    return 0;
}
