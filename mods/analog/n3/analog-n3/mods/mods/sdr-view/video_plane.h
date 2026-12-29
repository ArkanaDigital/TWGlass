/*
 * The picture on the display's video layer. That one lies below DJI's UI layer, which the
 * presenter keeps clear meanwhile. Painting the UI layer itself took an N3 15 ms of processor
 * time for each picture, and what moved was cut into slices (docs/safety.md, 2026-12-25).
 *
 * License: GPL-3.0-or-later. Frame and blend layout: OpenN3Display n3_analog_disp.c (MIT),
 * Copyright (c) 2026 OpenN3Display Contributors, as in mods/analog/n3/panel.c.
 */
#ifndef SV_VIDEO_PLANE_H
#define SV_VIDEO_PLANE_H
#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "sdr_shm3.h"

#define VP_PITCH(w) (((w) + 255) & ~255)
enum {
    /* HDZero, as decoded and as shown */
    VP_SRC_W = 720, VP_SRC_H = 536, VP_W = 2 * VP_SRC_W, VP_H = 2 * VP_SRC_H,
    VP_STRIDE = VP_PITCH(VP_W), VP_LUMA = VP_STRIDE * VP_H,
    VP_BUFS = 5, VP_PLANE = 4, VP_NV12 = 2,
    VP_RETRY_US = 1000000,  /* DJI's live view keeps the layer for some seconds after a link */
    VP_MISSES = 60          /* pictures without a free buffer: the display gives none back */
};

typedef struct {
    uint8_t enable, global, pre, pad;
    uint32_t alpha, order, pos;
    int32_t x, y;
} vp_blend_t;
typedef struct {
    uint8_t reserved[0x20];
    void *mem;
    uint32_t format, pad[3], width, height, stride, pad2[2], y_rows, y_bytes;
    uint32_t pad3[2], uv_stride, uv_offset, pad4, uv_rows, uv_bytes, pad5[16], planes;
    uint8_t tail[0x330 - 0xb4];
} vp_frame_t;
_Static_assert(sizeof(vp_blend_t) == 24 && sizeof(vp_frame_t) == 0x330 &&
               offsetof(vp_frame_t, uv_offset) == 0x60 && offsetof(vp_frame_t, planes) == 0xb0, "N3 display ABI");

typedef struct { vp_frame_t frame; uint8_t *px; uint32_t seq; int queued, analog; } vp_buf_t;

/* Recycle times are a hint about display cadence, never permission to write a queued buffer.
 * Accept one missing return (e.g. 50 fields/s on a 60 Hz LCD) and discard irregular callbacks. */
typedef struct {
    uint64_t last_us;
    unsigned period_us, matches;
} vp_clock_t;

static uint64_t vp_next_cycle(vp_clock_t *c, uint64_t us)
{
    const uint64_t interval = us - c->last_us;
    const unsigned hz60 = (1000000 + 30) / 60, hz50 = 1000000 / 50;
    const unsigned cycles = interval > (hz50 + 2 * hz60) / 2 ? 2 : 1;
    const uint64_t tick = interval / cycles;
    const unsigned period = tick < (hz60 + hz50) / 2 ? hz60 : hz50;
    c->last_us = us;
    if (tick < period - period / 16 || tick > period + period / 16) {
        c->period_us = c->matches = 0;
        return 0;
    }
    if (c->period_us != period) c->matches = 0;
    c->period_us = period;
    if (c->matches < 3) c->matches++;
    return c->matches == 3 ? us + period : 0;
}

static struct {
    void *(*handle)(void);                      /* display-hook */
    int (*push)(int, void *, const uint8_t *, int, int, int);
    const uint8_t *(*held)(void);               /* the picture that the PC mirror copies now */
    int (*mem_init)(void);                      /* libduml_fb: counts its users */
    int (*mem_deinit)(void);
    void *(*mem_alloc)(void *, uint32_t, uint32_t, void **);
    int (*mem_free)(void **);
    int (*mem_sync)(void *, uint32_t);          /* libduml_hal */
    int (*acquire)(void *, uint32_t, int8_t *);
    int (*release)(void *, int8_t);
    int (*blend)(void *, int8_t, vp_blend_t *);
    int (*on_return)(void *, int8_t, int (*)(void *, int8_t, void *, void *), void *);
    void *disp;                                 /* the layer is ours, for pictures of this size */
    int w, h;
    unsigned closed;                            /* so often: buffers from before are gone */
    int mem;                                    /* so is a share of libduml_fb */
    vp_buf_t buf[VP_BUFS];
    uint32_t seq;
    unsigned missed;                            /* in a row */
    unsigned long skipped;                      /* for the presenter's log */
    uint64_t retry_us;
    vp_clock_t clock;
    uint64_t next_us;                           /* read by the presenter without taking mu */
    pthread_mutex_t mu;                         /* buf[].seq, queued and clock: the display has a thread of its own */
} g_vp = { .mu = PTHREAD_MUTEX_INITIALIZER };

/* Twice the size, and other numbers for the same colours: HDZero sends BT.601 over the full
 * range, this layer's converter expects BT.709 in the limited one (/proc/display/regcfg). */
static void vp_enlarge(uint8_t *restrict dst, const uint8_t *restrict src)
{
    const uint8_t *uv = src + VP_SRC_W * VP_SRC_H;
    uint8_t *duv = dst + VP_LUMA;
    for (int y = 0; y < VP_SRC_H; y += 2) {
        int16_t shift[VP_SRC_W];
        uint8_t line[VP_W];
        for (int x = 0; x < VP_SRC_W; x += 2) {
            const int16_t u = (int16_t)(uv[x] - 128), v = (int16_t)(uv[x + 1] - 128);
            shift[x] = shift[x + 1] = (int16_t)(64 - 13 * u - 23 * v);
            line[2 * x] = line[2 * x + 2] = (uint8_t)(((int16_t)(229 * u + 26 * v + 128) >> 8) + 128);
            line[2 * x + 1] = line[2 * x + 3] = (uint8_t)(((int16_t)(17 * u + 231 * v + 128) >> 8) + 128);
        }
        for (int k = 0; k < 2; k++, duv += VP_STRIDE) memcpy(duv, line, VP_W);
        uv += VP_SRC_W;
        for (int row = 0; row < 2; row++, src += VP_SRC_W) {
            for (int x = 0; x < VP_SRC_W; x++) {
                int16_t l = (int16_t)(((int16_t)(110 * src[x] + shift[x]) >> 7) + 16);
                l = l < 0 ? 0 : l > 255 ? 255 : l;
                line[2 * x] = line[2 * x + 1] = (uint8_t)l;
            }
            for (int k = 0; k < 2; k++, dst += VP_STRIDE) memcpy(dst, line, VP_W);
        }
    }
}

/* Frames come back in order, but the ones the display skipped do not come back at all: when
 * one returns, everything queued before it is free too (mods/analog/view/screen.c). */
static int vp_returned(void *inst, int8_t plane, void *frame, void *user)
{
    (void)inst; (void)plane; (void)user;
    pthread_mutex_lock(&g_vp.mu);
    for (int i = 0; i < VP_BUFS; i++) {
        if (frame != &g_vp.buf[i].frame || !g_vp.buf[i].queued) continue;
        const uint32_t seq = g_vp.buf[i].seq;
        if (g_vp.buf[i].analog) {
            struct timespec ts;
            if (!clock_gettime(CLOCK_MONOTONIC, &ts)) {
                const uint64_t now = (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
                const uint64_t next = vp_next_cycle(&g_vp.clock, now);
                __atomic_store_n(&g_vp.next_us, next, __ATOMIC_RELAXED);
            }
        }
        for (int k = 0; k < VP_BUFS; k++)
            if ((int32_t)(g_vp.buf[k].seq - seq) <= 0) g_vp.buf[k].queued = 0;
        break;
    }
    pthread_mutex_unlock(&g_vp.mu);
    return 0;
}

static int vp_load(void)
{
    static const struct { const char *name; size_t at; } need[] = {
#define VP(field, name) { name, offsetof(__typeof__(g_vp), field) }
        VP(handle, "odji_display_hook_get_handle"), VP(push, "odji_display_hook_push_direct"),
        VP(held, "odji_display_hook_held"),
        VP(mem_init, "fb_mem_init"), VP(mem_deinit, "fb_mem_deinit"),
        VP(mem_alloc, "fb_mem_alloc"), VP(mem_free, "fb_mem_free"),
        VP(mem_sync, "duss_hal_mem_sync"), VP(acquire, "duss_hal_display_aquire_plane"),
        VP(release, "duss_hal_display_release_plane"), VP(blend, "duss_hal_display_plane_blending_set"),
        VP(on_return, "duss_hal_display_register_frame_cycle_callback"),
#undef VP
    };
    void *lib = dlopen("libduml_fb.so", RTLD_NOW); /* also brings libduml_hal.so */
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++) {
        void *fn = dlsym(RTLD_DEFAULT, need[i].name);
        if (!fn && lib) fn = dlsym(lib, need[i].name);
        if (!fn) {
            sv_log("video layer: no %s", need[i].name);
            g_vp.retry_us = UINT64_MAX;
            return -1;
        }
        memcpy((char *)&g_vp + need[i].at, &fn, sizeof fn);
    }
    return 0;
}

/* Also gives back what a failed start has got so far. */
static void vp_close(void)
{
    g_vp.closed++;
    if (g_vp.disp) {
        g_vp.push(VP_PLANE, NULL, NULL, 0, 0, 0);
        g_vp.release(g_vp.disp, VP_PLANE);
        sv_log("video layer: given back");
    }
    g_vp.disp = NULL;
    for (int i = 0; i < VP_BUFS; i++)
        if (g_vp.buf[i].frame.mem) g_vp.mem_free(&g_vp.buf[i].frame.mem);
    if (g_vp.mem) g_vp.mem_deinit();
    g_vp.mem = 0;
    pthread_mutex_lock(&g_vp.mu);
    memset(g_vp.buf, 0, sizeof g_vp.buf);
    g_vp.clock = (vp_clock_t){0};
    __atomic_store_n(&g_vp.next_us, 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&g_vp.mu);
    g_vp.missed = 0;
}

static int vp_open(int w, int h, uint64_t now_us)
{
    const uint32_t stride = VP_PITCH((uint32_t)w), rows = (uint32_t)h, luma = stride * rows;
    if (now_us < g_vp.retry_us) return -1;
    g_vp.retry_us = now_us + VP_RETRY_US;
    if (!g_vp.on_return && vp_load()) return -1;
    void *disp = g_vp.handle();
    int8_t plane = VP_PLANE;
    if (!disp) return -1;
    int r = g_vp.acquire(disp, 6, &plane);
    if (r || plane != VP_PLANE) {
        if (!r) g_vp.release(disp, plane);
        sv_log("video layer: taken (%d)", r);
        return -1;
    }
    g_vp.disp = disp;
    g_vp.w = w;
    g_vp.h = h;
    r = g_vp.mem_init();
    g_vp.mem = !r;
    for (int i = 0; i < VP_BUFS && !r; i++) {
        vp_buf_t *b = &g_vp.buf[i];
        b->frame = (vp_frame_t){ .format = VP_NV12, .width = (uint32_t)w, .height = rows, .stride = stride,
                                 .y_rows = rows, .y_bytes = luma, .uv_stride = stride, .uv_offset = luma,
                                 .uv_rows = rows / 2, .uv_bytes = luma / 2, .planes = 2 };
        b->px = g_vp.mem_alloc(NULL, luma * 3 / 2, 0, &b->frame.mem);
        if (!b->px) {
            b->frame.mem = NULL;
            r = -1;
        }
    }
    vp_blend_t blend = { .enable = 1, .global = 1, .alpha = 255, .x = (1920 - w) / 2, .y = (1080 - h) / 2 };
    if (r || (r = g_vp.blend(disp, VP_PLANE, &blend)) || (r = g_vp.on_return(disp, VP_PLANE, vp_returned, NULL))) {
        sv_log("video layer: no use (%d)", r);
        vp_close();
        return -1;
    }
    sv_log("video layer: ours, %dx%d", w, h);
    return 0;
}

/* A free buffer for a picture of this size, in the middle of the screen; it stays free until it is
 * pushed. NULL: none now, or no layer (g_vp.disp). */
static vp_buf_t *vp_get(int w, int h, uint64_t now_us)
{
    if (g_vp.disp && (g_vp.w != w || g_vp.h != h)) {
        vp_close();
        g_vp.retry_us = 0;
    }
    if (!g_vp.disp && vp_open(w, h, now_us)) return NULL;
    vp_buf_t *b = NULL;
    pthread_mutex_lock(&g_vp.mu);
    const uint8_t *held = g_vp.held();
    for (int i = 0; i < VP_BUFS && !b; i++)
        if (!g_vp.buf[i].queued && g_vp.buf[i].px != held) b = &g_vp.buf[i];
    pthread_mutex_unlock(&g_vp.mu);
    return b;
}

/* There was no buffer for a whole picture. 1: the layer stays. -1: given up until the next session. */
static int vp_miss(void)
{
    g_vp.skipped++;
    if (++g_vp.missed < VP_MISSES) return 1;
    sv_log("video layer: the display keeps every buffer");
    vp_close();
    g_vp.retry_us = UINT64_MAX;
    return -1;
}

/* 0, or -1: the layer is not to be had, ask again with the next picture. */
static int vp_push(vp_buf_t *b, uint64_t now_us, int analog)
{
    int r = g_vp.mem_sync(b->frame.mem, 1);
    pthread_mutex_lock(&g_vp.mu);
    b->seq = ++g_vp.seq;
    b->queued = 1;
    b->analog = analog;
    pthread_mutex_unlock(&g_vp.mu);
    if (!r) r = g_vp.push(VP_PLANE, &b->frame, b->px, g_vp.w, g_vp.h, VP_PITCH(g_vp.w));
    if (r) {
        sv_log("video layer: push %d", r);
        vp_close();
        g_vp.retry_us = now_us + VP_RETRY_US;
        return -1;
    }
    g_vp.missed = 0;
    return 0;
}

/* HDZero's slot `s` as published with `gen`. 0: handed to the display. 1: not this one, the layer
 * stays. -1: no layer. */
static int vp_show(const sdr_shm3_t *m, unsigned s, uint32_t gen, uint64_t now_us)
{
    vp_buf_t *b = vp_get(VP_W, VP_H, now_us);
    if (!b) return g_vp.disp ? vp_miss() : -1;
    vp_enlarge(b->px, (const uint8_t *)m->pixels[s]);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&m->slot[s].gen, __ATOMIC_RELAXED) != gen) {
        g_vp.skipped++;
        return 1;
    }
    return vp_push(b, now_us, 0);
}

#endif
