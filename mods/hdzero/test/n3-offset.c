// SPDX-License-Identifier: AGPL-3.0-or-later
// A signal with the offset N3's radio leaves in it, a new one every millisecond, against
// the same signal without it: how much of the offset is left (docs/safety.md, 2026-12-25).
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../n3/offset.h"

// steps: every so many ms the gain changes, and the raw offset by a fifth. 0: never.
static struct { double rms, raw[2]; int shift, steps; } radio = { 1000, { 60, -45 }, 5, 0 };
static uint64_t seed = 1;
static double gauss(void) {
    double sum = -6;
    for (int i = 0; i < 12; ++i) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        sum += (double)(seed >> 11) / 9007199254740992.0;
    }
    return sum;
}
static int8_t eight(double v) {
    const double q = floor(v / (1 << radio.shift));
    return (int8_t)(q > 127 ? 127 : q < -128 ? -128 : q);
}

// The error in dB of the signal from packet `from` to `to`. Rounding both signals to
// eight bits leaves -37.7 dB. The window begins at pair `start` of a millisecond, from
// packet `jump` on elsewhere. rate 0: the offset never changes. found: where the remover
// sees the window in the end, -1 for nowhere. around: the error in the window, where the
// radio's raw offset shows, and eight pairs on each side.
static double left(double rate, int start, int jump, int from, int to, int *found, double *around) {
    static dc_t d;
    static rs8_t rs;
    static const hdz_cf_t none[RS8_OFFSETS];
    static int8_t clean[DC_PACKETS][2 * RS8_PAIRS];
    static hdz_cf_t out[RS8_OUT], want[RS8_OUT];
    double o[2] = { 0, 0 }, mean[2] = { 0, 0 }, error = 0, power = 0, close = 0, close_power = 0;
    int t = DC_MS - start, ms = 0;
    dc_init(&d);
    rs8_init(&rs);
    for (int p = 0; p < to + DC_HELD; ++p) {
        if (p == jump) t = (t + 6000) % DC_MS;
        int8_t *iq = dc_slot(&d);
        for (int k = 0; k < RS8_PAIRS; ++k, t = (t + 1) % DC_MS)
            for (int i = 0; i < 2; ++i) {
                const double x = radio.rms * gauss();
                if (rate > 0 && !t) { o[i] = mean[i] = 0; ms += i; }
                const double raw = radio.raw[i] * (radio.steps && ms / radio.steps % 2 ? 1.2 : 1);
                const double y = x + raw + (rate > 0 && t == DC_OFF ? o[i] / 2 : o[i]);
                iq[2 * k + i] = eight(y);
                clean[p % DC_PACKETS][2 * k + i] = eight(x);
                if (rate <= 0) continue;
                if (t < DC_OFF) {
                    mean[i] += y / DC_OFF;
                    if (t == DC_OFF - 1) o[i] = -mean[i];
                } else if (t < DC_OFF + DC_MOVES) o[i] -= rate * y;
            }
        dc_put(&d, (unsigned)radio.shift);
        if (p < DC_HELD) continue;
        const size_t n = dc_get(&d, out);
        assert(rs8_process(&rs, clean[(p - DC_HELD) % DC_PACKETS], (unsigned)radio.shift, none, want) == n);
        for (size_t j = 0; p - DC_HELD >= from && j < n; ++j) {
            const double re = out[j].re - want[j].re, im = out[j].im - want[j].im;
            const double e = re * re + im * im, w = want[j].re * want[j].re + want[j].im * want[j].im;
            error += e;
            power += w;
            const int64_t pair = (int64_t)(p - DC_HELD) * RS8_PAIRS + (int64_t)j * RS8_DOWN / RS8_UP - RS8_TAPS / 2;
            if ((pair + 2 * DC_MS - start + 8) % DC_MS < DC_OFF + 16) { close += e; close_power += w; }
        }
    }
    *found = d.locked == 2 ? (int)(d.window % DC_MS) : -1;
    *around = 10 * log10(close / close_power);
    return 10 * log10(error / power);
}

int main(void) {
    int found;
    double around;
    // Until the window is found only the slow mean goes, as before.
    const double before = left(1 / 4240., 5003, -1, 40, 200, &found, &around);
    const double after = left(1 / 4240., 5003, -1, 600, 1100, &found, &around);
    printf("steps: %.1f dB while searching, %.1f dB after, %.1f dB around the window\n", before, after, around);
    assert(before > -20 && after < -34 && around < -26 && found == 5003);
    const double strong = left(1 / 1530., 15350, -1, 600, 1100, &found, &around);
    printf("a strong signal, where the offset follows faster: %.1f dB\n", strong);
    assert(strong < -30 && found == 15350);
    const double moved = left(1 / 4240., 100, 600, 1700, 2200, &found, &around);
    printf("after the window moved: %.1f dB\n", moved);
    assert(moved < -34 && found == 100 - 6000 + DC_MS);
    const double steady = left(0, 0, -1, 600, 1700, &found, &around);
    printf("without steps: %.1f dB\n", steady);
    assert(steady < -37 && found < 0);
    // A hand before the antenna: the signal is weaker than the raw offset, and the gain changes all the time.
    radio.rms = 55; radio.raw[0] = -113; radio.raw[1] = -38; radio.shift = 2; radio.steps = 23;
    const double weak = left(1 / 4240., 12800, -1, 600, 1100, &found, &around);
    printf("a weak signal: %.1f dB, %.1f dB around the window\n", weak, around);
    assert(weak < -29 && around < -23 && found == 12800);
    return 0;
}
