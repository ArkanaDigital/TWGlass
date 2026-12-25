/* s2_dcf.h - complex DC tracker by circle fit (ported from SkinyShark/djAI 73dd169), shared by the
 * M7 hook (s2_ap_hook.c, CP offload path) and its host check test_dcf.c. Freestanding: no libgcc calls. */
#ifndef S2_DCF_H
#define S2_DCF_H
#include <stdint.h>

/* DCF-BEGIN: complex DC (LO leakage) tracker by circle fit, ported from djAI (SkinyShark/djAI 73dd169),
 * generalised to a word stride (1-ant / dual MRC / dup2). Feeds the CP offload with one DC per segment.
 *
 * The receiver's DC offset is not constant: the radio sets its DC compensation anew every millisecond
 * (dcs_next below), each time stepping the offset by up to the carrier's radius. A mean of the samples
 * cannot follow that (an FM carrier's mean is not the DC unless the phase is spread evenly), and every
 * residual acts as a carrier at the RX centre: a weave pattern in the picture all the time and a dashed
 * line plus a wavy band after each step.
 *
 * An FM carrier is a circle around the DC point, so the centre is fitted instead. For two samples on the
 * same circle 2*(z1 - z2).c = |z1|^2 - |z2|^2, which is linear in the centre c: probes every ~32
 * samples feed the 2x2 normal equations (27 / 37 samples in turn, so that no carrier frequency puts all
 * probes on one phase). Probes whose distance from the running DC is off the tracked radius are left
 * out: the channel filter turns fast video edges into amplitude dips that would pull the fit. Several
 * probes off, or the last ones of a chunk, mean the DC has stepped: the chunk is cut at the first probe
 * that left the old circle, so the samples before it keep the old DC, and the chunk behind it starts
 * with an ungated fit and a new radius. */
#define DCF_BLOCK  10u   /* chords needed for a fit */
#define DCF_JUMP   20    /* |dI| + |dQ| between a fit and the running DC that is taken over at once */
#define DCF_STEPD  30    /* same, for an ungated fit to count as a step */
#define DCF_HOT    6u    /* fits after a step that are taken over directly (settling) */
#define DCF_TAKE   512u  /* segment length: one fit per half line */
#ifndef DCF_HOT_PA           /* probe spacing while the offset settles: a fit from every chunk's own samples */
#define DCF_HOT_PA 11u
#define DCF_HOT_PB 13u
#endif
/* Circle tolerances on |z - c|^2 - r^2: r^2 >> SH + ADD. Gate = fit probes (SH - 1 while settling),
 * OFF = step search. ADD is the receiver noise term: noise spreads |z - c|^2 by ~2 r sigma, so at the N3's
 * small carrier (r 15..60 counts, sigma ~1.4) the relative term alone threw out good probes and cut on
 * noise. 256 ~ 3 sigma at r = 30; negligible on the G3 (r ~500+). tools/dcfsim/dcf_sim.py, 2026-12-12:
 * FM error at r = 30 / 15: 7.6 / 13.6 codes with 64, 6.0 / 10.9 with 256; test_dcf unchanged. */
#ifndef DCF_GATE_SH
#define DCF_GATE_SH 3u
#endif
#ifndef DCF_GATE_ADD
#define DCF_GATE_ADD 256u
#endif
#ifndef DCF_OFF_SH
#define DCF_OFF_SH 3u
#endif
#ifndef DCF_OFF_ADD
#define DCF_OFF_ADD 256u
#endif
#ifndef DCF_PA            /* probe spacing, alternately PA and PB samples (both odd) */
#define DCF_PA 27u
#define DCF_PB 37u
#endif
/* Tracker state, on the stream function's stack (zero-wait DTCM) */
typedef struct {
    int64_t  l[5];               /* chord sums: dx*dx, dx*dy, dy*dy, dx*dp, dy*dp */
    int32_t  px, py, sx, sy;     /* last probe; sums of the probes in the fit */
    uint32_t pp, have, n, nbad, carry, es, en, sp, ng;
    uint32_t r2;                 /* tracked radius^2, 0 = unknown */
    uint32_t hot, raw;           /* fits left that follow directly / chunks left with the gate open */
} dcf_t;

static void dcf_reset(dcf_t *st)
{
    volatile uint32_t *z = (volatile uint32_t *)(void *)st;
    for (uint32_t i = 0u; i < sizeof(*st) / 4u; i++) z[i] = 0u;
}

/* 64-bit helpers on 32-bit halves: no libgcc shift calls in the hook */
static uint32_t dcf_bits(int64_t v)
{
    uint32_t hi = (uint32_t)((uint64_t)v >> 32), lo = (uint32_t)v;
    if (hi) return 64u - (uint32_t)__builtin_clz(hi);
    return lo ? 32u - (uint32_t)__builtin_clz(lo) : 0u;
}

static int64_t dcf_asr(int64_t v, uint32_t s)
{
    uint32_t lo = (uint32_t)v;
    int32_t  hi = (int32_t)((uint64_t)v >> 32);
    if (s == 0u) return v;
    if (s >= 32u) {
        s -= 32u;
        lo = (uint32_t)(hi >> (s > 31u ? 31u : s));
        hi >>= 31;
    } else {
        lo = (lo >> s) | ((uint32_t)hi << (32u - s));
        hi >>= s;
    }
    return (int64_t)(((uint64_t)(uint32_t)hi << 32) | lo);
}

static int32_t dcf_div(int64_t n, int64_t det, int32_t e, uint32_t *ok)
{
    /* n * 2^e / det with 32-bit division: shift both down until they fit */
    uint32_t nb = dcf_bits(n < 0 ? -n : n);
    int32_t rn = (nb > 30u) ? (int32_t)(nb - 30u) : 0;
    if (rn < -e) rn = -e;
    int32_t rd = rn + e;
    uint32_t db = dcf_bits(det);
    if ((int32_t)db - rd > 30) { int32_t x = (int32_t)db - rd - 30; rn += x; rd += x; }
    int32_t N = (int32_t)dcf_asr(n, (uint32_t)rn);
    int32_t D = (int32_t)dcf_asr(det, (uint32_t)rd);
    if (D < 256) { *ok = 0u; return 0; }
    int32_t q = (N + (N < 0 ? -(D >> 1) : (D >> 1))) / D;
    if (q > 16383 || q < -16383) *ok = 0u;
    return q;
}

/* Centre of the circle from the chord sums; 0 = not solvable (too little arc or no signal) */
static __attribute__((noinline)) uint32_t dcf_solve(const int64_t *s, int32_t *ocx, int32_t *ocy)
{
    int64_t m = s[0] > s[2] ? s[0] : s[2];
    uint32_t sh = dcf_bits(m);
    sh = (sh > 30u) ? sh - 30u : 0u;
    int32_t a = (int32_t)dcf_asr(s[0], sh), b = (int32_t)dcf_asr(s[1], sh), c = (int32_t)dcf_asr(s[2], sh);
    int64_t ac  = (int64_t)a * c;
    int64_t det = ac - (int64_t)b * b;
    if (det <= 0 || det < (int64_t)((uint64_t)ac >> 3)) return 0u;
    int64_t mb = s[3] < 0 ? -s[3] : s[3];
    int64_t t  = s[4] < 0 ? -s[4] : s[4];
    if (t > mb) mb = t;
    uint32_t shb = dcf_bits(mb);
    shb = (shb > 30u) ? shb - 30u : 0u;
    int32_t u = (int32_t)dcf_asr(s[3], shb), v = (int32_t)dcf_asr(s[4], shb);
    /* c = N / det / 2, with |z|^2 kept >> 4 and the sums scaled by sh / shb */
    int32_t e = (int32_t)shb - (int32_t)sh + 3;
    uint32_t ok = 1u;
    *ocx = dcf_div((int64_t)u * c - (int64_t)v * b, det, e, &ok);
    *ocy = dcf_div((int64_t)a * v - (int64_t)b * u, det, e, &ok);
    return ok;
}

/* 1 = the sample is not on the circle (cx, cy, r2) */
static uint32_t dcf_off(uint32_t w, int32_t cx, int32_t cy, uint32_t r2)
{
    int32_t di = (int16_t)(w & 0xffffu) - cx;
    int32_t dq = (int16_t)(w >> 16) - cy;
    uint32_t d2 = (uint32_t)(di * di) + (uint32_t)(dq * dq);
    uint32_t e = (d2 > r2) ? d2 - r2 : r2 - d2;
    return (e > (r2 >> DCF_OFF_SH) + DCF_OFF_ADD) ? 1u : 0u;
}

/* First sample of the chunk that is no longer on the circle (cx, cy, r2): the first probe off the
 * circle with three of the next four off as well. n_samps = none. */
static __attribute__((noinline)) uint32_t dcf_find_step(const uint32_t *src, uint32_t ws, uint32_t n_samps,
                                                        int32_t cx, int32_t cy, uint32_t r2)
{
    for (uint32_t k = 0u; k < n_samps; k += 8u) {
        if (!dcf_off(src[k * ws], cx, cy, r2)) continue;
        uint32_t more = 0u, seen = 0u;
        for (uint32_t j = k + 8u; j < n_samps && seen < 4u; j += 8u, seen++)
            more += dcf_off(src[j * ws], cx, cy, r2);
        if (more >= 3u || (seen < 4u && more == seen)) return (k >= 8u) ? k - 8u : 0u;
    }
    return n_samps;
}

/* Adds the chords between the probes of a chunk to l, no radius gate; *dev += the probes' |dI| + |dQ| from (cx, cy).
 * Returns the number of chords. */
static __attribute__((noinline)) uint32_t dcf_chords(const uint32_t *src, uint32_t ws, uint32_t n_samps, int64_t *l,
                                                     int32_t cx, int32_t cy, uint32_t *dev)
{
    int32_t px = 0, py = 0;
    uint32_t pp = 0u, n = 0u;
    const uint32_t pa = DCF_PA, pb = DCF_PB;      /* read once: DCF_PA may be a live setting */
    for (uint32_t k = 0u; k < n_samps; k += (k & 1u) ? pb : pa) {
        uint32_t w = src[k * ws];
        int32_t x = (int16_t)(w & 0xffffu), y = (int16_t)(w >> 16);
        uint32_t p = ((uint32_t)(x * x) + (uint32_t)(y * y)) >> 4;
        *dev += (uint32_t)(x > cx ? x - cx : cx - x) + (uint32_t)(y > cy ? y - cy : cy - y);
        if (k) {
            int32_t dx = x - px, dy = y - py, dp = (int32_t)(p - pp);
            l[0] += (int64_t)dx * dx; l[1] += (int64_t)dx * dy; l[2] += (int64_t)dy * dy;
            l[3] += (int64_t)dx * dp; l[4] += (int64_t)dy * dp;
            n++;
        }
        px = x; py = y; pp = p;
    }
    return n;
}

/* The circle's centre from one chunk (after a step or without a known radius) */
static __attribute__((noinline)) uint32_t dcf_fit_raw(const uint32_t *src, uint32_t ws, uint32_t n_samps,
                                                      int32_t *ocx, int32_t *ocy)
{
    int64_t l[5];
    uint32_t dev = 0u;
    l[0] = 0; l[1] = 0; l[2] = 0; l[3] = 0; l[4] = 0;
    return (dcf_chords(src, ws, n_samps, l, 0, 0, &dev) >= DCF_BLOCK) ? dcf_solve(l, ocx, ocy) : 0u;
}

/* Probes the chunk about to be demodulated (n_samps samples, ws words apart), updates the DC estimate
 * and the envelope mean_abs, returns the DC as packed int16 I | Q << 16.
 * *o_cut (optional): != 0 -> demodulate only this many samples (a multiple of 8) with the returned DC,
 * a DC step follows. */
static __attribute__((noinline)) uint32_t dcf_update(
    const uint32_t *src, uint32_t ws, uint32_t n_samps, dcf_t *st,
    int32_t *io_dc_i_q10, int32_t *io_dc_q_q10, uint32_t *io_mean_abs, uint32_t *o_cut)
{
    int32_t dci = *io_dc_i_q10 >> 10, dcq = *io_dc_q_q10 >> 10;
    uint32_t k = st->carry, n = st->n, nbad = st->nbad, have = st->have, pp = st->pp;
    int32_t px = st->px, py = st->py, sx = st->sx, sy = st->sy;
    uint32_t es = st->es, en = st->en, sp = st->sp, ng = st->ng;
    uint32_t hot = st->hot, raw = st->raw, r2 = st->r2, tail = 0u;
    /* radius gate: 6 % (12 % while the offset settles), open without a known radius */
    const uint32_t gate = (raw == 0u && r2 != 0u) ? (r2 >> (hot ? DCF_GATE_SH - 1u : DCF_GATE_SH)) + DCF_GATE_ADD
                                                  : 0xffffffffu;
    int64_t l0 = st->l[0], l1 = st->l[1], l2 = st->l[2], l3 = st->l[3], l4 = st->l[4];
    /* read once: DCF_PA may be a live setting */
    const uint32_t pa = hot ? DCF_HOT_PA : DCF_PA, pb = hot ? DCF_HOT_PB : DCF_PB;
    for (; k < n_samps; k += (k & 1u) ? pb : pa) {
        uint32_t w = src[k * ws];
        int32_t x = (int16_t)(w & 0xffffu);
        int32_t y = (int16_t)(w >> 16);
        int32_t di = x - dci, dq = y - dcq;
        uint32_t d2 = (uint32_t)(di * di) + (uint32_t)(dq * dq);
        if (((d2 > r2) ? d2 - r2 : r2 - d2) <= gate) {
            uint32_t p = ((uint32_t)(x * x) + (uint32_t)(y * y)) >> 4;
            if (have) {
                int32_t dx = x - px, dy = y - py, dp = (int32_t)(p - pp);
                l0 += (int64_t)dx * dx;
                l1 += (int64_t)dx * dy;
                l2 += (int64_t)dy * dy;
                l3 += (int64_t)dx * dp;
                l4 += (int64_t)dy * dp;
                n++;
            }
            have = 1u; px = x; py = y; pp = p;
            sx += x; sy += y; sp += p >> 4; ng++;
            tail = 0u;
        } else {
            nbad++;
            tail++;
        }
        if (io_mean_abs) {
            if (di < 0) di = -di;
            if (dq < 0) dq = -dq;
            es += (uint32_t)(di + dq);
            if (++en >= 8u) {
                uint32_t ma = es >> 4;
                uint32_t cur = *io_mean_abs;
                *io_mean_abs = cur ? ((cur * 7u + ma) >> 3) : ma;
                es = 0u; en = 0u;
            }
        }
    }
    uint32_t carry = k - n_samps, cut = 0u;
    if (n + nbad >= DCF_BLOCK) {
        int32_t lx = 0, ly = 0;
        uint32_t fitted = 0u, stepped = 0u;
        if (nbad >= 4u || tail >= 2u) {
            /* probes off the circle: the DC stepped (or the level changed, or there is no carrier) */
            uint32_t c = (o_cut && n_samps >= 128u) ? (dcf_find_step(src, ws, n_samps, dci, dcq, r2) & ~7u) : 0u;
            if (c >= 64u && c < (n_samps & ~7u)) {
                cut = c;                                  /* old DC up to the step, restart behind it */
                carry = 0u; have = 0u;
                stepped = 1u;
            } else if (dcf_fit_raw(src, ws, n_samps, &lx, &ly)) {
                int32_t jx = lx - dci; if (jx < 0) jx = -jx;
                int32_t jy = ly - dcq; if (jy < 0) jy = -jy;
                if (jx + jy > DCF_STEPD) {
                    *io_dc_i_q10 = lx << 10;
                    *io_dc_q_q10 = ly << 10;
                    stepped = 1u;
                } else if (nbad >= 4u && n < DCF_BLOCK) {
                    /* Radius changed (AGC step or fade) without DC moving: clear r2 so next block re-locks */
                    r2 = 0u;
                }
            } else if (nbad >= 4u) {
                /* Step already active at chunk start and dcf_fit_raw could not solve (small
                 * remainder chunk < ~350 samples, ANT-B without o_cut, or slow-rotating arc):
                 * clear r2 and re-open the gate so the next block fits instead of deadlocking
                 * on the old circle until the next 1 ms subframe. */
                have = 0u;
                stepped = 1u;
            }
        }
        if (stepped) {
            /* a second step right behind one: no clean carrier, leave the gate open for a while */
            if (hot >= DCF_HOT - 1u) raw = 32u;
            hot = DCF_HOT;
            r2 = 0u;                                      /* next chunk: ungated fit, then its radius */
        } else {
            if (n >= DCF_BLOCK) {
                int64_t l[5];
                l[0] = l0; l[1] = l1; l[2] = l2; l[3] = l3; l[4] = l4;
                if (dcf_solve(l, &lx, &ly)) {
                    int32_t jx = lx - dci; if (jx < 0) jx = -jx;
                    int32_t jy = ly - dcq; if (jy < 0) jy = -jy;
                    uint32_t sh = 2u;
                    if (hot) { hot--; sh = 0u; }
                    else if (jx + jy > DCF_JUMP) { sh = 0u; }
                    *io_dc_i_q10 += ((lx << 10) - *io_dc_i_q10) >> sh;
                    *io_dc_q_q10 += ((ly << 10) - *io_dc_q_q10) >> sh;
                    fitted = 1u;
                }
            }
            if (raw) raw--;
        }
        if (!cut) { dci = *io_dc_i_q10 >> 10; dcq = *io_dc_q_q10 >> 10; }
        if (fitted && ng) {
            /* mean |z - c|^2 of the fitted probes around the DC in use */
            int32_t mx = sx / (int32_t)ng, my = sy / (int32_t)ng;
            int32_t rr = (int32_t)((sp / ng) << 8) - 2 * (dci * mx + dcq * my) + dci * dci + dcq * dcq;
            if (rr > 0) r2 = (r2 && !hot) ? r2 - (r2 >> 2) + ((uint32_t)rr >> 2) : (uint32_t)rr;
        }
        l0 = l1 = l2 = l3 = l4 = 0;
        n = 0u; nbad = 0u;
        sx = 0; sy = 0; sp = 0u; ng = 0u;
    }
    if (o_cut) *o_cut = cut;
    st->l[0] = l0; st->l[1] = l1; st->l[2] = l2; st->l[3] = l3; st->l[4] = l4;
    st->carry = carry; st->n = n; st->nbad = nbad; st->have = have;
    st->px = px; st->py = py; st->pp = pp;
    st->sx = sx; st->sy = sy; st->sp = sp; st->ng = ng;
    st->es = es; st->en = en; st->r2 = r2;
    st->hot = hot; st->raw = raw;
    return ((uint32_t)(uint16_t)(int16_t)dci) | ((uint32_t)(uint16_t)(int16_t)dcq << 16);
}

/* Once a millisecond the radio measures its offset: for 2.08 us its compensation is off and the raw offset shows, then
 * it takes away the mean of those samples. For the next 125 us it goes on correcting, by 1/2048 of every sample it
 * hands out, and then it holds. A carrier near 0 Hz hardly turns in 2 us, so its own mean goes in as well: the offset
 * jumps by up to the carrier's radius, where a fit needs 50 to 100 us to follow. But all of that comes from samples
 * that are here too. Only the raw offset is unknown, and it changes with gain and channel alone: it is learnt from
 * where the circle's centre is while the radio holds, and the offset is then computed instead of fitted.
 * The 2.08 us start with the DMA or anywhere in the millisecond, for every tune anew. Only at their real place does
 * every millisecond give the same raw offset: all places are tried, 64 at a time (docs/safety.md). */
#define DCS_SLOT 15360u   /* 1 ms at 15.36 MSPS */
#define DCS_WIN  32u
#define DCS_RUN  1920u
#define DCS_STEP 128u     /* segment length while the radio goes on correcting: 6 % of the offset */
#define DCS_USE  3u       /* milliseconds that have to agree on the raw offset */
#define DCS_AVG  7u       /* it is a mean over about 8 of them */
#define DCS_LOST 12u      /* milliseconds without agreement (8 with it make up for one) until the window is looked for */
#define DCS_TRY  64u      /* places tried at once, */
#define DCS_FAR  8u       /* so many samples apart, then 1 around the best, */
#define DCS_LOOK 4u       /* for so many milliseconds (twice, then four times as many if that was the wrong place), then
                           * 16, and only in every second one: a look is slow */
typedef struct {
    dcf_t    f;           /* follows the offset as long as the raw one is not known */
    int64_t  l[5];        /* chord sums since the radio holds, */
    uint32_t nl;          /* their number */
    int32_t  raw[2];      /* raw offset I, Q, Q10 */
    int32_t  m[2];        /* minus the offset the radio leaves, I, Q, Q10 */
    uint32_t n;           /* milliseconds `raw` was learnt from */
} dcs_ant_t;
typedef struct {
    dcs_ant_t a[2];
    uint32_t  pos;        /* samples since the start of the last window, or of the first one tried */
    uint32_t  gap;        /* samples of this millisecond are missing: m is not known */
    uint32_t  lost;       /* milliseconds without a known raw offset, times 8 */
    uint32_t  apart;      /* samples between two places tried, 0 = the window is found */
    uint32_t  looked;     /* milliseconds in t, */
    uint32_t  looks;      /* and how many it takes */
    uint32_t  rest;       /* this one is left out */
    uint32_t  tried;      /* samples from the first place of all to the first one in t */
    uint32_t  place;      /* the best one so far, from the first one, */
    uint32_t  spread;     /* and how far apart its raw offsets were, against the signal */
    uint32_t  ant;        /* the stronger antenna: it decides */
    int32_t   b[DCS_TRY + DCS_WIN][2];   /* sums over `apart` samples each, I, Q, as Q10 of a mean over the window */
    int32_t   t[DCS_TRY][3];             /* sums over the raw offsets a place gives: I, Q and the square */
} dcs_t;

static __attribute__((noinline)) void dcs_zero(void *p, uint32_t bytes)
{
    volatile uint32_t *z = (volatile uint32_t *)p;
    for (; bytes; bytes -= 4u) *z++ = 0u;
}

/* The stream starts anew, `samples` after the start of the DMA */
static void dcs_start(dcs_t *st, uint32_t samples)
{
    dcs_zero(st, sizeof(*st));
    st->pos = samples % DCS_SLOT;
    st->gap = 1u;
}

/* These samples never reach dcs_next (overwritten, or left out to catch up) */
static void dcs_skip(dcs_t *st, uint32_t samples)
{
    st->pos = (st->pos + samples) % DCS_SLOT;
    st->gap = 1u;
}

/* Adds w times n samples, `step` words apart, to o: I, Q of antenna A, I, Q of B. One bus read for both: the ring is
 * slow to read. */
static __attribute__((noinline)) void dcs_sum(const uint32_t *s, uint32_t n, uint32_t step, int32_t w, int32_t *o)
{
    int32_t ai = 0, aq = 0, bi = 0, bq = 0;
    for (; n; n--, s += step) {
        const uint64_t v = *(const uint64_t *)(const void *)s;
        const uint32_t a = (uint32_t)v, b = (uint32_t)(v >> 32);
        ai += (int16_t)a; aq += (int16_t)(a >> 16);
        bi += (int16_t)b; bq += (int16_t)(b >> 16);
    }
    o[0] += ai * w; o[1] += aq * w;
    o[2] += bi * w; o[3] += bq * w;
}

static uint32_t dcs_pack(int32_t i, int32_t q)
{
    return ((uint32_t)(uint16_t)(i >> 10)) | ((uint32_t)(uint16_t)(q >> 10) << 16);
}

/* One more millisecond for the places being tried. x, y: the circle's centre and what the radio corrected behind the
 * last place, Q10; r2: 0.4 of the radius' square. */
static __attribute__((noinline)) void dcs_look(dcs_t *st, int32_t x, int32_t y, uint32_t r2)
{
    const uint32_t d = st->apart, nb = DCS_WIN / d, look = ++st->looked, last = look >= (d > 1u ? st->looks : 4u * DCS_LOOK);
    uint32_t best = 0u, least = 0xffffffffu;
    for (uint32_t i = 0u; i < DCS_TRY + nb - 1u; i++) {
        x += st->b[i][0] >> (i < nb ? 0u : 6u);
        y += st->b[i][1] >> (i < nb ? 0u : 6u);
    }
    for (uint32_t j = 0u; j < DCS_TRY; j++) {
        const int32_t *b = st->b[j], *e = st->b[j + nb], dx = x >> 10, dy = y >> 10;
        int32_t *t = st->t[j];
        t[0] += dx; t[1] += dy; t[2] += dx * dx + dy * dy;
        if (last) {
            const uint32_t v = (uint32_t)t[2] - ((uint32_t)(t[0] * t[0]) + (uint32_t)(t[1] * t[1])) / look;
            if (v < least) { least = v; best = j; }
        }
        x += e[0] - (e[0] >> 6) - b[0];
        y += e[1] - (e[1] >> 6) - b[1];
    }
    if (!last) return;
    st->looked = 0u;
    dcs_zero(st->t, sizeof(st->t));
    if (d == 1u) {                                                 /* found; the sum starts one sample early */
        st->apart = 0u;
        dcs_skip(st, DCS_SLOT - 1u - best);
        return;
    }
    least = (least << 8) / ((r2 >> 8) + 1u);
    if (least < st->spread) { st->spread = least; st->place = st->tried + best * d; }
    st->tried += DCS_TRY * d;
    dcs_skip(st, DCS_SLOT - DCS_TRY * d);
    if (st->tried >= DCS_SLOT) {
        st->apart = 1u;
        dcs_skip(st, DCS_SLOT + DCS_TRY / 2u - st->place);
    }
}

/* The next stretch of samples that has one DC per antenna: at most n (returned, a multiple of g; g = 4, 8, 12 or 16).
 * s: ring words, ws per 15.36 MSPS sample (4: two 30.72 MSPS samples), antenna A in the even ones. q10: running DC of
 * both antennas, ma: their envelopes, dc: what to subtract, packed int16 I | Q << 16. */
static __attribute__((noinline)) uint32_t dcs_next(dcs_t *st, const uint32_t *s, uint32_t ws, uint32_t ants, uint32_t n,
                                                   uint32_t g, int32_t *q10, uint32_t *ma, uint32_t *dc)
{
    const uint32_t apart = st->apart, gap = st->gap, wide = ws == 4u, best = st->ant, rest = apart && st->rest;
    const uint32_t w_end = rest ? 0u : DCS_WIN + apart * (DCS_TRY - 1u);
    const uint32_t r_end = rest ? 0u : DCS_WIN + DCS_RUN + apart * (DCS_TRY / 2u);
    const uint32_t win = st->pos < w_end, run = !win && st->pos < r_end;
    const uint32_t left = (win ? w_end : run ? r_end : DCS_SLOT) - st->pos, to = ((left + g - 1u) / g) * g;
    uint32_t known[2];
    for (uint32_t i = 0u; i < 2u; i++) known[i] = !apart && !gap && st->a[i].n >= DCS_USE;
    const uint32_t most = (run && (known[0] | known[1])) ? DCS_STEP : DCF_TAKE;
    if (n > most) n = most - most % g;
    if (n > to) n = to;
    for (uint32_t i = 0u; i < ants && (apart || !win); i++) {
        uint32_t cut = 0u;
        if (known[i]) continue;
        dc[i] = dcf_update(s + (i ? ws - 1u : 0u), ws, n, &st->a[i].f, &q10[2u * i], &q10[2u * i + 1u], &ma[i],
                           i ? 0 : &cut);
        if (cut) n = cut - cut % g;
    }
    const uint32_t end = n >= left, k = end ? left : n;
    int32_t v[4];
    dcs_zero(v, sizeof(v));
    /* Q10 of the mean over the window; what the radio adds up begins one sample (at 30.72 MSPS 1.5) before the raw
     * offset shows. While it corrects, every second sample will do: no carrier is 7 MHz off the centre. */
    const int32_t sc = wide ? 16 : 32;
    if (run) {
        dcs_sum(s, k >> 1, 2u * ws, 1, v);
    } else if (win && apart) {
        for (uint32_t i = 0u, m; i < k; i += m) {
            const uint32_t at = st->pos + i;
            int32_t *b = st->b[at / apart];
            m = apart - at % apart;
            if (m > k - i) m = k - i;
            dcs_zero(v, sizeof(v));
            if (apart > 1u) dcs_sum(s + i * ws, m, ws, 32, v);
            else dcs_sum(s + i * ws, ws >> 1, 2u, sc, v);
            b[0] += v[2u * best]; b[1] += v[2u * best + 1u];
        }
    } else {
        const uint32_t *e = s + n * ws, over = (n - k) * (ws >> 1);
        if (win) dcs_sum(s, k * (ws >> 1), 2u, sc, v);
        if (end) {
            dcs_sum(e - 2u * over - 2u, 1u + (win ? 0u : over), 2u, win ? -sc : sc, v);
            if (wide) dcs_sum(e - 2u * over - 4u, 1u, 2u, win ? -8 : 8, v);
        }
    }
    st->pos += n;
    if (st->pos >= DCS_SLOT) {
        st->pos -= DCS_SLOT;
        st->gap = 0u;
    }
    for (uint32_t i = 0u; i < ants; i++, q10 += 2) {
        dcs_ant_t *c = &st->a[i];
        int32_t x = v[2u * i], y = v[2u * i + 1u], p, q;
        if (win) {
            if (!apart) {
                dc[i] = known[i] ? dcs_pack(c->raw[0], c->raw[1]) : dcs_pack(q10[0], q10[1]);
                c->m[0] += x; c->m[1] += y;
            }
            if (!end) continue;
            if (!apart) {
                c->m[0] -= c->raw[0] - (c->raw[0] >> 5) + (wide ? c->raw[0] >> 7 : 0);
                c->m[1] -= c->raw[1] - (c->raw[1] >> 5) + (wide ? c->raw[1] >> 7 : 0);
                dcf_reset(&c->f);
                c->f.hot = DCF_HOT;
            }
            dcs_zero(c->l, sizeof(c->l) + 4u);
        } else if (run) {
            if (known[i]) dc[i] = dcs_pack(512 - c->m[0] - (x >> 1), 512 - c->m[1] - (y >> 1));   /* half way */
            c->m[0] += x;
            c->m[1] += y;
        } else {
            uint32_t dev = 0u;
            if (apart && (rest || i != best)) {
                if (end) c->m[0] = c->m[1] = 0;
                continue;
            }
            const int32_t cx = 512 - c->m[0], cy = 512 - c->m[1];
            const uint32_t nc = dcf_chords(s + i, ws, k, c->l, cx >> 10, cy >> 10, &dev);
            c->nl += nc;
            if (known[i]) {
                q10[0] = cx; q10[1] = cy;
                dc[i] = dcs_pack(cx, cy);
                ma[i] = (ma[i] * 7u + dev / (2u * nc + 2u)) >> 3;
            }
            if (!end) continue;
            const uint32_t r2 = ma[i] * ma[i];   /* 0.4 of the radius' square */
            const uint32_t ok = c->nl >= 64u && !gap && dcf_solve(c->l, &p, &q);
            if (apart) {
                if (ok) dcs_look(st, p * 1024 + c->m[0], q * 1024 + c->m[1], r2);
                c->m[0] = 0; c->m[1] = 0;
                continue;
            }
            if (ok) {
                /* where the centre was, against where the raw offset had it */
                const int32_t dx = p * 1024 + c->m[0], dy = q * 1024 + c->m[1];
                p = dx >> 10; q = dy >> 10;
                if ((uint32_t)(p * p) + (uint32_t)(q * q) > (r2 >> 5) + 4u) c->n = 0u;   /* a ninth of the radius */
                c->raw[0] += dx / (int32_t)(c->n + 1u);
                c->raw[1] += dy / (int32_t)(c->n + 1u);
                if (c->n < DCS_AVG) c->n++;
            }
            /* the next window's sum starts with the samples before it, less their offset */
            c->m[0] = x + (c->m[0] >> 5) - (wide ? c->m[0] >> 7 : 0);
            c->m[1] = y + (c->m[1] >> 5) - (wide ? c->m[1] >> 7 : 0);
        }
    }
    if (end && !win && !run) {
        if (!st->looked) st->ant = ants > 1u && ma[1] > ma[0];
        if (apart) {
            dcs_zero(st->b, sizeof(st->b));
            st->rest = !rest;
        }
        if (apart || gap) return n;
        if (st->a[best].n < DCS_USE) st->lost += 8u;
        else if (st->lost) st->lost--;
        else st->looks = 0u;
        if (st->lost > 8u * DCS_LOST) {
            st->lost = 0u;
            st->tried = 0u;
            st->spread = 0xffffffffu;
            st->apart = DCS_FAR;
            if (st->looks < 4u * DCS_LOOK) st->looks = st->looks ? 2u * st->looks : DCS_LOOK;
        }
    }
    return n;
}
/* DCF-END */

#endif /* S2_DCF_H */
