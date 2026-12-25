// SPDX-License-Identifier: AGPL-3.0-or-later
/* The N3 receiver's DC tracker (s2_dcf.h) against the radio's own correction as measured on the goggles: once a
 * millisecond the raw offset shows for 32 samples, then the radio subtracts their mean, picture carrier included, goes on
 * correcting for 1920 samples and holds the result (docs/safety.md). The signal is a picture: a plain tone turns the
 * same way in every millisecond and fits any place. */
#include "../n3/analog-n3/sdr/s2_dcf.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MS     15360u      /* samples at 15.36 MSPS */
#define TAKE   8192u       /* a job of the hook */
#define MAXSEG 40u         /* CP_MAX_SEG */
#define AT     4000u       /* where the radio's millisecond begins in ours */

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s: ", #c); printf(__VA_ARGS__); puts(""); } } while (0)
static uint32_t seed = 7;
static double uniform(void) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0; }

/* ring words (A, B; packed int16 I | Q << 16), two samples per 15.36 MSPS sample at 20 MHz; the offset in each */
static uint32_t *ring;
static float (*real)[4];

/* A camera's FM: lines of 976 samples with sync, black and even stretches of 4 to 300 samples, grey near the centre
 * frequency, where the carrier hardly turns and spoils the mean; ra, rb = the radii */
static void radio(uint32_t n, int wide, double ra, double rb, double noise)
{
    const uint32_t per = wide ? 2u : 1u;
    const double raw[4] = { 48, 60, -35, 20 }, r[2] = { ra, rb };
    double dc[4] = { 0 }, sum[4] = { 0 }, z1[4] = { 0 }, z2[4] = { 0 }, ph = 0, level = 0, f = 0;
    for (uint32_t i = 0, left = 0; i < n * per; i++) {
        const uint32_t t = (i + (MS - AT) * per) % (MS * per), x = i / per % 976u;
        if (i % per == 0) {
            if (!left--) { left = 4u + (uint32_t)(uniform() * 296); level = uniform(); }
            f += 0.5 * ((x < 72u ? -0.9 : x < 144u ? -0.4 : -0.4 + 0.9 * level) - f);
        }
        ph += f / per;
        double z[4];
        for (int a = 0; a < 2; a++) {
            z[2 * a]     = r[a] * cos(ph + 1.1 * a) + noise * (uniform() + uniform() - 1);
            z[2 * a + 1] = r[a] * sin(ph + 1.1 * a) + noise * (uniform() + uniform() - 1);
        }
        for (int k = 0; k < 4; k++) {
            /* what it adds up begins 1 sample (at 20 MHz 1.5 of the half ones) before the raw offset shows */
            if (t == 0) sum[k] = z1[k] + (wide ? z2[k] / 2 : 0);
            if (t < 32u * per - 1u) sum[k] += wide && t == 62u ? z[k] / 2 : z[k];
            if (t == 32u * per) dc[k] = -sum[k] / (32 * per);
            z2[k] = z1[k]; z1[k] = z[k];
            const double o = t < 32u * per ? raw[k] : dc[k];
            real[i][k] = (float)o;
            z[k] += o;
            if (t >= 32u * per && t < 1952u * per) dc[k] -= z[k] / (2048. * per);
        }
        for (int a = 0; a < 2; a++)
            ring[2 * i + (uint32_t)a] = (uint32_t)(uint16_t)(int16_t)lrint(z[2 * a]) | (uint32_t)(uint16_t)(int16_t)lrint(z[2 * a + 1]) << 16;
    }
}

/* The hook's loop. off: samples between the place it starts with and the right one; odd: chunks of any multiple of 4;
 * lose: every so many ms one is overwritten (dcs_skip). Returns the share of samples from `from` on whose DC is off by
 * more than 5 % of ra; *found = the ms after which it was last looking for the place. */
static double track(uint32_t n, int wide, double ra, uint32_t off, int odd, uint32_t lose, uint32_t from, uint32_t *found)
{
    static dcs_t st;
    const uint32_t ws = wide ? 4u : 2u, per = wide ? 2u : 1u;
    int32_t q[4] = { 0 };
    uint32_t ma[2] = { 0 }, bad = 0, all = 0, most = 0;
    dcs_start(&st, (MS - AT + off) % MS);
    *found = 0;
    for (uint32_t at = 0; at + TAKE <= n;) {
        uint32_t take = odd ? 4u * (1u + (uint32_t)(uniform() * uniform() * 2047)) : TAKE, ns = 0;
        if (lose && at && at / MS % lose == 0 && at + MS + TAKE <= n) { dcs_skip(&st, MS); at += MS; }
        for (uint32_t k = 0; k < take; ns++) {
            uint32_t dc[2];
            const uint32_t len = dcs_next(&st, ring + (at + k) * ws, ws, 2u, take - k, 4u, q, ma, dc);
            if (!len || len % 4u || len > take - k) { CHECK(0, "a segment of %u samples", len); return 1; }
            if (st.apart) *found = (at + k) / MS + 1u;
            for (uint32_t j = at + k; j < at + k + len; j++) {
                const float *o = real[j * per];
                if (j < from) continue;
                all++;
                bad += hypot((int16_t)(dc[0] & 0xffffu) - o[0], (int16_t)(dc[0] >> 16) - o[1]) > 0.05 * ra;
            }
            k += len;
        }
        if (ns > most) most = ns;
        at += take;
    }
    CHECK(most <= MAXSEG, "%u segments in a job", most);
    return all ? (double)bad / all : 0;
}

int main(void)
{
    const uint32_t n = 900u * MS;
    ring = malloc((size_t)n * 16u);
    real = malloc((size_t)n * 2u * sizeof *real);
    for (int wide = 0; wide < 2; wide++) {
        const double ra = wide ? 900 : 540;
        uint32_t ms;
        radio(n, wide, ra, ra * 0.8, 20);
        double b = track(60u * MS, wide, ra, 0, 0, 0, 6u * MS, &ms);
        CHECK(b < 0.002 && !ms, "%d MHz: %.2f %% of the samples off", wide ? 20 : 10, 100 * b);
        b = track(60u * MS, wide, ra, 0, 1, 0, 6u * MS, &ms);
        CHECK(b < 0.002 && !ms, "%d MHz, any chunks: %.2f %% off", wide ? 20 : 10, 100 * b);
        b = track(60u * MS, wide, ra, 0, 0, 7, 6u * MS, &ms);
        /* the offset of the one after it is not known: it takes the fit up to an eighth of a millisecond */
        CHECK(b < 0.125 / 7 * 1.5 && !ms, "%d MHz, milliseconds lost: %.2f %% off", wide ? 20 : 10, 100 * b);
        b = track(n, wide, ra, 5003, 0, 0, 800u * MS, &ms);
        CHECK(b < 0.002 && ms > 20 && ms < 800, "%d MHz: place found after %u ms, %.2f %% off", wide ? 20 : 10, ms, 100 * b);
    }
    radio(40u * MS, 1, 0, 0, 120);          /* no signal: only has to keep going */
    uint32_t ms;
    track(40u * MS, 1, 1, 0, 0, 0, 40u * MS, &ms);
    if (!fails) puts("ok");
    return fails ? 1 : 0;
}
