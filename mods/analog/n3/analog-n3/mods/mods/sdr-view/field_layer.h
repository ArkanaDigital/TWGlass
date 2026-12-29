/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Analog fields on the display's video layer, enlarged by the Goggles 3 viewer's scaler
 * (mods/analog/view/picture.c, AGPL-3.0-or-later). Rows are drawn while the rest of the field
 * is still being decoded, and the display gets every picture in one piece.
 */
#ifndef FIELD_LAYER_H
#define FIELD_LAYER_H

#include "sdr_shm3.h"
#include "video_plane.h"
#include "view/picture.h"

static struct {
    field_t f;
    calm_t calm;
    scaler_t scaler;
    unsigned slot;
    uint32_t gen;               /* 0: none begun */
    int w, h;                   /* the picture's size */
    int lines, rows;            /* of the field taken, of the picture drawn */
    vp_buf_t *b;
    unsigned closed;            /* g_vp.closed when `b` was got */
} g_fl;

/* 1 if slot `s` holds a field for here, and then the picture's size */
static int fl_size(const sdr_shm3_t *m, unsigned s, int *w, int *h)
{
    const sdr_shm3_slot_t *sl = &m->slot[s];
    const unsigned lines = sl->h;
    if ((sl->fmt & (SHM3_FMT_FIELD | SHM3_FMT_UI | SHM3_FMT_NEAREST | SHM3_FMT_NV12)) != SHM3_FMT_FIELD ||
        sl->w != FIELD_W || sl->stride != FIELD_W || lines < 2 || lines > FIELD_H) return 0;
    const int is_4_3 = m->flags & 1u;
    const int twice = is_4_3 && m->scaler_mode == SHM3_SCALER_NATIVE2X && lines >= 220 && lines <= 270;
    *w = twice ? PIC_2X_W : is_4_3 ? PIC_W : PIC_WIDE;
    *h = twice ? PIC_2X_H : PIC_H;
    return 1;
}

/* Draws what the first `have` rows of slot `s` allow. 0: no field for here, or overwritten meanwhile. */
static int fl_draw(const sdr_shm3_t *m, unsigned s, uint32_t gen, int have, uint64_t now_us)
{
    const sdr_shm3_slot_t *sl = &m->slot[s];
    const unsigned fmt = sl->fmt;
    const int h = (int)sl->h;
    const uint32_t *px = m->pixels[s];
    field_t *f = &g_fl.f;
    int w = 0, out_h = 0;
    const int ok = fl_size(m, s, &w, &out_h);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (!ok || !gen || __atomic_load_n(&sl->gen, __ATOMIC_RELAXED) != gen) return 0;
    if (gen != g_fl.gen || s != g_fl.slot || w != g_fl.w || out_h != g_fl.h) {
        if (w != g_fl.w || out_h != g_fl.h) picture_init(w, out_h);
        g_fl.w = w;
        g_fl.h = out_h;
        g_fl.slot = s;
        g_fl.gen = gen;
        g_fl.lines = g_fl.rows = 0;
        g_fl.b = NULL;
        /* `parity` says that the vertical sync began in the middle of a line, `lower` (parity_next)
         * that it began with one. The decoder starts such a field one line earlier. */
        f->lower = !(fmt & SHM3_FMT_PARITY);
        f->h = h;
        g_calm = !!(fmt & SHM3_FMT_CALM);
        picture_begin(&g_fl.scaler, f);
    }
    if (g_fl.closed != g_vp.closed) g_fl.b = NULL;
    const int end = (unsigned)have >= (unsigned)h ? h : have - f->lower, stride = VP_PITCH(w);
    do {
        const int l = g_fl.lines, e = l + 8 < end ? l + 8 : end;    /* as many as stay in the cache */
        if (e > l) {
            field_lines_from_argb(f, px + (f->lower ? FIELD_W : 0), l, e == h && f->lower ? h - 1 : e);
            if (e == h && f->lower) field_lines_from_argb(f, px, h - 1, h);
            field_calm(&g_fl.calm, f, l, e);
            picture_across(&g_fl.scaler, f, l, e);
            g_fl.lines = e;
        }
        if (!g_fl.b) {
            g_fl.b = vp_get(w, out_h, now_us);
            g_fl.closed = g_vp.closed;
            g_fl.rows = 0;
        }
        const int rows = picture_ready(&g_fl.scaler, f, g_fl.rows, g_fl.lines);
        if (g_fl.b && rows > g_fl.rows) {
            picture_down(&g_fl.scaler, f, g_fl.b->px, g_fl.b->px + (size_t)stride * (size_t)out_h, stride, g_fl.rows, rows);
            g_fl.rows = rows;
        }
    } while (g_fl.lines < end);
    return 1;
}

/* A new camera field with less than a strip to the next estimated display cycle goes
 * ahead of input and file polling. Do not extrapolate when a display stops returning buffers. */
static int fl_due(const sdr_shm3_t *m, unsigned last, uint64_t now_us, uint64_t next_us)
{
    if (next_us <= now_us || __atomic_load_n(&m->commit_seq, __ATOMIC_ACQUIRE) == last ||
        m->source != SHM3_SOURCE_ANALOG || m->mode != 1 || !(m->flags & 8u)) return 0;
    const unsigned s = __atomic_load_n(&m->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
    const sdr_shm3_slot_t *sl = &m->slot[s];
    const unsigned strip_us = (m->flags & 4u) ? 1001000 / (60 * 4) : 1000000 / (50 * 4);
    return (sl->fmt & SHM3_FMT_FIELD) && now_us - sl->ts_us <= strip_us && next_us - now_us <= strip_us;
}

/* The rows there are of the field being decoded */
static void fl_stage(const sdr_shm3_t *m, uint64_t now_us)
{
    const unsigned s = __atomic_load_n(&m->build_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
    if (s == __atomic_load_n(&m->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS) return;
    const uint32_t gen = __atomic_load_n(&m->slot[s].gen, __ATOMIC_ACQUIRE);
    const int have = (int)__atomic_load_n(&m->slot[s].rows_ready, __ATOMIC_ACQUIRE);
    if (have > 0) fl_draw(m, s, gen, have, now_us);
}

/* Slot `s` as published with `gen`. 0: handed to the display. 1: not this one, the layer stays.
 * -1: no field for here, or no layer. */
static int fl_show(const sdr_shm3_t *m, unsigned s, uint32_t gen, uint64_t now_us)
{
    if (!g_vp.disp && now_us < g_vp.retry_us) return -1;
    if (!fl_draw(m, s, gen, FIELD_H, now_us)) {
        if (__atomic_load_n(&m->slot[s].gen, __ATOMIC_ACQUIRE) == gen) return -1;
        g_vp.skipped++;     /* overwritten before it was drawn: the next one is there already */
        return 1;
    }
    vp_buf_t *b = g_fl.b;
    g_fl.gen = 0;
    if (!b) return g_vp.disp ? vp_miss() : -1;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&m->slot[s].gen, __ATOMIC_RELAXED) != gen) {
        g_vp.skipped++;
        return 1;
    }
    return vp_push(b, now_us, 1);
}

#endif
