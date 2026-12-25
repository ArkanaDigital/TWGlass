// SPDX-License-Identifier: AGPL-3.0-or-later
#include "film_picture.h"

#include <math.h>
#include <string.h>
#if defined __ARM_NEON && !defined FILM_PLAIN_C
#include <arm_neon.h>
#define NEON
#endif

#define GROUP 16
#define GROUPS (PANEL_W / GROUP)
#define LOAD 32                     /* bytes a group's four taps come from */

/* Cubic interpolation (Catmull-Rom) in 1/128. The outer two weights are never positive: kept as what is taken off, all
 * of it stays within 16 bits. */
typedef struct { uint8_t w[4]; } taps;

/* one direction of one plane: where each of its output pixels or rows comes from */
typedef struct {
    int same;                       /* one for one */
    _Alignas(GROUP) uint8_t at[4][GROUPS][GROUP], w[4][GROUPS][GROUP];
    int16_t base[GROUPS];
} across;
typedef struct { int same; int16_t row[PANEL_H]; taps t[PANEL_H]; } down;

static struct {
    int x, y, w, h;                 /* on the panel, even */
    double left, top, wide, high;   /* of the picture, the part that is shown */
    int in_w, in_h;
    across a[2];                    /* luma, chroma */
    down d[2];
} fit;

static uint8_t line[2][4][PANEL_W]; /* rows already brought to the width, and which they are */
static int is[2][4];

static taps cubic(double t) {
    const double w[4] = { .5 * t * (1 - t) * (1 - t), 1 - 2.5 * t * t + 1.5 * t * t * t, .5 * t * (1 + 4 * t - 3 * t * t), .5 * t * t * (1 - t) };
    taps k;
    for (int i = 0; i < 4; i++) k.w[i] = (uint8_t)lround(w[i] * 128);
    const int off = 128 - (k.w[1] + k.w[2] - k.w[0] - k.w[3]);     /* what is even has to stay so */
    k.w[t < .5 ? 1 : 2] = (uint8_t)(k.w[t < .5 ? 1 : 2] + off);
    return k;
}

static int within(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }

/* `out` pixels of `step` bytes each from `wide` of the `in` ones, the first `left` of them passed over */
static void build_across(across *a, int out, double left, double wide, int in, int step) {
    a->same = wide == out && left == 0;
    for (int i = 0; i < out * step; i++) {
        const double x = left + (i / step + .5) * wide / out - .5;
        const int x0 = (int)floor(x), g = i / GROUP, k = i % GROUP;
        const taps t = cubic(x - x0);
        if (!k) a->base[g] = (int16_t)(step * within(x0 - 1, in - LOAD / step + 1));
        for (int j = 0; j < 4; j++) {
            a->at[j][g][k] = (uint8_t)(step * within(x0 - 1 + j, in) + i % step - a->base[g]);
            a->w[j][g][k] = t.w[j];
        }
    }
}

static void build_down(down *d, int out, double top, double high) {
    d->same = high == out && top == 0;
    for (int i = 0; i < out; i++) {
        const double y = top + (i + .5) * high / out - .5;
        d->row[i] = (int16_t)floor(y);
        d->t[i] = cubic(y - floor(y));
    }
}

void film_picture_fit(int w, int h, int shape_w, int shape_h, int how) {
    const double fx = (double)PANEL_W / shape_w, fy = (double)PANEL_H / shape_h, f = how == FILM_WHOLE ? fmin(fx, fy) : fmax(fx, fy);
    double out_w = PANEL_W, out_h = PANEL_H;
    fit.wide = w;
    fit.high = h;
    if (how == FILM_WHOLE) {
        out_w = fmin(PANEL_W, fmax(2 * GROUP, 2 * round(shape_w * f / 2)));
        out_h = fmin(PANEL_H, fmax(2, 2 * round(shape_h * f / 2)));
        /* a shape that is the picture's own but for its rounding: one for one, not a blur */
        if (fabs(out_w - w) <= 2 && fabs(out_h - h) <= 2 && w <= PANEL_W && h <= PANEL_H) { out_w = w & ~1; out_h = h & ~1; fit.wide = out_w; fit.high = out_h; }
    } else if (how == FILM_WIDE) {
        fit.wide = w * PANEL_W / (shape_w * f);
        fit.high = h * PANEL_H / (shape_h * f);
    }
    fit.in_w = w;
    fit.in_h = h;
    fit.left = (w - fit.wide) / 2;
    fit.top = (h - fit.high) / 2;
    if (how == FILM_WHOLE) fit.left = fit.top = 0;
    fit.w = (int)out_w;
    fit.h = (int)out_h;
    fit.x = (PANEL_W - fit.w) / 4 * 2;
    fit.y = (PANEL_H - fit.h) / 4 * 2;
    for (int c = 0; c < 2; c++) {
        build_across(&fit.a[c], fit.w >> c, fit.left / (1 + c), fit.wide / (1 + c), w >> c, 1 + c);
        build_down(&fit.d[c], fit.h >> c, fit.top / (1 + c), fit.high / (1 + c));
    }
}

static uint8_t tap4(int a, int b, int c, int d, const uint8_t *w) {
    const int v = (b * w[1] + c * w[2] - a * w[0] - d * w[3] + 64) >> 7;
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

#ifdef NEON
static inline uint8x16_t filter16(uint8x16_t a, uint8x16_t b, uint8x16_t c, uint8x16_t d, const uint8x16_t w[4]) {
    uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(b), vget_low_u8(w[1])), vget_low_u8(c), vget_low_u8(w[2]));
    uint16x8_t hi = vmlal_high_u8(vmull_high_u8(b, w[1]), c, w[2]);
    lo = vqsubq_u16(lo, vmlal_u8(vmull_u8(vget_low_u8(a), vget_low_u8(w[0])), vget_low_u8(d), vget_low_u8(w[3])));
    hi = vqsubq_u16(hi, vmlal_high_u8(vmull_high_u8(a, w[0]), d, w[3]));
    return vqrshrn_high_n_u16(vqrshrn_n_u16(lo, 7), hi, 7);
}
#endif

/* n bytes of a row at the panel's width */
static void go_across(const across *a, const uint8_t *in, uint8_t *out, int n) {
    for (int g = 0; g * GROUP < n; g++) {
        const uint8_t *from = in + a->base[g];
#ifdef NEON
        const uint8x16x2_t v = { { vld1q_u8(from), vld1q_u8(from + 16) } };
        const uint8x16_t w[4] = { vld1q_u8(a->w[0][g]), vld1q_u8(a->w[1][g]), vld1q_u8(a->w[2][g]), vld1q_u8(a->w[3][g]) };
        vst1q_u8(out + g * GROUP, filter16(vqtbl2q_u8(v, vld1q_u8(a->at[0][g])), vqtbl2q_u8(v, vld1q_u8(a->at[1][g])),
                                           vqtbl2q_u8(v, vld1q_u8(a->at[2][g])), vqtbl2q_u8(v, vld1q_u8(a->at[3][g])), w));
#else
        for (int k = 0; k < GROUP; k++) {
            const uint8_t w[4] = { a->w[0][g][k], a->w[1][g][k], a->w[2][g][k], a->w[3][g][k] };
            out[g * GROUP + k] = tap4(from[a->at[0][g][k]], from[a->at[1][g][k]], from[a->at[2][g][k]], from[a->at[3][g][k]], w);
        }
#endif
    }
}

static void go_down(const uint8_t *const r[4], taps t, uint8_t *out, int n) {
    int x = 0;
#ifdef NEON
    const uint8x16_t w[4] = { vdupq_n_u8(t.w[0]), vdupq_n_u8(t.w[1]), vdupq_n_u8(t.w[2]), vdupq_n_u8(t.w[3]) };
    for (; x + GROUP <= n; x += GROUP) vst1q_u8(out + x, filter16(vld1q_u8(r[0] + x), vld1q_u8(r[1] + x), vld1q_u8(r[2] + x), vld1q_u8(r[3] + x), w));
#endif
    for (; x < n; x++) out[x] = tap4(r[0][x], r[1][x], r[2][x], r[3][x], t.w);
}

/* a row of the picture at the panel's width: itself, or one of the last four that were made */
static const uint8_t *row_of(const uint8_t *plane, int stride, int c, int y) {
    const uint8_t *in = plane + (size_t)y * (size_t)stride;
    if (fit.a[c].same) return in;
    uint8_t *out = line[c][y & 3];
    if (is[c][y & 3] != y) {
        go_across(&fit.a[c], in, out, fit.w);
        is[c][y & 3] = y;
    }
    return out;
}

static void one_row(const uint8_t *plane, int stride, int c, int y, uint8_t *out) {
    const down *d = &fit.d[c];
    const int high = fit.in_h >> c;
    if (d->same) { memcpy(out, row_of(plane, stride, c, y), (size_t)fit.w); return; }
    const uint8_t *r[4];
    for (int j = 0; j < 4; j++) r[j] = row_of(plane, stride, c, within(d->row[y] - 1 + j, high));
    go_down(r, d->t[y], out, fit.w);
}

static void rows(const uint8_t *plane, int in_stride, int c, int from, int n, uint8_t *out, int stride) {
    static const uint8_t black[2] = { 16, 128 };
    const size_t before = (size_t)fit.x, after = (size_t)(PANEL_W - fit.x - fit.w);
    for (int y = from - (fit.y >> c); n--; y++, out += stride) {
        if (!plane || y < 0 || y >= fit.h >> c) { memset(out, black[c], PANEL_W); continue; }
        if (before) memset(out, black[c], before);
        one_row(plane, in_stride, c, y, out + fit.x);
        if (after) memset(out + PANEL_W - after, black[c], after);
    }
}

void film_picture_rows(const film_picture *p, int from, int n, uint8_t *luma, uint8_t *chroma, int stride) {
    if (!from) memset(is, -1, sizeof is);
    if (p && (p->w != fit.in_w || p->h != fit.in_h)) p = NULL;
    rows(p ? p->luma : NULL, p ? p->stride : 0, 0, from, n, luma, stride);
    rows(p ? p->chroma : NULL, p ? p->stride : 0, 1, from / 2, n / 2, chroma, stride);
}
