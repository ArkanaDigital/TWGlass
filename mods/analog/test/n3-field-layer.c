// SPDX-License-Identifier: AGPL-3.0-or-later
// An interlaced camera with the flight controller's text over it, through the N3's decoder and the
// presenter's field drawing. Nothing in the picture moves, so nothing may move on the screen. And a
// field drawn while it comes in is the one drawn when it is there.
#define _GNU_SOURCE
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../n3/analog-n3/sdr/cvbs/cvbs_int.h"
static void sv_log(const char *fmt, ...) { (void)fmt; }
#include "../n3/analog-n3/mods/mods/sdr-view/field_layer.h"

enum { SETTLED = 14, W = PIC_W, H = PIC_H, TEXT_LINE = 100 };

static cvbs_t d;
static uint8_t samples[1 << 23];     /* 32 fields of NTSC, 27 of PAL */
static sdr_shm3_t shm;

/* IRE at time `t` (us). Heights are lines since the vertical sync began, which is where the beam is:
 * whole numbers in one field, halves in the other. */
static double composite(int pal, double t)
{
    const double half = pal ? 32 : 1e6 / (30000 / 1001. * 525 * 2);
    const int in_field = pal ? 625 : 525, broad = pal ? 5 : 6;
    const long n = (long)(t / half);
    const int since = (int)(n % in_field), second = (int)(n & 1);
    const double us = t - n * half, x = us + second * half, height = (since - second) / 2.;
    if (since < broad) return us < half - 4.7 ? -40 : 0;
    if (since < 2 * broad || since >= in_field - broad) return us < 2.35 ? -40 : 0;
    if (x < 4.7) return -40;
    if (height < 20 || x < 10.5 || x > 61) return 0;
    /* The text's chip counts the lines since that sync, and there are no halves in its count. */
    const int line = (int)floor(height) - TEXT_LINE;
    if (line >= -1 && line <= 16 && x >= 20 && x < 34)
        return line >= 0 && line < 16 && x < 27 + line * 5 % 7 && fmod(x, .5) < .25 ? 120 : 0;
    return x > 40 ? 40 + 25 * tanh((height - 150) / 1.5) : 40;
}

/* Where the picture's columns [x0, x1) pass the middle between `from` and `to` first, from row y on */
static double edge(const uint8_t *px, int x0, int x1, int y, double from, double to)
{
    double last = from;
    for (; y < H; y++) {
        double sum = 0;
        for (int x = x0; x < x1; x++) sum += px[y * VP_PITCH(W) + x];
        sum /= x1 - x0;
        if ((sum - (from + to) / 2) * (to - from) > 0) return y - 1 + ((from + to) / 2 - last) / (sum - last);
        last = sum;
    }
    return -1;
}

static void still(int pal)
{
    double hold = 0;
    for (size_t i = 0; i < sizeof samples; i++) {
        hold += .7 * (1.225 * composite(pal, i / 15.36) - 34 - hold);   /* a receiver's bandwidth */
        samples[i] = (uint8_t)(int8_t)lrint(hold);
    }
    cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = pal ? CVBS_PAL : CVBS_NTSC, .ntsc_vsign = 1 });
    cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1 };
    static uint8_t whole[VP_PITCH(W) * H * 3 / 2];
    static __typeof__(g_fl) before;
    double picture[2] = { 0 }, text[2] = { 0 };
    int seen[2] = { 0 }, fields = 0;
    uint32_t gen = 0;
    memset(&g_fl, 0, sizeof g_fl);
    while ((v.wr = cvbs_need(&d)) <= sizeof samples) {
        cvbs_out_t out = { 0 };
        int rows, par;
        cvbs_step(&d, &v, &out);
        if (!out.field_done) continue;
        const uint32_t *fb = cvbs_field(&d, &rows, &par);
        const unsigned s = ++gen % SHM3_NSLOTS;
        assert(rows == (pal ? 288 : 240) || !fields);
        memcpy(shm.pixels[s], fb, (size_t)rows * CVBS_W * sizeof *fb);
        shm.slot[s] = (sdr_shm3_slot_t){ .gen = gen, .w = CVBS_W, .h = (unsigned)rows, .stride = CVBS_W, .frame_h = 2 * (unsigned)rows,
                                         .fmt = SHM3_FMT_FIELD | SHM3_FMT_CALM | (par ? SHM3_FMT_PARITY : 0) };
        before = g_fl;
        assert(fl_draw(&shm, s, gen, rows, 1) && g_fl.rows == H && g_fl.lines == rows);
        memcpy(whole, g_fl.b->px, sizeof whole);
        g_fl = before;
        memset(g_fl.b ? g_fl.b->px : g_vp.buf[0].px, 0, sizeof whole);
        for (int have = 1; have < rows + 37; have += 37) assert(fl_draw(&shm, s, gen, have < rows ? have : rows, 1));
        for (int y = 0; y < H * 3 / 2; y++) assert(!memcmp(g_fl.b->px + y * VP_PITCH(W), whole + y * VP_PITCH(W), W));
        if (++fields <= SETTLED) continue;
        /* the scene's step, and the text's upper end: strokes below their black edge */
        const double p = edge(whole, W * 3 / 4, W * 7 / 8, H / 4, 47, 157);
        const double black = edge(whole, W / 5, W * 3 / 10, H / 5, 90, 60), t = edge(whole, W / 5, W * 3 / 10, (int)black + 2, 20, 120);
        assert(p > 0 && black > 0 && t > 0);
        picture[par] += p;
        text[par] += t;
        seen[par]++;
    }
    assert(seen[0] >= 3 && seen[1] >= 3);
    const double moved = picture[0] / seen[0] - picture[1] / seen[1], shook = text[0] / seen[0] - text[1] / seen[1];
    printf("%s: the picture moves %.2f rows from field to field, the text %.2f\n", pal ? "PAL" : "NTSC", moved, shook);
    /* Half a field line is 2.25 rows in NTSC and 1.9 in PAL. */
    assert(fabs(moved) < .3 && fabs(shook) < .6);
}

/* The file is another program's: a row count that cannot be, and a field overwritten before it is drawn */
static void not_ours(void)
{
    memset(&g_fl, 0, sizeof g_fl);
    shm.slot[1] = (sdr_shm3_slot_t){ .gen = 7, .w = CVBS_W, .h = 240, .stride = CVBS_W, .frame_h = 480, .fmt = SHM3_FMT_FIELD };
    assert(fl_draw(&shm, 1, 7, INT_MIN, 1) && g_fl.lines == 240);
    assert(fl_show(&shm, 1, 5, 1) == 1);
    shm.slot[1].fmt = 0;
    assert(fl_show(&shm, 1, 7, 1) == -1);
}

static const uint8_t *no_mirror(void) { return NULL; }

int main(void)
{
    static int display;
    shm.flags = 1;              /* 4:3 */
    g_vp.disp = &display;
    g_vp.held = no_mirror;
    g_vp.w = W;
    g_vp.h = H;
    for (int i = 0; i < VP_BUFS; i++) assert((g_vp.buf[i].px = calloc(1, VP_PITCH(W) * H * 3 / 2)));
    still(0);
    still(1);
    not_ours();
    return 0;
}
