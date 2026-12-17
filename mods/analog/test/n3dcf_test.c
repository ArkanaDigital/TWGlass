// SPDX-License-Identifier: AGPL-3.0-or-later
/* The N3 receiver's DC tracker (s2_dcf.h) at a recalibration pulse of the radio: the samples before the pulse
 * keep the old DC, both antennas follow the new one right behind it, and noise alone adds few segments. */
#include "../n3/analog-n3/sdr/s2_dcf.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define N      32768u      /* four jobs of the hook's CP lane */
#define TAKE   8192u
#define MAXSEG 40u         /* CP_MAX_SEG */
#define STEP   14000u      /* first sample of the pulse */
#define PULSE  20u

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s: ", #c); printf(__VA_ARGS__); puts(""); } } while (0)
static double uniform(void) { return (rand() + 0.5) / ((double)RAND_MAX + 1); }

static uint32_t src[N * 2u];            /* A, B per sample, packed int16 I | Q << 16 as in the ring */
static int16_t  dc[N][4];               /* DC applied to each sample: A i, q, B i, q */
static uint8_t  pulse_seg[N];           /* the sample is in a segment marked as a pulse */

static uint32_t pack(double i, double q)
{
    return (uint32_t)(uint16_t)(int16_t)lrint(i) | ((uint32_t)(uint16_t)(int16_t)lrint(q) << 16);
}

/* An FM carrier (0 = noise only) on both antennas, the DC stepping at STEP behind a pulse of ~1000 counts */
static void make(double ra, double rb, double noise, int with_step)
{
    double ph = 0, f = 0.3;
    for (uint32_t k = 0; k < N; k++) {
        f += 0.02 * (uniform() - 0.5);
        if (f > 0.6) f = 0.6;
        if (f < -0.6) f = -0.6;
        ph += f;
        const int after = with_step && k >= STEP + PULSE, in = with_step && k >= STEP && k < STEP + PULSE;
        const double a = in ? 1000 : ra, b = in ? 800 : rb, p = in ? 1.0 + 0.4 * (k - STEP) : ph;
        src[k * 2u]      = pack(a * cos(p) + (after ? 60 : 10) + noise * (uniform() - 0.5),
                                a * sin(p) + (after ? -40 : -5) + noise * (uniform() - 0.5));
        src[k * 2u + 1u] = pack(b * cos(p + 1) + (after ? -50 : -8) + noise * (uniform() - 0.5),
                                b * sin(p + 1) + (after ? 30 : 6) + noise * (uniform() - 0.5));
    }
}

/* The hook's CP lane (s2_ap_hook.c): segments of at most DCF_TAKE, B restarts with A on a marked chunk.
 * Returns the number of marked chunks; *max_seg = the most segments one job needed. */
static uint32_t lane(uint32_t *max_seg)
{
    dcf_t a, b;
    int32_t q10[4] = {0, 0, 0, 0};
    uint32_t ma[2] = {0, 0}, marked = 0;
    dcf_reset(&a);
    dcf_reset(&b);
    *max_seg = 0;
    for (uint32_t base = 0; base < N; base += TAKE) {
        uint32_t off = 0, ns = 0;
        while (off < TAKE) {
            uint32_t len = TAKE - off, cut = 0;
            if (len > DCF_TAKE) len = DCF_TAKE;
            const uint32_t *s = src + (base + off) * 2u;
            const uint32_t da = dcf_update(s, 2u, len, &a, &q10[0], &q10[1], &ma[0], &cut);
            const uint32_t pulse = cut & 1u;
            if (cut & ~7u) len = cut & ~7u;
            const uint32_t db = pulse ? dcf_hold(&b, &q10[2], &q10[3])
                                      : dcf_update(s + 1u, 2u, len, &b, &q10[2], &q10[3], &ma[1], NULL);
            for (uint32_t k = base + off; k < base + off + len; k++) {
                dc[k][0] = (int16_t)(da & 0xffffu); dc[k][1] = (int16_t)(da >> 16);
                dc[k][2] = (int16_t)(db & 0xffffu); dc[k][3] = (int16_t)(db >> 16);
                pulse_seg[k] = (uint8_t)pulse;
            }
            marked += pulse;
            off += len;
            ns++;
        }
        if (ns > *max_seg) *max_seg = ns;
    }
    return marked;
}

/* Largest distance of the applied DC from (ai, aq) / (bi, bq) over [from, to) */
static int worst(uint32_t from, uint32_t to, int ai, int aq, int bi, int bq)
{
    const int want[4] = { ai, aq, bi, bq };
    int w = 0;
    for (uint32_t k = from; k < to; k++)
        for (int c = 0; c < 4; c++) if (abs(dc[k][c] - want[c]) > w) w = abs(dc[k][c] - want[c]);
    return w;
}

int main(void)
{
    uint32_t max_seg, marked;
    srand(7);

    make(200, 150, 4, 1);
    marked = lane(&max_seg);
    CHECK(marked == 1u, "%u chunks marked as a pulse", marked);
    for (uint32_t k = STEP; k < STEP + PULSE; k++)
        if (!pulse_seg[k]) { CHECK(pulse_seg[k], "pulse sample %u is outside the marked chunk", k - STEP); break; }
    int w = worst(STEP - 2048u, STEP, 10, -5, -8, 6);
    CHECK(w <= 4, "DC before the pulse is off by %d", w);
    w = worst(STEP + PULSE + 1024u, N, 60, -40, -50, 30);
    CHECK(w <= 6, "DC from 1024 samples behind the pulse is off by %d", w);
    CHECK(max_seg <= MAXSEG, "%u segments in a job", max_seg);

    make(200, 150, 4, 0);                       /* a steady carrier: nothing to mark */
    marked = lane(&max_seg);
    CHECK(marked == 0u && max_seg == TAKE / DCF_TAKE, "steady carrier: %u marked, %u segments", marked, max_seg);

    make(0, 0, 120, 0);                         /* no signal: the search rate bounds the extra segments */
    marked = lane(&max_seg);
    CHECK(marked <= N / DCF_PULSE_GAP && max_seg <= TAKE / DCF_TAKE + 2u * (TAKE / DCF_PULSE_GAP) + 2u,
          "noise only: %u marked, %u segments in a job", marked, max_seg);

    if (!fails) puts("ok");
    return fails ? 1 : 0;
}
