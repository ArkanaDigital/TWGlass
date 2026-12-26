// SPDX-License-Identifier: AGPL-3.0-or-later
// What n3/search.h makes of a camera on the tuned channel and on its neighbours, of noise, and of what else is on the air:
// OFDM symbols with random carriers through the radio's 20 MHz filter, an analog picture and a carrier.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "search.h"

enum { PACKETS = 16, CARRIERS = 128 };   // every eighth carrier will do
static const double TURN = 6.283185307179586;

static double rnd(void) { return (rand() + 0.5) / (RAND_MAX + 1.0); }
static double noise(void) { return sqrt(-2 * log(rnd())) * cos(TURN * rnd()); }

typedef enum { CAMERA, ANALOG, CARRIER, NOTHING } what_t;

static hdz_probe_t hear(what_t what, double off_mhz, double snr_db) {
    hdz_probe_t p = {0};
    static double phase[CARRIERS];
    const double amp = what == NOTHING ? 0 : pow(10, snr_db / 20);
    long symbol = -1;
    double fm = 0;
    for (int k = 0; k < PACKETS; ++k) {
        static uint8_t packet[HDZ_PACKET_BYTES];
        int8_t *iq = (int8_t *)packet + HDZ_HEADER_BYTES;
        for (unsigned i = 0; i < HDZ_PAIRS; ++i) {
            const double t = (k * (double)HDZ_PAIRS + i) / 15.36;   // us
            double re = 0, im = 0;
            if (what == CAMERA) {
                const double T = 1056 / 17.0;
                if ((long)(t / T) != symbol) {
                    symbol = (long)(t / T);
                    for (int c = 0; c < CARRIERS; ++c) phase[c] = TURN * rnd();
                }
                for (int c = 0; c < CARRIERS; ++c) {
                    const double f = (c - CARRIERS / 2) * 8 * 17.0 / 1024, at = f + off_mhz;
                    if (fabs(f) > 6.9 || fabs(at) > 9.6) continue;
                    // A whole number of turns per 1024 samples, so that a symbol's start is a copy of its end.
                    const double q = TURN * (f * (t - symbol * T) + off_mhz * t) + phase[c];
                    re += cos(q) / 10;
                    im += sin(q) / 10;
                }
            } else if (what == ANALOG) {
                const double line = fmod(t, 63.556);
                fm += TURN * (line < 4.7 ? -2 : 1 + 0.5 * sin(line) + 0.4 * sin(TURN * 3.58 * t)) / 15.36;
                re = cos(fm); im = sin(fm);
            } else if (what == CARRIER) re = 1;
            // A small offset, as the radio has.
            const double level = 40 / (1 + amp);
            iq[2*i] = (int8_t)lrint(fmax(-128, fmin(127, (amp * re + noise() * 0.7) * level + 3)));
            iq[2*i + 1] = (int8_t)lrint(fmax(-128, fmin(127, (amp * im + noise() * 0.7) * level - 2)));
        }
        hdz_probe_packet(&p, packet);
    }
    return p;
}

int main(void) {
    int bad = 0;
    const struct { const char *name; what_t what; double off, snr; int camera; } c[] = {
        { "camera", CAMERA, 0, 20, 1 }, { "camera 0.5 MHz off", CAMERA, 0.5, 20, 1 }, { "camera, 5 dB", CAMERA, 0, 5, 1 },
        { "camera, 0 dB", CAMERA, 0, 0, 1 }, { "6 MHz beside", CAMERA, 6, 20, 1 }, { "8 MHz beside", CAMERA, -8, 20, 1 },
        { "10 MHz beside", CAMERA, 10, 20, 1 }, { "nothing", NOTHING, 0, 0, 0 }, { "analog picture", ANALOG, 0, 20, 0 },
        { "carrier", CARRIER, 0, 20, 0 },
    };
    float own = 1;
    for (unsigned i = 0; i < sizeof c / sizeof *c; ++i) {
        const hdz_probe_t p = hear(c[i].what, c[i].off, c[i].snr);
        const float score = hdz_probe_score(&p), tilt = hdz_probe_tilt(&p);
        const int right = (score >= HDZ_CAMERA) == c[i].camera;
        if (!i) own = tilt;
        // A channel beside the camera's has to lose against its own.
        const int beside = !c[i].camera || fabs(c[i].off) < 1 || tilt > own + 0.15f;
        printf("%-20s score %.2f, tilt %.2f%s\n", c[i].name, score, tilt, right && beside ? "" : "  WRONG");
        bad += !right || !beside;
    }
    return bad != 0;
}
