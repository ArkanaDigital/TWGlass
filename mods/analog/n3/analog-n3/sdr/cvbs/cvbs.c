/* cvbs.c - decoder state machine: acquire -> per-strip tracking (V at strip 0, H grid, levels, render,
 * conceal) -> field close (strip 3 or deadline) -> flywheel to the next field.
 * N3 V-sync flywheel & tuning: Copyright (C) 2026 TamairNV (GPL-3.0-or-later). */
#include "cvbs_int.h"
#include "cvbs_math.h"

#ifdef CVBS_PROF
double cvbs_prof[8];
#endif

_Static_assert(sizeof(cvbs_t) <= CVBS_STATE_BYTES, "raise CVBS_STATE_BYTES");

uint32_t cvbs_sizeof(void) { return (uint32_t)sizeof(cvbs_t); }

static void apply_cfg(cvbs_t *d, const cvbs_cfg_t *c)
{
    d->cfg = *c;
    if (!d->cfg.fs) d->cfg.fs = 15360000u;
    if (!d->cfg.ntsc_vsign) d->cfg.ntsc_vsign = 1;
    d->spu = (double)d->cfg.fs / 1e6;
}

static void drop_lines(cvbs_t *d)
{
    for (int i = 0; i < NAL; i++) { d->al[i].lam = INT64_MIN; d->al[i].ok = 0; d->lnz_lam[i] = INT64_MIN; }
}

void cvbs_reset(cvbs_t *d)
{
    d->have_grid = d->locked = 0;
    d->strip = d->weak = d->vs_done = d->adv_pending = d->pushed = 0;
    d->vs_prev_ok = 0;
    d->v_period = d->v_matches = d->v_miss = 0;
    d->yh_ok[0] = d->yh_ok[1] = 0;
    d->eh_n = d->eh_w = 0;
    d->need = 0;
    d->nz_n = 0;
    cvbs_unwrap_update(d, 0);
    drop_lines(d);
    for (int y = 0; y < CVBS_H_MAX; y++) d->row_ok[y] = d->held[y] = 0;
}

void cvbs_init(cvbs_t *d, const cvbs_cfg_t *cfg)
{
    m_zero(d, sizeof *d);
    for (int i = 0; i < NHIST; i++) d->hist[i] = d->fbuf[i];
    d->fb = d->fbuf[NHIST];
    apply_cfg(d, cfg);
    cvbs_set_std(d, cfg->std == CVBS_PAL ? &CVBS_STD_PAL_BG : &CVBS_STD_NTSC_M);
    d->st.std = 0;
    cvbs_line_init(d);
    cvbs_reset(d);
}

void cvbs_config(cvbs_t *d, const cvbs_cfg_t *cfg)
{
    int restart = cfg->fs != d->cfg.fs || cfg->std != d->cfg.std || cfg->invert != d->cfg.invert;
    if (cfg->no_tnr != d->cfg.no_tnr) d->yh_ok[0] = d->yh_ok[1] = 0;
    apply_cfg(d, cfg);
    if (!restart) return;
    if (cfg->std) cvbs_set_std(d, cfg->std == CVBS_PAL ? &CVBS_STD_PAL_BG : &CVBS_STD_NTSC_M);
    cvbs_line_init(d);
    cvbs_reset(d);
}

const cvbs_stats_t *cvbs_stats(const cvbs_t *d) { return &d->st; }

int cvbs_fill_byte(const cvbs_t *d)
{
    if (!d->st.std) return 0;
    int b = (int)m_round(d->blank);
    if (d->cfg.invert) b = -b;
    return (int)(uint8_t)(int8_t)clampi(b, -127, 126);   /* never a marker byte (0x7f / 0x80) */
}

/* ---------------------------------------------------------------- geometry */

static void strip_rows(const cvbs_t *d, int k, int *r0, int *r1)
{
    *r0 = k * d->rows / CVBS_STRIPS;
    *r1 = (k + 1) * d->rows / CVBS_STRIPS;
}

static int64_t row_lam(const cvbs_t *d, int r) { return d->lam0 + d->std->first_active + r; }

/* stream position after the last sample strip k needs (its last row + comb look-ahead, whole line + taps) */
static uint64_t strip_need(const cvbs_t *d, int k)
{
    int r0, r1;
    strip_rows(d, k, &r0, &r1);
    double t = cvbs_gt(d, row_lam(d, r1 - 1) + d->std->comb_d) + 1.03 * d->gb + 16.0;
    return t < 0.0 ? 0 : (uint64_t)t;
}

uint64_t cvbs_need(const cvbs_t *d)
{
    if (d->adv_pending) return 0;
    return d->have_grid ? strip_need(d, d->strip) : d->need;
}

void cvbs_grid_info(const cvbs_t *d, double o[6])
{
    o[0] = d->ga; o[1] = d->gb; o[2] = (double)d->gl; o[3] = (double)d->lam0; o[4] = d->strip; o[5] = d->par;
}

static void field_advance(cvbs_t *d)
{
    if (d->pushed) d->fb = d->spare;
    d->pushed = 0;
    d->lam0 += d->step[d->par];
    if (d->il_score >= 2) d->par ^= 1;
    d->strip = 0;
    d->vs_done = 0;
    for (int y = 0; y < d->rows; y++) d->row_ok[y] = 0;
}

static void close_field(cvbs_t *d, cvbs_out_t *o)
{
    int r0 = d->strip * d->rows / CVBS_STRIPS;
    if (r0 < d->rows) {
        cvbs_conceal(d, r0, d->rows);
        o->rows_from = r0;
        o->rows_to = d->rows;
    }
    cvbs_field_push(d);
    d->st.fields++;
    d->st.interlaced = d->il_score >= 2;
    d->st.parity = d->par;
    d->st.line_len = d->gb;
    d->st.sync_h = d->sync_h;
    d->st.blank = d->blank;
    if (d->clk_s) d->st.click_rate = 0.7f * d->st.click_rate + 0.3f * (float)d->clk_n / (float)d->clk_s;
    d->clk_n = d->clk_s = 0;
    o->field_done = 1;
    d->strip = CVBS_STRIPS;
    d->adv_pending = 1;              /* advance on the next call: the caller may still render this field */
}

void cvbs_close_field(cvbs_t *d, cvbs_out_t *o)
{
    m_zero(o, sizeof *o);
    o->locked = d->locked;
    if (!d->have_grid || d->adv_pending) return;
    close_field(d, o);
}

/* ---------------------------------------------------------------- one strip */

typedef struct { cvbs_t *d; const cvbs_view_t *v; int64_t lam_first; int r0; } strip_job_t;

static void load_slice(int i0, int i1, int sl, void *ctx)
{
    strip_job_t *j = (strip_job_t *)ctx;
    for (int i = i0; i < i1; i++) cvbs_line_load(j->d, j->v, j->lam_first + i, &j->d->scr[sl & (NSL - 1)]);
}

#define MEAS_MAX 128                 /* lines measured per strip (a strip + comb look-ahead + 10) */
typedef struct {
    cvbs_t *d; const cvbs_view_t *v; int64_t lo;
    double e[MEAS_MAX]; float tp[MEAS_MAX], bl[MEAS_MAX], nz[MEAS_MAX]; signed char st[MEAS_MAX];   /* -1 in a hole, 0, 1 found */
} meas_job_t;

/* A single bad porch can put every good level outside the middle half of the
 * min/max range. Trim by rank in the completed measurement buffer instead. */
static float strip_level(float *a, int n)
{
    for (int gap = n / 2; gap; gap /= 2) {
        for (int i = gap; i < n; i++) {
            const float v = a[i];
            int j = i;
            while (j >= gap && a[j - gap] > v) { a[j] = a[j - gap]; j -= gap; }
            a[j] = v;
        }
    }
    const int trim = n / 4;
    float sum = 0;
    for (int i = trim; i < n - trim; i++) sum += a[i];
    return sum / (float)(n - 2 * trim);
}

static void meas_slice(int i0, int i1, int sl, void *ctx)
{
    meas_job_t *j = (meas_job_t *)ctx;
    cvbs_t *d = j->d;
    for (int i = i0; i < i1; i++) {
        double pred = cvbs_gt(d, j->lo + i);
        if (cvbs_in_hole(j->v, pred - 2.0 * d->spu, pred + 10.0 * d->spu)) { j->st[i] = -1; j->nz[i] = -1.0f; continue; }
        j->st[i] = (signed char)cvbs_measure(d, j->v, pred, 1.2 * d->spu, &j->e[i], &j->tp[i], &j->bl[i], &j->nz[i],
                                             d->scr[sl & (NSL - 1)].raw);
    }
}

/* A short deep fade (multipath in flight: ~1-4 ms) turns a band of lines into FM snow at a strong average signal.
 * Such a line's sync tip is noisy too: hide it (held / interpolated like a hole) when the tip noise there or on the
 * next line (this line's end) is far above the link's typical noise and absolutely large. A uniformly weak link
 * raises the typical level, so it keeps its (noisy) picture instead of freezing. */
#ifndef NZ_ABS
#define NZ_ABS 0.30f     /* x sync height (lower-quartile scale; 0.2 hid 2.8 % of clean 15.36 CP rows) */
#endif
#ifndef NZ_REL
#define NZ_REL 4.0f      /* x typical */
#endif
static float line_nz(const cvbs_t *d, int64_t lam)
{
    const int s = (int)(lam & (NAL - 1));
    return d->lnz_lam[s] == lam ? d->lnz[s] : -1.0f;
}
static int noise_burst(const cvbs_t *d, int64_t lam)
{
    if (d->cfg.no_nzhide || d->nz_n < 100 || d->weak > 0) return 0;
    const float tip = line_nz(d, lam), next = line_nz(d, lam + 1);
    const float n = tip > next ? tip : next;
    const float thr_a = NZ_ABS * d->sync_h, thr_r = NZ_REL * d->nz_avg, thr = thr_a > thr_r ? thr_a : thr_r;
    if (n <= thr) return 0;
    /* An isolated fade needs both a noisy sync tip of its own and excess
     * FM clicks in the picture. Edges and a uniformly weak link can each
     * produce clicks. Keep the previous field's rate as a moving floor. */
    const cvbs_aline_t *a = &d->al[lam & (NAL - 1)];
    const int isolated = tip > thr && a->nclk > 0.02f * a->nin &&
                         a->nclk > NZ_REL * d->st.click_rate * a->nin;
    const int r = isolated || line_nz(d, lam - 1) > 0.5f * thr || line_nz(d, lam + 2) > 0.5f * thr;
#ifdef NZ_DEBUG
    if (r) fprintf(stderr, "nz lam %lld row %lld n %.3f n0 %.3f n1 %.3f avg %.3f sh %.2f\n", (long long)lam, (long long)(lam - d->lam0),
                   n, line_nz(d, lam), line_nz(d, lam + 1), d->nz_avg, d->sync_h);
#endif
    return r;
}

static void render_slice(int i0, int i1, int sl, void *ctx)
{
    strip_job_t *j = (strip_job_t *)ctx;
    cvbs_t *d = j->d;
    for (int i = i0; i < i1; i++) {
        int r = j->r0 + i;
        int64_t lam = row_lam(d, r);
        const cvbs_aline_t *a = &d->al[lam & (NAL - 1)];
        if (a->lam == lam && a->ok && (d->held[r] >= 2 || !noise_burst(d, lam))) {
            const int p = d->par & 1;
            cvbs_line_render(d, lam, &d->rowc[r], &d->scr[sl & (NSL - 1)], d->fb + r * CVBS_W,
                             d->cfg.no_tnr ? 0 : d->yh[p] + r * CVBS_W, d->yh_ok[p]);
            d->row_ok[r] = 1;
            d->held[r] = 0;
        } else {
            d->row_ok[r] = 0;
        }
    }
}

static void run_slices(cvbs_t *d, int n, cvbs_slice_fn fn, void *ctx)
{
    if (d->cfg.parfor && n >= 8) d->cfg.parfor(n, fn, ctx);
    else fn(0, n, 0, ctx);
}

static int acquire(cvbs_t *d, const cvbs_view_t *v)
{
    /* cvbs_acquire writes the grid (origin at line 0 of the NEW stretch), levels and standard before it can
     * still fail (no V-sync in the stretch). Re-locking from a lock (slip path) then kept the old field origin
     * lam0 with the new grid: the decoder asked for samples (time since the lock) ahead, e.g. "[desync] wanted
     * samples 33670 ms ahead" with gl 0 / lam0 530060 (2026-12-15), and every earlier 7..665 s desync. So a
     * failed attempt restores what it changed. */
    const int had = d->have_grid;
    const double ga = d->ga, gb = d->gb;
    const int64_t gl = d->gl, lam_meas = d->lam_meas;
    const int eh_n = d->eh_n, eh_w = d->eh_w;
    const float tip = d->tip, blank = d->blank, sync_h = d->sync_h;
    const cvbs_std_t *std = d->std;
    if (had) { m_copy(d->eh_lam_s, d->eh_lam, sizeof d->eh_lam); m_copy(d->eh_t_s, d->eh_t, sizeof d->eh_t); }
    if (!cvbs_acquire(d, v)) {
        if (had) {
            if (d->std != std) cvbs_set_std(d, std);
            d->ga = ga; d->gb = gb; d->gl = gl; d->lam_meas = lam_meas;
            d->eh_n = eh_n; d->eh_w = eh_w;
            m_copy(d->eh_lam, d->eh_lam_s, sizeof d->eh_lam); m_copy(d->eh_t, d->eh_t_s, sizeof d->eh_t);
            d->tip = tip; d->blank = blank; d->sync_h = sync_h;
        }
        cvbs_unwrap_update(d, had);
        return 0;
    }
    drop_lines(d);
    for (int y = 0; y < CVBS_H_MAX; y++) d->row_ok[y] = 0;
    d->vs_done = 1;                  /* acquisition just measured this field's V-sync */
    d->v_period = d->v_matches = d->v_miss = 0;
    d->adv_pending = d->pushed = 0;
    d->st.reacq++;
    cvbs_unwrap_update(d, 1);
    return 1;
}

/* Samples were lost, or the source changed: no V-sync at the expected place, and the last two fields have theirs at
 * another one. Moves the origin there. Without this a loss of whole lines, which leaves the line grid in place, kept
 * the picture at a wrong height for good (N3, a block lost between two epochs, 2026-12-25). */
static void vsync_moved(cvbs_t *d, const cvbs_view_t *v)
{
    const int fl = d->std->field_lines, bn = d->std->broad_n, jx = 2 * d->std->vs_line;
    int64_t nl, before;
    int np, p;
    if (d->weak || !cvbs_vsync(d, v, d->lam0, jx - 2 * fl, jx + d->rows, jx + d->rows, &nl, &np) ||
        !cvbs_vsync(d, v, nl - fl, jx - 4, jx + 3 + bn, jx - np, &before, &p)) return;
    while (nl - d->lam0 > fl / 2) nl -= fl;
    while (d->lam0 - nl > fl / 2) nl += fl;
    d->lam0 = nl;
    d->par = np;
    d->vs_prev_ok = d->v_matches = d->v_miss = 0;
    d->st.vsync_fix++;
}

/* V-sync of the field being built (its VBI precedes strip 0); corrects origin / parity, learns field steps.
 * Once two consecutive field intervals agree (v_matches >= 2), narrow the gate to +-1.5 lines (radius 3 half-lines)
 * and ignore half-line parity glitches so VBI noise bursts cannot roll the picture (OpenN3Display flywheel).
 * If V-sync is missed 12 fields in a row (camera reset / source swap), drop cadence lock to re-acquire cleanly. */
static void vsync_check(cvbs_t *d, const cvbs_view_t *v)
{
    const int jexp = 2 * d->std->vs_line - d->par, bn = d->std->broad_n;
    int64_t nl;
    int np;
    const int locked = d->v_matches >= 2;
    const int radius = locked ? 3 : 8;
    if (!cvbs_vsync(d, v, d->lam0, jexp - radius - 1, jexp + bn + radius, jexp, &nl, &np)) {
        d->vs_prev_ok = 0;
        if (locked) {
            if (++d->v_miss >= 12) { d->v_matches = 0; d->v_miss = 0; }
        } else {
            d->v_matches = 0;
        }
        vsync_moved(d, v);
        return;
    }
    d->v_miss = 0;
    if (locked) {
        if (np != d->par) return;    /* reject half-line parity flips when cadence is locked */
        if (nl != d->lam0) d->st.vsync_fix++;
        d->lam0 = nl;
        return;
    }
    if (d->vs_prev_ok && (nl - d->lam0 > 2 || d->lam0 - nl > 2)) {
        d->vs_prev_ok = d->v_matches = 0;
        return;
    }
    if (nl != d->lam0 || np != d->par) d->st.vsync_fix++;
    if (d->vs_prev_ok) {
        int stp = (int)(nl - d->vs_prev_lam0), fl = d->std->field_lines;
        int half = 2 * stp + d->vs_prev_par - np;
        if (half >= 2 * fl - 2 && half <= 2 * fl + 4) {
            d->v_matches = (half == d->v_period) ? (d->v_matches < 2 ? d->v_matches + 1 : 2) : 1;
            d->v_period = half;
        } else {
            d->v_matches = 0;
        }
        if (stp >= fl - 1 && stp <= fl + 2) {
            d->step[d->vs_prev_par] = stp;
            d->il_score = np != d->vs_prev_par ? (d->il_score + 2 > 8 ? 8 : d->il_score + 2)
                                               : (d->il_score > 0 ? d->il_score - 1 : 0);
            if (d->il_score < 2) d->step[np] = stp;
        }
    }
    d->lam0 = nl;
    d->par = np;
    d->vs_prev_ok = 1;
    d->vs_prev_lam0 = nl;
    d->vs_prev_par = np;
}

void cvbs_step(cvbs_t *d, const cvbs_view_t *v, cvbs_out_t *o)
{
    m_zero(o, sizeof *o);
    if (d->adv_pending) { field_advance(d); d->adv_pending = 0; }
    if (!d->have_grid) {
        if (v->wr < d->need) return;
        if (!acquire(d, v)) {
            o->err = d->st.std ? CVBS_E_NOVSYNC : CVBS_E_NOSIG;
            d->need = v->wr + (uint64_t)(0.016 * d->cfg.fs);   /* no signal: a try costs ~4-7 ms on the A55 */
            return;
        }
    }
    const cvbs_std_t *S = d->std;
    const int cd = S->comb_d;

    /* more than one whole field behind (start-up, stall): skip to the newest field that is not yet complete */
    if (d->strip == 0) {
        for (int g = 0; g < 8; g++) {
            int64_t nl = d->lam0 + d->step[d->par];
            if (cvbs_gt(d, nl + S->first_active + d->rows - 1 + cd) + 1.03 * d->gb > (double)v->wr) break;
            field_advance(d);
            d->st.late++;
        }
        /* Do not mark a VBI missing while strip 0 samples are still in flight. */
        if (v->wr < strip_need(d, 0)) return;
        if (!d->vs_done) {
            PROF_T(tv);
            vsync_check(d, v);
            PROF_ADD(0, tv);
            d->vs_done = 1;
        }
    }
    const int k = d->strip;
    int r0, r1;
    strip_rows(d, k, &r0, &r1);
    if (v->wr < strip_need(d, k)) return;
    double first = cvbs_gt(d, row_lam(d, r0) - cd - 1);
    if (first < (double)v->floor || (double)v->wr - first > 0.9 * (double)v->mask) {
        cvbs_reset(d);
        o->err = CVBS_E_LATE;
        d->st.late++;
        d->need = v->wr;
        return;
    }

    /* H edges of the strip's lines -> grid; levels */
    int64_t lo = row_lam(d, r0) - (k == 0 ? 10 : 1), hi = row_lam(d, r1 - 1) + cd;
    if (lo < d->lam_meas) lo = d->lam_meas;
    int tried = 0, found = 0;
    PROF_T(tm);
    if (hi - lo + 1 > MEAS_MAX) lo = hi + 1 - MEAS_MAX;
    meas_job_t mj;                                       /* no initializer: the daemon has no memset */
    mj.d = d; mj.v = v; mj.lo = lo;
    run_slices(d, (int)(hi - lo + 1), meas_slice, &mj);    /* measure in parallel, feed the grid in order */
    for (int64_t lam = lo; lam <= hi; lam++) {
        const int i = (int)(lam - lo);
        if (mj.nz[i] >= 0.0f) {
            d->lnz[lam & (NAL - 1)] = mj.nz[i];
            d->lnz_lam[lam & (NAL - 1)] = lam;
            const float cap = d->nz_n ? 2.0f * d->nz_avg : mj.nz[i];
            if (d->nz_n < 100) d->nz_n++;
            d->nz_avg += ((mj.nz[i] < cap ? mj.nz[i] : cap) - d->nz_avg) / (float)d->nz_n;   /* mean, then EMA 1 % */
        }
        if (mj.st[i] < 0) continue;
        tried++;
        if (!mj.st[i]) continue;
        cvbs_grid_add(d, lam, mj.e[i]);
        mj.tp[found] = mj.tp[i];
        mj.bl[found] = mj.bl[i];
        found++;
    }
    if (hi + 1 > d->lam_meas) d->lam_meas = hi + 1;
    PROF_ADD(1, tm);
    PROF_T(tf);
    if (found >= 3) cvbs_grid_fit(d);
    PROF_ADD(2, tf);
    if (found >= 8) {
        const float mt = strip_level(mj.tp, found), mb = strip_level(mj.bl, found);
        d->tip = 0.8f * d->tip + 0.2f * mt;
        d->blank = 0.8f * d->blank + 0.2f * mb;
        d->sync_h = d->blank - d->tip;
        /* The sync height is set by the transmitter's FM deviation, not the scene: learn it over ~4 s of clean
         * strips and keep the fast estimate within +-10 % of it, so a few noisy strips in a fade cannot shrink
         * the white span (blown highlights) or grow it (dull picture). As the G3 decoder's sync_h_long. */
        if (found * 10 >= tried * 9) {
            const float sh = mb - mt;
            if (sh > 0.0f) {
                if (d->sh_long_n < 1024) d->sh_long_n++;
                d->sh_long += (sh - d->sh_long) / (float)d->sh_long_n;
            }
        }
        if (d->sh_long_n >= 128) {
            const float lo = 0.9f * d->sh_long, hi = 1.1f * d->sh_long;
            const float sh = d->sync_h < lo ? lo : d->sync_h > hi ? hi : d->sync_h;
            if (sh != d->sync_h) { d->tip = d->blank - sh; d->sync_h = sh; }
        }
        cvbs_unwrap_update(d, 1);
    }
    o->err = CVBS_OK;
    if (tried >= 8) {
        if (found * 10 < tried * 4) {
            d->weak++; o->err = CVBS_E_WEAK; d->st.weak++;
#ifdef SLIP_DEBUG
            {   int nh = 0; for (int64_t lam = lo; lam <= hi; lam++) nh += mj.st[lam - lo] < 0;
                float nzm = 0; int nzc = 0; for (int64_t lam = lo; lam <= hi; lam++) if (mj.nz[lam - lo] >= 0) { nzm += mj.nz[lam - lo]; nzc++; }
                printf("WEAK strip %d lam %lld..%lld pos %.0f tried %d found %d holes %d weak %d nz %.1f (avg %.1f) tip %.1f blank %.1f gb %.3f\n",
                        k, (long long)lo, (long long)hi, cvbs_gt(d, lo), tried, found, nh, d->weak, nzc ? nzm / nzc : -1, d->nz_avg, d->tip, d->blank, d->gb); }
#endif
        }
        else d->weak = 0;
        d->locked = d->weak == 0;
    } else if (tried < (r1 - r0) / 3) {
        o->err = CVBS_E_HOLE;
    }
    if (d->weak >= 2 && (k == 0 || d->weak == 2)) {  /* slip or new signal: re-lock (at most once a field) */
        if (acquire(d, v)) { d->st.slips++; o->err = CVBS_E_SLIP; o->locked = 1; return; }
    }

    /* render: load the strip's lines (parallel), burst PLL per row (sequential), rows (parallel) */
    strip_job_t job = { d, v, row_lam(d, r0) - cd, r0 };
    PROF_T(tl);
    cvbs_line_grid(d);
    run_slices(d, (r1 - r0) + 2 * cd, load_slice, &job);
    PROF_ADD(3, tl);
    PROF_T(tr);
    for (int r = r0; r < r1; r++) {
        int64_t lam = row_lam(d, r);
        const cvbs_aline_t *a = &d->al[lam & (NAL - 1)];
        if (a->lam == lam && a->ok) { d->clk_n += (uint32_t)a->nclk; d->clk_s += (uint32_t)a->nin; }
        cvbs_line_chroma_ref(d, lam, &d->rowc[r]);
    }
    run_slices(d, r1 - r0, render_slice, &job);
    PROF_ADD(4, tr);
    PROF_T(tc);
    cvbs_conceal(d, r0, r1);
    PROF_ADD(5, tc);
    o->rows_from = r0;
    o->rows_to = r1;
    o->locked = d->locked;
    d->st.strips++;
    d->strip = k + 1;
    if (d->strip == CVBS_STRIPS) close_field(d, o), o->rows_from = r0;
}

/* The FM stream is int8 = +-pi per sample, and the VTX's sync tip sits ~45 codes above -128 while 100 IRE white is
 * only ~37 below +127 (N3 bench 2026-12-15: tip -83, blank -34, white +90). A bright camera (ceiling lights, white
 * floor) goes past +127 and wraps to the bottom: those areas broke into zigzag garbage (flight DVR). Nothing real
 * lies far below the sync tip, so while locked, picture samples there that touch bright picture are read as wrapped
 * whites (+256, unwrap_in in cvbs_line.c): ~155 IRE of headroom (test_cvbs bright: garbage 80 % -> 0..4 %).
 * Unlocked, and for sync / V-sync, the raw values are used. */
#ifndef UW_K
#define UW_K 0.25f     /* unwrap below tip - UW_K x sync height (at least UW_MIN codes); test_cvbs bright: 0.45 left 15-22 % garbage at 125-155 IRE, 0.25 none */
#endif
#ifndef UW_MIN
#define UW_MIN 10.0f
#endif
void cvbs_unwrap_update(cvbs_t *d, int on)
{
    float thr = -1000.0f;
    if (on && d->sync_h > 4.0f) {
        const float m = UW_K * d->sync_h > UW_MIN ? UW_K * d->sync_h : UW_MIN;
        thr = d->tip - m;
    }
    d->uw_thr = thr;
}

void cvbs_set_nzhide(cvbs_t *d, int on) { d->cfg.no_nzhide = on ? 0 : 1; }

void cvbs_set_sharp(cvbs_t *d, int pct)
{
    d->cfg.sharp_pct = pct < 0 ? 0 : pct > 200 ? 200 : pct;
}
