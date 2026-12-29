// SPDX-License-Identifier: AGPL-3.0-or-later
/* Compare the recovered phase increments for identical simulated receivers
 * with independent noise. Two of the four lanes get stuck at full scale. */
#include "../n3/diversity.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
enum { BLOCK = 2048 };
static n3_diversity_t rx;
static int8_t iq[8 * BLOCK];
static uint8_t ph[BLOCK];
static unsigned seed;
static int noise(void)
{
    seed = seed * 1664525u + 1013904223u;
    return (int)(seed >> 27) - 16;
}
static double phase_error(unsigned lanes)
{
    double power = 0;
    int tone[32][8];
    for (int i = 0; i < 32; ++i) {
        for (int a = 0; a < 4; ++a) {
            double angle = i * (2 * M_PI / 32) + 1.3 * a;
            tone[i][2*a] = (int)lround(62 * cos(angle));
            tone[i][2*a+1] = (int)lround(62 * sin(angle));
        }
    }
    seed = 173;
    for (int block = 0; block < 64; ++block) {
        for (int i = 0; i < BLOCK; ++i) {
            for (int a = 0; a < 4; ++a) {
                int re = tone[i % 32][2*a] + noise();
                int im = tone[i % 32][2*a+1] + noise();
                iq[8*i + 2*a] = (lanes & (1u<<a)) ? re : 127;
                iq[8*i + 2*a+1] = (lanes & (1u<<a)) ? im : -128;
            }
        }
        unsigned mask = n3_diversity_phase(&rx, iq, BLOCK, ph);
        assert(mask == lanes);
        if (!lanes) {
            for (int i = 0; i < BLOCK; i++) assert(!ph[i]);
            return 0;
        }
        // An ideal carrier rotates by eight phase codes per sample. Exclude FIR start-up.
        for (int i = 8; i < BLOCK; ++i) {
            int d = (int8_t)(uint8_t)(ph[i] - ph[i-1] - 8);
            power += d * d;
        }
    }
    return power;
}
int main(void)
{
    n3_diversity_init(&rx);
    double four = phase_error(15), dual = phase_error(12);
    assert(phase_error(15) == four);
    phase_error(0);
    assert(phase_error(12) == dual);
    assert(four > 0 && dual > 0);
    double gain = 10 * log10(dual / four);
    printf("Synthetic carrier: four vs two lanes %.2f dB (phase error %.0f vs %.0f)\n", gain, four, dual);
    assert(gain > 2);
    return 0;
}
