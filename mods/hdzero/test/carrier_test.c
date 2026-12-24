// SPDX-License-Identifier: AGPL-3.0-or-later
/* A virtual Goggles 3 radio in front of the pinned CPU receiver. Its LO sits 500 kHz above the channel and
 * leaks into the samples. The leak must be gone after the resampler, and the decoder must lock with 32 ppm
 * of crystal error on top. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "hdz_frontend.h"
#include "hdz_iq.h"
#include "hdz_tables.h"
#include "cpu_radio.h"

enum { SYMBOLS = 230, SETTLED = 40, N = 1024, T = 1056, CP = 32, OUTER = 444 };
static const double LO = 500e3, LEAK = 0.05, RMS = 400;     /* counts of the radio's 12 bits */

static void no_frame(void *ctx, const uint8_t *cells, size_t n, const hdz_mode_t *mode) {
    (void)ctx; (void)cells; (void)n; (void)mode;
}

/* Random QPSK on every used carrier, the continual pilots the same in every symbol */
static void transmit(int16_t *iq, size_t pairs, double fs, double chip, double offset, double shift) {
    static float re[2 * OUTER + 1], im[2 * OUTER + 1], wr[2 * OUTER + 1], wi[2 * OUTER + 1];
    uint32_t seed = 1;
    int symbol = -1, used = 0;
    for (size_t n = 0; n < pairs; ++n) {
        const double t = (double)n / fs, chips = t * chip;
        if ((int)(chips / T) != symbol) {
            symbol = (int)(chips / T);
            used = 0;
            for (int k = -OUTER; k <= OUTER; ++k) {
                if (k >= -8 && k <= 3) continue;
                int pilot = 0;
                for (int p = 0; p < 24; ++p) pilot |= HDZ_PILOTS[p] == k;
                seed = seed * 1664525u + 1013904223u;
                const double a = M_PI / 2 * (pilot ? 0 : seed >> 30)
                               + 2 * M_PI * (k * (chips - symbol * (double)T - CP) / N + fmod(offset * t, 1));
                const double w = 2 * M_PI * (k * chip / N + offset) / fs;
                re[used] = (float)cos(a); im[used] = (float)sin(a);
                wr[used] = (float)cos(w); wi[used++] = (float)sin(w);
            }
        }
        float x = 0, y = 0;
        for (int i = 0; i < used; ++i) {
            const float r = re[i], q = im[i];
            x += r; y += q;
            re[i] = r * wr[i] - q * wi[i];
            im[i] = r * wi[i] + q * wr[i];
        }
        const double scale = RMS / sqrt(used), a = 0.9 + 2 * M_PI * fmod(shift * t, 1);
        iq[2*n] = (int16_t)lrint(fmax(-2047, fmin(2047, x * scale + LEAK * RMS * cos(a))));
        iq[2*n+1] = (int16_t)lrint(fmax(-2047, fmin(2047, y * scale + LEAK * RMS * sin(a))));
    }
}

static void check(hdz_band_t band, double crystal) {
    const int narrow = band == HDZ_BAND_NARROW;
    const uint32_t flags = HDZ_CPU_FLAGS(narrow ? RADIO_FLAGS_HDZ20 : RADIO_FLAGS_HDZ27_HW);
    const double shift = flags & IQP_F_NCO_500K ? LO : 0, offset = shift - LO + crystal;
    const double chip = narrow ? 17e6 : 27e6, fs = narrow ? 30.72e6 : 27e6;
    const uint32_t rate = narrow ? RADIO_RATE_HDZ20 : RADIO_RATE_HDZ27;
    const size_t in = narrow ? 12240 : 21152, out = narrow ? in / 3 * 2 : in;     /* a USB frame */
    const size_t pairs = (size_t)(SYMBOLS * (double)T / chip * fs) / in * in;

    int16_t *iq = malloc(pairs * 2 * sizeof *iq);
    uint8_t *packed = malloc(2 * out);
    hdz_resampler_t rs;
    assert(iq && packed && !hdz_resampler_init(&rs, rate, 0, band));
    hdz_cf_t *y = malloc(hdz_resampler_capacity(&rs, out) * sizeof *y);
    hdz_frontend_t *fe = hdz_frontend_create(rate, 0, 8, band);
    assert(y && fe);
    transmit(iq, pairs, fs, chip, offset, shift);

    double re = 0, im = 0, power = 0;
    size_t at = 0, summed = 0;
    for (size_t from = 0; from < pairs; from += in) {
        size_t got;
        if (narrow) {
            hdz_pack_iq44_20m_ref(iq + 2 * from, in, 7, packed);
            got = hdz_resampler_process_iq44(&rs, packed, out, 7, y);
        } else {
            hdz_pack_iq66_27m_ref(iq + 2 * from, in, 5, packed);
            got = hdz_resampler_process_iq66(&rs, packed, out, 5, y);
        }
        for (size_t i = 0; i < got; ++i, ++at) {
            if (at < SETTLED * T) continue;
            const double a = 2 * M_PI * fmod(shift / chip * (double)at, 1), c = cos(a), s = sin(a);
            re += y[i].re * c + y[i].im * s;
            im += y[i].im * c - y[i].re * s;
            power += y[i].re * y[i].re + y[i].im * y[i].im;
            ++summed;
        }
        hdz_frontend_push_resampled(fe, y, got, no_frame, NULL);
    }
    const double leak = hypot(re, im) / (double)summed / sqrt(power / (double)summed);
    hdz_status_t st;
    hdz_frontend_status(fe, &st);
    printf("%s crystal %+4.0f kHz: leak %.2f %%, locked %d at %+.1f kHz (sent %+.1f)\n", hdz_band_name(band),
           crystal / 1e3, 100 * leak, st.locked, st.carrier_hz / 1e3, offset / 1e3);
    fflush(stdout);
    assert(leak < 0.01);
    assert(st.locked && fabs(st.carrier_hz - offset) < 2e3);
    hdz_frontend_destroy(fe);
    hdz_resampler_free(&rs);
    free(iq); free(packed); free(y);
}

int main(void) {
    for (int sign = -1; sign <= 1; sign += 2) {
        check(HDZ_BAND_NARROW, sign * 190e3);
        check(HDZ_BAND_WIDE, sign * 190e3);
    }
    return 0;
}
