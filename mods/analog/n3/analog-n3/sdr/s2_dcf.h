/* s2_dcf.h - complex DC tracker by circle fit (ported from SkinyShark/djAI 73dd169), shared by the
 * M7 hook (s2_ap_hook.c, CP offload path) and its host check test_dcf.c. Freestanding: no libgcc calls. */
#ifndef S2_DCF_H
#define S2_DCF_H
#include <stdint.h>

/* DCF-BEGIN: complex DC (LO leakage) tracker by circle fit, ported from djAI (SkinyShark/djAI 73dd169),
 * generalised to a word stride (1-ant / dual MRC / dup2). Feeds the CP offload with one DC per segment.
 *
 * The receiver's DC offset is not constant: the radio firmware re-programs its DC compensation at every
 * 1 ms subframe (4 ms cycle), each time stepping the offset by up to a few hundred LSB, followed by
 * ~0.2 ms of settling. A mean of the samples cannot follow that (an FM carrier's mean is not the DC
 * unless the phase is spread evenly), and every residual acts as a carrier at the RX centre: a weave
 * pattern in the picture all the time and a dashed line plus a wavy band after each step.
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
/* N3 01.00.0900: each re-programming of the radio's DC compensation (every 0.5 ms in steady state) shows as a
 * pulse of 16..24 samples at ~1000 counts on both antennas at once, with the new offset behind it (ring
 * captures 2026-12-17). The pulse marks the step exactly, so the chunk is cut around it: the samples before
 * it keep the old DC and the fits behind it follow the settling. FM error over 10 captures, antenna A against
 * B: 6.65 codes rms before, 2.31 with it, 2.19 with a look-ahead DC. */
#define DCF_PULSE_X4  12u    /* a pulse sample is further than sqrt(X4 / 4) = 1.7 radii from the DC */
#define DCF_PULSE_LEN 60u    /* chunk that holds the pulse: it starts 16..34 samples in (lanes round the cut) */
#define DCF_PULSE_GAP 4096u  /* samples without a pulse search behind one: at most 2 more cuts per 8192 */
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
    uint32_t rp;                 /* last tracked radius^2: stays known across a step, for the pulse search */
    uint32_t pz, pq;             /* samples of a pulse still to come / samples until the next pulse search */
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

static uint32_t dcf_far(uint32_t w, int32_t cx, int32_t cy, uint32_t lim)
{
    int32_t di = (int16_t)(w & 0xffffu) - cx;
    int32_t dq = (int16_t)(w >> 16) - cy;
    return ((uint32_t)(di * di) + (uint32_t)(dq * dq) > lim) ? 1u : 0u;
}

/* A sample of a recalibration pulse: every 16th sample is looked at; further than `lim` from the DC, and so
 * are two of the samples 4 and 8 before and behind it (noise alone passes ~70 times a second). n_samps = none. */
static __attribute__((noinline)) uint32_t dcf_find_pulse(const uint32_t *src, uint32_t ws, uint32_t n_samps,
                                                         int32_t cx, int32_t cy, uint32_t lim)
{
    for (uint32_t k = 8u; k + 8u < n_samps; k += 16u) {
        if (!dcf_far(src[k * ws], cx, cy, lim)) continue;
        if (dcf_far(src[(k - 8u) * ws], cx, cy, lim) + dcf_far(src[(k - 4u) * ws], cx, cy, lim) +
            dcf_far(src[(k + 4u) * ws], cx, cy, lim) + dcf_far(src[(k + 8u) * ws], cx, cy, lim) >= 2u) return k;
    }
    return n_samps;
}

/* A chunk that is a recalibration pulse: the DC stays as it is and nothing of it enters a fit; the fits behind
 * it start afresh and are followed directly. Also for the other antenna of a chunk dcf_update marked (bit 0
 * of *o_cut): the pulse is on both at the same samples. */
static __attribute__((noinline)) uint32_t dcf_hold(dcf_t *st, const int32_t *dc_i_q10, const int32_t *dc_q_q10)
{
    st->l[0] = 0; st->l[1] = 0; st->l[2] = 0; st->l[3] = 0; st->l[4] = 0;
    st->sx = 0; st->sy = 0;
    st->have = 0u; st->n = 0u; st->nbad = 0u; st->carry = 0u; st->sp = 0u; st->ng = 0u;
    st->r2 = 0u;
    st->hot = DCF_HOT;
    return ((uint32_t)(uint16_t)(int16_t)(*dc_i_q10 >> 10)) | ((uint32_t)(uint16_t)(int16_t)(*dc_q_q10 >> 10) << 16);
}

/* Chord sums over all probes of a chunk, no radius gate (after a step or without a known radius) */
static __attribute__((noinline)) uint32_t dcf_fit_raw(const uint32_t *src, uint32_t ws, uint32_t n_samps,
                                                      int32_t *ocx, int32_t *ocy)
{
    int64_t l[5];
    l[0] = 0; l[1] = 0; l[2] = 0; l[3] = 0; l[4] = 0;
    int32_t px = 0, py = 0;
    uint32_t pp = 0u, n = 0u;
    const uint32_t pa = DCF_PA, pb = DCF_PB;      /* read once: DCF_PA may be a live setting */
    for (uint32_t k = 0u; k < n_samps; k += (k & 1u) ? pb : pa) {
        uint32_t w = src[k * ws];
        int32_t x = (int16_t)(w & 0xffffu), y = (int16_t)(w >> 16);
        uint32_t p = ((uint32_t)(x * x) + (uint32_t)(y * y)) >> 4;
        if (k) {
            int32_t dx = x - px, dy = y - py, dp = (int32_t)(p - pp);
            l[0] += (int64_t)dx * dx; l[1] += (int64_t)dx * dy; l[2] += (int64_t)dy * dy;
            l[3] += (int64_t)dx * dp; l[4] += (int64_t)dy * dp;
            n++;
        }
        px = x; py = y; pp = p;
    }
    return (n >= DCF_BLOCK) ? dcf_solve(l, ocx, ocy) : 0u;
}

/* Probes the chunk about to be demodulated (n_samps samples, ws words apart), updates the DC estimate
 * and the envelope mean_abs, returns the DC as packed int16 I | Q << 16.
 * *o_cut (optional): bits 3.. != 0 -> demodulate only this many samples (a multiple of 8) with the returned
 * DC, a DC step follows; bit 0 -> the chunk is a recalibration pulse: dcf_hold() for the other antenna. */
static __attribute__((noinline)) uint32_t dcf_update(
    const uint32_t *src, uint32_t ws, uint32_t n_samps, dcf_t *st,
    int32_t *io_dc_i_q10, int32_t *io_dc_q_q10, uint32_t *io_mean_abs, uint32_t *o_cut)
{
    int32_t dci = *io_dc_i_q10 >> 10, dcq = *io_dc_q_q10 >> 10;
    uint32_t k = st->carry, n = st->n, nbad = st->nbad, have = st->have, pp = st->pp;
    int32_t px = st->px, py = st->py, sx = st->sx, sy = st->sy;
    uint32_t es = st->es, en = st->en, sp = st->sp, ng = st->ng;
    uint32_t hot = st->hot, raw = st->raw, r2 = st->r2, tail = 0u, pre = 0u;
    if (o_cut && st->rp) {
        uint32_t c = st->pz;                               /* the rest of a pulse found in the chunk before */
        if (!c) {
            if (st->pq > n_samps) st->pq -= n_samps;
            else {
                st->pq = 0u;
                const uint32_t p = dcf_find_pulse(src, ws, n_samps, dci, dcq,
                                                  st->rp < 0x10000000u ? (st->rp * DCF_PULSE_X4) >> 2 : 0xffffffffu);
                if (p >= 80u && p < n_samps) {
                    n_samps = (p - 16u) & ~7u;             /* what is before it: as always, then cut */
                    st->pz = DCF_PULSE_LEN;
                    pre = 1u;
                } else if (p < n_samps) c = (p + 32u) & ~7u;
            }
        }
        if (c) {
            st->pz = (c > n_samps) ? c - n_samps : 0u;
            st->pq = DCF_PULSE_GAP;
            *o_cut = ((c < n_samps) ? c : 0u) | 1u;
            return dcf_hold(st, io_dc_i_q10, io_dc_q_q10);
        }
    }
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
            if (r2) st->rp = r2;
        }
        l0 = l1 = l2 = l3 = l4 = 0;
        n = 0u; nbad = 0u;
        sx = 0; sy = 0; sp = 0u; ng = 0u;
    }
    if (pre) {
        if (cut) st->pz = 0u;                             /* an earlier step: the pulse is found again behind it */
        else cut = n_samps;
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
/* DCF-END */

#endif /* S2_DCF_H */
