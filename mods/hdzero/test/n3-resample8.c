// SPDX-License-Identifier: AGPL-3.0-or-later
// Tones through the N3 resampler: the output rate, the tone's level, and all else that comes out with it.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../n3/resample8.h"

int main(void) {
    // The last tone's image comes out at 8.36 MHz, beyond the edge of the Narrow signal (7.4 MHz).
    static const struct { double mhz, low, high, rest_db; } tones[] = {
        {0.5, .99, 1.01, -35}, {-4, .99, 1.01, -35}, {6, .9, 1.05, -32}, {-7, .6, .7, -10},
    };
    static rs8_t rs;
    static int8_t iq[2 * RS8_PAIRS];
    static hdz_cf_t out[RS8_OUT], off[RS8_OFFSETS];
    for (int i = 0; i < RS8_OFFSETS; ++i) off[i] = (hdz_cf_t){ 300 / 32768.0f, -200 / 32768.0f };
    for (unsigned t = 0; t < sizeof tones / sizeof *tones; ++t) {
        enum { PACKETS = 96, SETTLED = 48 };
        double re = 0, im = 0, power = 0;
        size_t n = 0, from = 0;
        rs8_init(&rs);
        for (int k = 0; k < PACKETS; ++k) {
            const unsigned shift = k & 1 ? 6 : 4;  // the scale may change with every packet
            for (int i = 0; i < RS8_PAIRS; ++i) {
                const double w = 2 * M_PI * fmod(tones[t].mhz / 15.36 * ((double)k * RS8_PAIRS + i), 1);
                iq[2*i] = (int8_t)floor((1500 * cos(w) + 300) / (1 << shift));  // with the radio's offset
                iq[2*i + 1] = (int8_t)floor((1500 * sin(w) - 200) / (1 << shift));
            }
            const size_t got = rs8_process(&rs, iq, shift, off, out);
            assert(got <= RS8_OUT);
            if (k == SETTLED) from = n;
            for (size_t i = 0; k >= SETTLED && i < got; ++i) {
                const double w = 2 * M_PI * fmod(tones[t].mhz / 17 * (double)(n + i), 1), c = cos(w), s = sin(w);
                re += out[i].re * c + out[i].im * s;
                im += out[i].im * c - out[i].re * s;
                power += out[i].re * out[i].re + out[i].im * out[i].im;
            }
            n += got;
        }
        assert(llabs((long long)n - (long long)PACKETS * RS8_PAIRS * RS8_UP / RS8_DOWN) <= 1);
        const double m = (double)(n - from), tone = (re * re + im * im) / m / m;
        const double level = sqrt(tone) * 32768 / 1500, rest_db = 10 * log10((power / m - tone) / tone);
        printf("%+.1f MHz: level %.3f, the rest %.1f dB\n", tones[t].mhz, level, rest_db);
        assert(level > tones[t].low && level < tones[t].high && rest_db < tones[t].rest_db);
    }
    return 0;
}
