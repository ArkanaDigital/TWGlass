/*
 * mod_sdr_view — Live Full-Screen Analog FPV Video Overlay, Volatile RF Setup/Revert
 * Modal Popup, and Hardware Button Controls for OpenDJI on DJI Goggles 3 & N3.
 *
 * Works alongside mod_analog_menu.so and mod_display_hook.so with ZERO hook
 * collision:
 *   - NEVER overwrites odji_display_hook_set_pre_push (reserved for analog-menu).
 *   - Discovers exact 1920x1080 ARGB8888 dmabuf surfaces via /proc/self/maps.
 *   - Renders a centered modal status popup whenever /tmp/odji-rf-popup.txt exists
 *     with pixel-exact background save/restore.
 *   - Blits /tmp/odji-sdr-canvas.bin (640x360 -> exact 3x 1920x1080 full-screen;
 *     4:3 renders 1440x1080 centered, 16:9 fills 1920x1080 edge-to-edge) at 125 Hz
 *     poll cadence when ANALOG mode is active, and restores original stock UI pixels
 *     when cancelling out or returning to DIGITAL.
 *   - Left opens Home, OK opens Analog FPV, Up opens the quick bar and
 *     Back selects Exit Analog for confirmation. Hold Up for the console.
 *
 * License: GPL-3.0-or-later; contains MIT code (c) 2026 LAP87 (OpenDJI), see LICENSE.MIT.
 * Original code for OpenDJI.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <errno.h>
#include <dlfcn.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#include "../../api.h"
#include "tg_contract.h"
#include "analog_palette.h"
#include "g3_analog_hud.h"
#include "sdr_shm3.h"
#include "sdr_scale.h"
#include "../../analg3n_version.h"

/* Presenter-side scaler state for an SHM3 native frame (NULL = legacy exact 3x path).
 * Adapted from HaloG3N (https://codeberg.org/tchomes/HaloG3N). */
typedef struct {
    sdr_scale_t     sc;
    const uint32_t *ovl;     /* SHM3 640x16 overlay band (alpha 0 = transparent) or NULL */
    unsigned        epoch;   /* bumped per prepared frame: invalidates per-thread row caches */
} sv_scaler_t;

static sv_scaler_t g_scl_live __attribute__((unused));
static sv_scaler_t g_scl_menu __attribute__((unused));
static sv_scaler_t g_scl_pre  __attribute__((unused));
static volatile unsigned g_scl_epoch = 1u;

typedef struct {
    sdr_scale_cache_t c;
    unsigned epoch;
    const sv_scaler_t *owner;
} sv_tls_cache_t;
static __thread sv_tls_cache_t *t_scl_cache = NULL;

static sdr_scale_cache_t *sv_scl_cache(const sv_scaler_t *s)
{
    sv_tls_cache_t *t = t_scl_cache;
    if (!t) {
        t = (sv_tls_cache_t *)calloc(1, sizeof(*t));
        if (!t) return NULL;
        t_scl_cache = t;
        t->epoch = 0u;
    }
    if (t->epoch != s->epoch || t->owner != s) {
        sdr_scale_cache_reset(&t->c);
        t->epoch = s->epoch;
        t->owner = s;
    }
    return &t->c;
}

#define SV_FRAME_W      1920
#define SV_FRAME_H      1080
#define SV_FRAME_BYTES  ((size_t)SV_FRAME_W * SV_FRAME_H * 4u)
#define SV_MAX_SURF     8

#define SV_CANVAS_MAGIC 0x5244534fu /* "OSDR" */
#define SV_SHM_MAGIC    0x53484d32u /* "2MHS" */
#define SV_CANVAS_W     640u
#define SV_CANVAS_H     360u

#define SV_POP_W        960
#define SV_POP_H        280
#define SV_POP_X        ((SV_FRAME_W - SV_POP_W) / 2)
#define SV_POP_Y        ((SV_FRAME_H - SV_POP_H) / 2)

#define SV_DIR          "/data/local/tmp/odji"
#define SV_CANVAS_PATH  "/tmp/odji-sdr-canvas.bin"
#define SV_SHM_PATH     "/tmp/odji-sdr-shm.bin"
#define SV_POPUP_PATH   "/tmp/odji-rf-popup.txt"
#define SV_ANALOG_ON    SV_DIR "/analog-on"
#define SV_MUSIC_ON     SV_DIR "/music-on"
#define SV_DISABLE_FLAG SV_DIR "/sdr-view-off"
#define SV_LOG_PATH     SV_DIR "/sdr-view.log"

typedef struct {
    uint32_t magic;
    uint32_t w;
    uint32_t h;
    uint32_t seq;
    uint32_t mode;        /* 0=digital, 1=analog, 2=scanning */
    uint32_t freq_mhz;
    int32_t  signal_db;
    uint32_t ant_sel;
    uint32_t hsync_score;
    uint32_t reserved[7];
} sv_canvas_hdr_t;

typedef struct {
    uint32_t magic;
    uint32_t w;
    uint32_t h;
    volatile uint32_t seq;
    volatile uint32_t active_idx;
    uint32_t mode;        /* 0=digital, 1=analog, 2=scanning */
    uint32_t freq_mhz;
    int32_t  signal_db;
    uint32_t ant_sel;
    uint32_t hsync_score;
    uint64_t frame_ts_us;
    uint32_t dirty_y0;    /* dirty canvas start row [0..360) */
    uint32_t dirty_y1;    /* dirty canvas end row (0..360]; 0 -> full [0..360] */
    uint32_t flags;       /* bit0=4:3, bit1=beam-racing strips, bit2=NTSC, bit3=field_end, bit4=4:3 left HUD, bit5=4:3 right HUD, bit6=native HUD active */
    uint32_t hud_meta;    /* packed G3H telemetry metadata (G3H_META_VALID_BIT in bit 27) */
    uint32_t pixels[2][SV_CANVAS_W * SV_CANVAS_H];
} sv_shm_buf_t;

enum {
    SV_POP_SETUP  = 0,
    SV_POP_REVERT = 1,
    SV_POP_DONE   = 2,
    SV_POP_ERROR  = 3
};

typedef struct {
    int  active;
    int  kind;
    int  pct;
    char line1[96];
    char line2[96];
    char title[32];
} sv_popup_t;

/* Draw relative to the card, both on the full display and in its back buffer. */
#define AM_FRAME_W SV_POP_W
#define AM_FRAME_H SV_POP_H
#include "../analog-menu/type.h"
#undef AM_FRAME_W
#undef AM_FRAME_H

static void sv_fill_rect(uint32_t *fb, int dst_w, int dst_h,
                         int x, int y, int w, int h, uint32_t col)
{
    if (!fb || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > dst_w ? dst_w : x + w;
    int y1 = y + h > dst_h ? dst_h : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * (size_t)dst_w;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

/* Copies one field and returns the next. What follows the line is of an earlier, longer one. */
static const char *sv_popup_field(const char *s, char *out, size_t size)
{
    if (!s) return NULL;
    size_t len = strcspn(s, "|\r\n");
    snprintf(out, size, "%.*s", (int)len, s);
    return s[len] == '|' ? s + len + 1 : NULL;
}

/* Parse "STATE|PCT|LINE1|LINE2|TITLE" popup descriptor (exported for host unit testing). */
int sv_parse_popup(const char *text, sv_popup_t *out)
{
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!text || !text[0]) return 0;

    const char *p1 = strchr(text, '|');
    if (!p1) return 0;
    const char *p2 = strchr(p1 + 1, '|');
    if (!p2) return 0;

    size_t st_len = (size_t)(p1 - text);
    if (st_len == 5 && strncmp(text, "SETUP", 5) == 0)       out->kind = SV_POP_SETUP;
    else if (st_len == 6 && strncmp(text, "REVERT", 6) == 0) out->kind = SV_POP_REVERT;
    else if (st_len == 4 && strncmp(text, "DONE", 4) == 0)   out->kind = SV_POP_DONE;
    else if (st_len == 5 && strncmp(text, "ERROR", 5) == 0)  out->kind = SV_POP_ERROR;
    else return 0;

    int pct = atoi(p1 + 1);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    out->pct = pct;

    const char *next = sv_popup_field(p2 + 1, out->line1, sizeof out->line1);
    next = sv_popup_field(next, out->line2, sizeof out->line2);
    sv_popup_field(next, out->title, sizeof out->title);

    out->active = 1;
    return 1;
}

/* Draw centered modal setup/revert popup card on 1920x1080 ARGB surface (exported for testing). */
void sv_draw_popup(uint32_t *dst_fb, int dst_w, int dst_h, const sv_popup_t *pop)
{
    if (!dst_fb || !pop || !pop->active) return;
    if (dst_w < SV_POP_W || dst_h < SV_POP_H) return;

    int x = (dst_w - SV_POP_W) / 2;
    int y = (dst_h - SV_POP_H) / 2;
    int w = SV_POP_W;
    int h = SV_POP_H;

    uint32_t *card = dst_fb + (size_t)y * dst_w + x;
    const int pad = 48, inner = w - 2 * pad;
    const uint32_t accent = pop->kind == SV_POP_ERROR ? AM_ERROR :
                            pop->kind == SV_POP_DONE ? AM_GOOD : AM_ACCENT;
    char progress[16];
    snprintf(progress, sizeof progress, "%d%%", pop->pct);
    const char *status = pop->kind == SV_POP_ERROR ? "Error" :
                         pop->kind == SV_POP_DONE ? "Ready" : progress;
    int sw = am_text_w(status, 2);

    sv_fill_rect(dst_fb, dst_w, dst_h, x, y, w, h, AM_GROUND);
    sv_fill_rect(dst_fb, dst_w, dst_h, x, y, 6, h, accent);
    am_label(card, dst_w, pad, 42, pop->title, 2, AM_ACCENT, inner - sw);
    am_label(card, dst_w, w - pad - sw, 42, status, 2, accent, sw);
    sv_fill_rect(dst_fb, dst_w, dst_h, x + pad, y + 78, inner, 2, AM_LINE);
    am_label(card, dst_w, pad, 125, pop->line1, 3, AM_TEXT, inner);
    am_label(card, dst_w, pad, 175, pop->line2, 2, AM_QUIET, inner);
    sv_fill_rect(dst_fb, dst_w, dst_h, x + pad, y + 228, inner, 10, AM_LINE);
    sv_fill_rect(dst_fb, dst_w, dst_h, x + pad, y + 228, inner * pop->pct / 100, 10, accent);
}

/* Pure 2x centered upscale blit (640x360 -> 1280x720 at x=320, y=180) into 1920x1080 ARGB.
 * Kept exported for backward compatibility and host unit tests. */
void sv_blit_2x_centered(uint32_t *dst_fb, int dst_w, int dst_h,
                         const uint32_t *src_px, int src_w, int src_h)
{
    if (!dst_fb || !src_px || dst_w < src_w * 2 || dst_h < src_h * 2) return;
    int ox = (dst_w - src_w * 2) / 2;
    int oy = (dst_h - src_h * 2) / 2;
    uint32_t border = 0xff2fd3c8u;
    if (ox >= 2 && oy >= 2) {
        for (int x = ox - 2; x < ox + src_w * 2 + 2; x++) {
            dst_fb[(oy - 2) * dst_w + x] = border;
            dst_fb[(oy - 1) * dst_w + x] = border;
            dst_fb[(oy + src_h * 2) * dst_w + x] = border;
            dst_fb[(oy + src_h * 2 + 1) * dst_w + x] = border;
        }
        for (int y = oy; y < oy + src_h * 2; y++) {
            dst_fb[y * dst_w + (ox - 2)] = border;
            dst_fb[y * dst_w + (ox - 1)] = border;
            dst_fb[y * dst_w + (ox + src_w * 2)] = border;
            dst_fb[y * dst_w + (ox + src_w * 2 + 1)] = border;
        }
    }
    for (int y = 0; y < src_h; y++) {
        const uint32_t *srow = src_px + (size_t)y * (size_t)src_w;
        uint32_t *d0 = dst_fb + (size_t)(oy + y * 2) * (size_t)dst_w + ox;
        uint32_t *d1 = d0 + dst_w;
        for (int x = 0; x < src_w; x++) {
            uint32_t p = srow[x];
            d0[x * 2]     = p;
            d0[x * 2 + 1] = p;
            d1[x * 2]     = p;
            d1[x * 2 + 1] = p;
        }
    }
}

/* 64-byte NEON write-combining burst copy for DMA-BUF rows (eliminates libc memcpy
 * call overhead and saturates ARM64 WC fill buffers across 3 cores!). */
static inline void sv_wc_copy_u32(uint32_t *__restrict__ dst,
                                  const uint32_t *__restrict__ src,
                                  size_t count_u32)
{
    size_t i = 0u;
#ifdef __ARM_NEON
    for (; i + 16u <= count_u32; i += 16u) {
        uint32x4_t v0 = vld1q_u32(src + i + 0u);
        uint32x4_t v1 = vld1q_u32(src + i + 4u);
        uint32x4_t v2 = vld1q_u32(src + i + 8u);
        uint32x4_t v3 = vld1q_u32(src + i + 12u);
        vst1q_u32(dst + i + 0u,  v0);
        vst1q_u32(dst + i + 4u,  v1);
        vst1q_u32(dst + i + 8u,  v2);
        vst1q_u32(dst + i + 12u, v3);
    }
    for (; i + 4u <= count_u32; i += 4u) {
        vst1q_u32(dst + i, vld1q_u32(src + i));
    }
#endif
    if (i < count_u32) {
        memcpy(dst + i, src + i, (count_u32 - i) * sizeof(uint32_t));
    }
}

/* Direct L1-row NEON 3x upscaler over source rows [y0..y1) straight into DMA-BUF surfaces.
 * Thread-safe across disjoint [y0..y1) slices for 3-core parallel blitting (~1.8 ms/half-field!).
 * When hud != NULL, composites native 1080p HUD pixels in L1 cache BEFORE the single WC copy
 * to DMA-BUF -> 100% flicker-free & tear-free on 100 Hz OLED and USB mirror!
 * is_4_3 bitmask: bit0 = 4:3 pillarbox skip, bit1 = left 4:3 HUD [238..352), bit2 = right 4:3 HUD [238..352). */
/* The open menu's layer (analog-menu's canvas, stride SV_FRAME_W) with its rows [y0,y1) and
 * per-row spans; px NULL while it is closed. The worker writes it, every row painter reads it. */
static struct { const uint32_t *px; const uint16_t *x0, *x1; int y0, y1; } g_ml;
static const uint32_t *(*g_menu_layer)(int *, int *, const uint16_t **, const uint16_t **) = NULL;
static void (*g_menu_blend)(uint32_t *, const uint32_t *, int) = NULL;

/* SHM3 scaled rows: output rows [3*y0 .. 3*y1) from the one-pass NEON presenter scaler,
 * overlay band (rows 0..47), native 1080p HUD, the menu's rows, then one WC copy per row. */
static void sv_blit_scaled_rows_hud(uint32_t **surfs, int nsurf, const sv_scaler_t *scl,
                                    int y0, int y1, int is_4_3, int full_clear_bars,
                                    const g3h_cache_t *hud)
{
    sdr_scale_cache_t *cache = sv_scl_cache(scl);
    if (!cache) return;
    uint32_t row_buf[SV_FRAME_W] __attribute__((aligned(64)));
    uint32_t tmp[SV_FRAME_W] __attribute__((aligned(64)));
    int skip_bars = (is_4_3 & 1) && !full_clear_bars;
    int left_hud  = (is_4_3 & 2) != 0;
    int right_hud = (is_4_3 & 4) != 0;
    const sdr_scale_t *sc = &scl->sc;
    const int vx0 = sc->out_x0, vx1 = sc->out_x0 + sc->out_w;
    const uint32_t *mpx = g_ml.px;

    for (int y = y0; y < y1; y++) {
        int in_hud_y = (y >= 112 && y < 248);
        int bx0 = (skip_bars && y >= 16 && !(left_hud  && in_hud_y)) ? 240 : 0;
        int bx1 = (skip_bars && y >= 16 && !(right_hud && in_hud_y)) ? 1680 : (int)SV_FRAME_W;
        for (int r = 0; r < 3; r++) {
            int oy = y * 3 + r;
            int ox0 = bx0, ox1 = bx1, mx0 = 0, mx1 = 0;
            if (mpx && oy >= g_ml.y0 && oy < g_ml.y1) {
                mx0 = g_ml.x0[oy];
                mx1 = g_ml.x1[oy];
                if (mx1 > mx0) {   /* the menu also covers the pillar bars */
                    if (mx0 < ox0) ox0 = mx0;
                    if (mx1 > ox1) ox1 = mx1;
                }
            }
            const uint32_t *v = sdr_scale_out_row(sc, cache, oy, tmp);
            for (int x = ox0; x < vx0 && x < ox1; x++) row_buf[x] = 0xff000000u;
            int cx0 = ox0 > vx0 ? ox0 : vx0;
            int cx1 = ox1 < vx1 ? ox1 : vx1;
            if (cx1 > cx0) memcpy(row_buf + cx0, v + (cx0 - vx0), (size_t)(cx1 - cx0) * sizeof(uint32_t));
            for (int x = (vx1 > ox0 ? vx1 : ox0); x < ox1; x++) row_buf[x] = 0xff000000u;
            if (scl->ovl && oy < (int)(SHM3_OVL_H * 3u)) {
                const uint32_t *orow = scl->ovl + (size_t)(oy / 3) * SHM3_OVL_W;
                for (int x = ox0; x < ox1; x++) {
                    uint32_t p = orow[x / 3];
                    if (p >> 24) row_buf[x] = p;
                }
            }
            if (hud && g3h_row_hits(hud, oy, oy + 1)) g3h_blend_row_1080p(hud, row_buf, oy, ox0, ox1);
            if (mx1 > mx0) g_menu_blend(row_buf + mx0, mpx + (size_t)oy * (size_t)SV_FRAME_W + mx0, mx1 - mx0);
            for (int i = 0; i < nsurf; i++) {
                sv_wc_copy_u32(surfs[i] + (size_t)oy * (size_t)SV_FRAME_W + ox0, row_buf + ox0,
                               (size_t)(ox1 - ox0));
            }
        }
    }
}

static void sv_blit_3x_direct_rows_hud(uint32_t **surfs, int nsurf, const uint32_t *src_px,
                                       int y0, int y1, int is_4_3, int full_clear_bars,
                                       const g3h_cache_t *hud, const sv_scaler_t *scl)
{
    if (!surfs || nsurf <= 0 || (!src_px && !scl)) return;
    if (y0 < 0) y0 = 0;
    if (y1 > (int)SV_CANVAS_H) y1 = (int)SV_CANVAS_H;
    if (scl) {
        sv_blit_scaled_rows_hud(surfs, nsurf, scl, y0, y1, is_4_3, full_clear_bars, hud);
        return;
    }
    uint32_t row_buf[SV_FRAME_W] __attribute__((aligned(64)));
    uint32_t hud_buf[SV_FRAME_W] __attribute__((aligned(64)));
    int skip_bars = (is_4_3 & 1) && !full_clear_bars;
    int left_hud  = (is_4_3 & 2) != 0;
    int right_hud = (is_4_3 & 4) != 0;

    for (int y = y0; y < y1; y++) {
        const uint32_t *srow = src_px + (size_t)y * (size_t)SV_CANVAS_W;
        int in_hud_y = (y >= 112 && y < 248); /* 4:3 SIDE MIDDLE spans OLED y=336..744 */
        int sx0 = (skip_bars && y >= 16 && !(left_hud  && in_hud_y)) ? 80 : 0;
        int sx1 = (skip_bars && y >= 16 && !(right_hud && in_hud_y)) ? 560 : (int)SV_CANVAS_W;
        uint32_t *out = row_buf + sx0 * 3;
        int x = sx0;
#ifdef __ARM_NEON
        for (; x + 4 <= sx1; x += 4) {
            uint32x4_t v = vld1q_u32(srow + x);
            uint32x4x3_t v3 = {{ v, v, v }};
            vst3q_u32(out, v3);
            out += 12;
        }
#endif
        for (; x < sx1; x++) {
            uint32_t p = srow[x];
            out[0] = p; out[1] = p; out[2] = p;
            out += 3;
        }
        int ox0 = sx0 * 3;
        int ox1 = sx1 * 3;
        size_t dx0 = (size_t)ox0;
        size_t span_u32 = (size_t)(ox1 - ox0);
        int oy_base = y * 3;
        if (g3h_row_hits(hud, oy_base, oy_base + 3)) {
            for (int r = 0; r < 3; r++) {
                memcpy(hud_buf + dx0, row_buf + dx0, span_u32 * sizeof(uint32_t));
                g3h_blend_row_1080p(hud, hud_buf, oy_base + r, ox0, ox1);
                for (int i = 0; i < nsurf; i++) {
                    uint32_t *dr = surfs[i] + (size_t)(oy_base + r) * (size_t)SV_FRAME_W + dx0;
                    sv_wc_copy_u32(dr, hud_buf + dx0, span_u32);
                }
            }
        } else {
            const uint32_t *src_span = row_buf + dx0;
            for (int i = 0; i < nsurf; i++) {
                uint32_t *d0 = surfs[i] + (size_t)oy_base * (size_t)SV_FRAME_W + dx0;
                sv_wc_copy_u32(d0,                  src_span, span_u32);
                sv_wc_copy_u32(d0 + SV_FRAME_W,     src_span, span_u32);
                sv_wc_copy_u32(d0 + SV_FRAME_W * 2, src_span, span_u32);
            }
        }
    }
}

void sv_blit_3x_direct_rows(uint32_t **surfs, int nsurf, const uint32_t *src_px,
                            int y0, int y1, int is_4_3, int full_clear_bars)
{
    sv_blit_3x_direct_rows_hud(surfs, nsurf, src_px, y0, y1, is_4_3, full_clear_bars, NULL, NULL);
}

/* Exact 3x integer full-screen upscale (640x360 -> 1920x1080) over source rows [y0..y1) into cached RAM. */
static void sv_blit_3x_fullscreen_rows(uint32_t *dst_fb, int dst_w, int dst_h,
                                       const uint32_t *src_px, int src_w, int src_h,
                                       int y0, int y1)
{
    if (!dst_fb || !src_px || dst_w < src_w * 3 || dst_h < src_h * 3) return;
    if (y0 < 0) y0 = 0;
    if (y1 > src_h) y1 = src_h;
    int ox = (dst_w - src_w * 3) / 2;
    int oy = (dst_h - src_h * 3) / 2;
    size_t row_bytes = (size_t)src_w * 3u * sizeof(uint32_t);
    for (int y = y0; y < y1; y++) {
        const uint32_t *srow = src_px + (size_t)y * (size_t)src_w;
        uint32_t *d0 = dst_fb + (size_t)(oy + y * 3) * (size_t)dst_w + ox;
        uint32_t *d1 = d0 + dst_w;
        uint32_t *d2 = d1 + dst_w;
        uint32_t *out = d0;
        int x = 0;
#ifdef __ARM_NEON
        for (; x + 4 <= src_w; x += 4) {
            uint32x4_t v = vld1q_u32(srow + x);
            uint32x4x3_t v3 = {{ v, v, v }};
            vst3q_u32(out, v3);
            out += 12;
        }
#endif
        for (; x < src_w; x++) {
            uint32_t p = srow[x];
            out[0] = p;
            out[1] = p;
            out[2] = p;
            out += 3;
        }
        memcpy(d1, d0, row_bytes);
        memcpy(d2, d0, row_bytes);
    }
}

void sv_blit_3x_fullscreen(uint32_t *dst_fb, int dst_w, int dst_h,
                           const uint32_t *src_px, int src_w, int src_h)
{
    sv_blit_3x_fullscreen_rows(dst_fb, dst_w, dst_h, src_px, src_w, src_h, 0, src_h);
}

int sv_validate_canvas(const sv_canvas_hdr_t *h, size_t file_size)
{
    if (!h || h->magic != SV_CANVAS_MAGIC) return 0;
    if (h->w != SV_CANVAS_W || h->h != SV_CANVAS_H) return 0;
    size_t need = sizeof(*h) + (size_t)h->w * (size_t)h->h * 4u;
    return file_size >= need ? 1 : 0;
}

/* Black-band detector (full / staged / reserved / pre-push, adapted from HaloG3N). */
static volatile unsigned long g_blk_ev[4] = { 0UL, 0UL, 0UL, 0UL };

static void sv_black_probe(const uint32_t *surf, const sv_scaler_t *scl, int path)
{
    if (!surf || !scl) return;
    const sdr_scale_t *sc = &scl->sc;
    if (!sc->src || sc->out_w <= 0 || sc->src_w <= 0) return;
    const int x0 = sc->out_x0, w = sc->out_w;
    const int cols[3] = { x0 + w / 6, x0 + w / 2, x0 + (w * 5) / 6 };
    const int y0 = sc->win_y0, y1 = sc->win_y0 + sc->win_h;
    int run = 0, hit = 0;
    for (int oy = y0 + 4; oy < y1 && oy < (int)SV_FRAME_H; oy += 8) {
        int s0 = 0, wv = 0;
        sdr_scale_vmap(sc, oy, &s0, &wv);
        if (s0 < 0 || s0 >= sc->src_h) { run = 0; continue; }
        const uint32_t *srow = sc->src + (size_t)s0 * (size_t)sc->src_stride;
        int bad = 0;
        for (int c = 0; c < 3; c++) {
            uint32_t o = surf[(size_t)oy * SV_FRAME_W + (size_t)cols[c]];
            int sx = (int)(((int64_t)(cols[c] - x0) * sc->src_w) / w);
            if (sx < 0) sx = 0;
            if (sx >= sc->src_w) sx = sc->src_w - 1;
            uint32_t s = srow[sx];
            int o_blk = ((o & 0x00f8f8f8u) == 0u);
            int s_lit = (((s >> 16) & 0xffu) > 40u || ((s >> 8) & 0xffu) > 40u || (s & 0xffu) > 40u);
            if (o_blk && s_lit) bad++;
        }
        if (bad >= 2) {
            if (++run == 6) hit = 1;
        } else {
            run = 0;
        }
    }
    if (hit) __atomic_add_fetch(&g_blk_ev[path & 3], 1UL, __ATOMIC_RELAXED);
}


#include <link.h>
#include <elf.h>

typedef struct { const char *lib; const char *sym; void *out; } sv_symq_t;

static int sv_name_ends_with(const char *path, const char *lib)
{
    if (!path || !*path) return 0;
    size_t pl = strlen(path), ll = strlen(lib);
    if (pl < ll || strcmp(path + pl - ll, lib) != 0) return 0;
    return pl == ll || path[pl - ll - 1] == '/';
}

static int sv_symq_cb(struct dl_phdr_info *info, size_t sz, void *arg)
{
    (void)sz;
    sv_symq_t *q = (sv_symq_t *)arg;
    if (!sv_name_ends_with(info->dlpi_name, q->lib)) return 0;
    const ElfW(Dyn) *dyn = NULL;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC)
            dyn = (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dyn) return 0;
    const ElfW(Sym) *symtab = NULL;
    const char *strtab = NULL;
    const uint32_t *gnu = NULL, *sysv = NULL;
    for (; dyn->d_tag != DT_NULL; dyn++) {
        ElfW(Addr) v = dyn->d_un.d_ptr;
        /* Bionic leaves d_ptr unrelocated (glibc relocates it): add the load bias only when needed */
        if (v < info->dlpi_addr) v += info->dlpi_addr;
        if (dyn->d_tag == DT_SYMTAB) symtab = (const ElfW(Sym) *)v;
        else if (dyn->d_tag == DT_STRTAB) strtab = (const char *)v;
        else if (dyn->d_tag == DT_GNU_HASH) gnu = (const uint32_t *)v;
        else if (dyn->d_tag == DT_HASH) sysv = (const uint32_t *)v;
    }
    if (!symtab || !strtab) return 0;
    uint32_t nsyms = 0;
    if (sysv) {
        nsyms = sysv[1];
    } else if (gnu) {
        uint32_t nbuckets = gnu[0], symoff = gnu[1], bloom = gnu[2];
        const uint32_t *buckets = gnu + 4 + bloom * (sizeof(ElfW(Addr)) / 4);
        const uint32_t *chain = buckets + nbuckets;
        uint32_t last = 0;
        for (uint32_t b = 0; b < nbuckets; b++)
            if (buckets[b] > last) last = buckets[b];
        if (last >= symoff) {
            while ((chain[last - symoff] & 1u) == 0) last++;
            nsyms = last + 1;
        }
    }
    for (uint32_t i = 1; i < nsyms; i++) {
        const ElfW(Sym) *s = &symtab[i];
        if (s->st_shndx == SHN_UNDEF || s->st_value == 0) continue;
        if (strcmp(strtab + s->st_name, q->sym) == 0) {
            q->out = (void *)(info->dlpi_addr + s->st_value);
            return 1;
        }
    }
    return 0;
}

/** Find an exported symbol in an already-loaded library by file name, whatever namespace or RTLD_LOCAL it was
 *  loaded with (N3: the loader dlopens mods RTLD_LOCAL from flat /vendor, so dlopen NOLOAD cannot see them). */
static void *sv_loaded_sym(const char *lib, const char *sym)
{
    sv_symq_t q = { lib, sym, NULL };
    dl_iterate_phdr(sv_symq_cb, &q);
    return q.out;
}

/** Where the loader may have dlopen'd the menu mod (RTLD_LOCAL, so RTLD_DEFAULT cannot see it):
 *  G3 installer dir, N3 flat /vendor, session dir, then bare name. */
static const char *const SV_MENU_SO_PATHS[] = {
    "/vendor/odji/mods/mod_analog_menu.so",
    "/vendor/mod_analog_menu.so",
    "/data/local/tmp/odji/mods/mod_analog_menu.so",
    "mod_analog_menu.so",
};

#ifndef ODJI_SDR_VIEW_TEST

static void sv_log(const char *fmt, ...);
#include "../hdzero/n3/nv12_argb.h"
#include "video_plane.h"
#include "field_layer.h"

static volatile int g_run = 0;
static pthread_t g_worker;
static uint32_t *g_surfs[SV_MAX_SURF];
static uint32_t *g_pop_bak[SV_MAX_SURF];
static uint32_t *g_vid_bak[SV_MAX_SURF];
static int g_pop_have[SV_MAX_SURF];
static int g_nsurf = 0;
static int (*g_repush)(void) = NULL;
static int (*g_push_sync)(void (*)(void *), void *) = NULL;
static int (*g_push_flip)(void (*)(uint32_t *, int, void *), void *) = NULL;
static void (*g_set_sdr_pre_push)(void (*)(void)) = NULL;
static void (*g_notify_analog_present)(uint64_t, int, int, int) = NULL;
static uint32_t *(*g_get_active_surf)(void) = NULL;
static uint32_t *g_last_blit_surf = NULL;
/* DJI's menus over the picture and its recorder (input-guard) */
static void (*g_ui_over_video)(int on, int own_dvr) = NULL;
static int (*g_ui_shown)(void) = NULL, (*g_ui_theirs)(void) = NULL, (*g_ui_recording_s)(void) = NULL;
static void (*g_menu_open)(int key) = NULL;
static unsigned long (*g_menu_ver)(void) = NULL;
static int (*g_menu_composite)(uint32_t *fb, int stride) = NULL;
static int (*g_menu_composite_rect)(uint32_t *fb, int stride, int *rx, int *ry, int *rw, int *rh) = NULL;

/* Lock-free double-buffered cached RAM backbuffers (2 x 1920x1080 ARGB8888):
 * sv_worker_main upscales video + composites the menu into g_framebuf[back]
 * with ZERO locks held, then atomically flips g_fb_front. sv_pre_push() reads
 * g_framebuf[front] with ZERO trylock failures — eliminating ALL stock-UI and
 * menu flicker when dji_glasses ticks on its own thread! */
static uint32_t *g_framebuf[2] = { NULL, NULL };
static uint32_t *g_popup_fb[2] = { NULL, NULL };
static volatile int g_fb_front = 0;
static volatile int g_fb_valid = 0;        /* 1 = g_framebuf[g_fb_front] has a fresh full frame */
static volatile int g_fb_has_menu = 0;     /* 1 = g_framebuf[g_fb_front] has composited menu */
static volatile int g_fb_direct_live = 0;  /* 1 = live video active in menu-closed fast path */
static volatile int g_video_live = 0;      /* 1 = analog video owns panel (pre-push fallback) */
static volatile unsigned long g_stock_through = 0UL;
static volatile int g_popup_front = 0;
static volatile int g_popup_ready = 0;
static volatile unsigned long g_stock_push_gen = 0;
static volatile unsigned long g_prepush_blits = 0;
static volatile unsigned long g_prepush_us_sum = 0;
static const sv_shm_buf_t *g_shm = NULL;
static const sdr_shm3_t *g_shm3 = NULL;    /* SHM v3 (native slots) when daemon publishes it */
static size_t g_shm_map_len = 0;
static uint32_t g_pub_seen = 0u;           /* futex word observed by last poll */
static const sv_scaler_t *g_cur_scl = NULL;
static unsigned g_cur_slot = 0u;
static uint32_t g_cur_gen = 0u;
static void sv_scaler_prepare(sv_scaler_t *scl, const sdr_shm3_t *m, unsigned s, uint32_t flags);
static long g_shm_last_stat_ms = 0;

/* HDZero's pictures and analog fields go to the display's video layer. While g_on_layer is 1 the
 * UI layer above it holds only the menu, the HUD and the top bar. Without that layer HDZero's
 * picture is converted here, and either is painted on the UI layer. */
static volatile int g_on_layer = 0;
static uint32_t g_nv12_argb[SHM3_MAX_W * SHM3_MAX_H];
static uint32_t g_bar[SHM3_OVL_W * SHM3_OVL_H];     /* the top bar's copy there, under g_hud_mtx */

/* Native 1080p DJI Goggles 3 style Analog HUD cache + live battery reader */
static g3h_cache_t      g_hud_cache;
static pthread_mutex_t  g_hud_mtx = PTHREAD_MUTEX_INITIALIZER;
/* Guards the g_shm mapping against sv_pre_push (UI thread) blitting from it while the
 * worker unmaps it: that was a use-after-munmap SIGSEGV window in dji_glasses. */
static pthread_mutex_t  g_shm_mtx = PTHREAD_MUTEX_INITIALIZER;

typedef void *(*sv_ew_get_auto_fn)(const void *desc, const void *vmt);
typedef void  (*sv_ew_lock_obj_fn)(void *obj);
typedef int   (*sv_ew_get_int_fn)(void *obj);

static sv_ew_get_auto_fn g_ew_get_auto   = NULL;
static sv_ew_lock_obj_fn g_ew_lock_obj   = NULL;
static const void       *g_bat_desc      = NULL;
static const void       *g_bat_vmt       = NULL;
static sv_ew_get_int_fn  g_bat_get_pct   = NULL;
static void             *g_bat_obj       = NULL;
static volatile int      g_bat_pct       = -1;
static long              g_bat_last_ms   = 0;

static void sv_log(const char *fmt, ...);

static void sv_resolve_battery_api(void)
{
    g_ew_get_auto = (sv_ew_get_auto_fn)dlsym(RTLD_DEFAULT, "EwGetAutoObject");
    g_ew_lock_obj = (sv_ew_lock_obj_fn)dlsym(RTLD_DEFAULT, "EwLockObject");
    g_bat_desc    = dlsym(RTLD_DEFAULT, "DeviceMiscgGlassBattery");
    g_bat_vmt     = dlsym(RTLD_DEFAULT, "__vmt_DeviceMiscGlassBattery");
    g_bat_get_pct = (sv_ew_get_int_fn)dlsym(RTLD_DEFAULT, "DeviceMiscGlassBattery_OnGetPercent");
}

/* Called strictly on dji_glasses's EW main thread (inside sv_pre_push) to bind & pin
 * the live DeviceMiscgGlassBattery singleton once, then read live battery %. */
static void sv_battery_poll_ew_thread(void)
{
    void *obj = __atomic_load_n(&g_bat_obj, __ATOMIC_ACQUIRE);
    if (!obj) {
        if (!g_ew_get_auto || !g_bat_desc || !g_bat_vmt || !g_bat_get_pct) return;
        obj = g_ew_get_auto(g_bat_desc, g_bat_vmt);
        if (!obj) return;
        if (g_ew_lock_obj) g_ew_lock_obj(obj); /* pin autoobject against EW GC */
        __atomic_store_n(&g_bat_obj, obj, __ATOMIC_RELEASE);
        int pct = g_bat_get_pct(obj);
        if (pct >= 0 && pct <= 100) __atomic_store_n(&g_bat_pct, pct, __ATOMIC_RELAXED);
        sv_log("live goggles battery telemetry bound (obj=%p pct=%d%%)", obj, pct);
        return;
    }
    if (g_bat_get_pct) {
        int pct = g_bat_get_pct(obj);
        if (pct >= 0 && pct <= 100) __atomic_store_n(&g_bat_pct, pct, __ATOMIC_RELAXED);
    }
}

/* Lock-free worker-thread read of the pinned DeviceMiscGlassBattery::Percent field
 * (DeviceMiscGlassBattery_OnGetPercent is a 2-instruction leaf load: ldr w0, [x0, #0x2c]). */
static int sv_battery_read_pct(long now_ms)
{
    if (now_ms - g_bat_last_ms >= 500L) {
        g_bat_last_ms = now_ms;
        void *obj = __atomic_load_n(&g_bat_obj, __ATOMIC_ACQUIRE);
        if (obj && g_bat_get_pct) {
            int pct = g_bat_get_pct(obj);
            if (pct >= 0 && pct <= 100) __atomic_store_n(&g_bat_pct, pct, __ATOMIC_RELAXED);
        }
    }
    return __atomic_load_n(&g_bat_pct, __ATOMIC_RELAXED);
}

static long sv_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000L + ts.tv_nsec / 1000L;
}

/* ---- Adaptive 2/3-Thread Zero-Livelock NEON Blit Pool ----
 * Uses 2 threads (sv_worker + 1 helper) on quarter-strips (<200 rows) so s2_sdr_daemon(2) +
 * mod_sdr_view(2) fit cleanly inside E3T's 4 Cortex-A55 cores with ZERO oversubscription, and
 * 3 threads on full-frame copies. Per-helper futex kicks + atomic completion futex eliminate
 * spin-wait livelock completely under Linux CFS preemption! */
#define SV_FUTEX_WAIT         0
#define SV_FUTEX_WAIT_PRIVATE 128
#define SV_FUTEX_WAKE_PRIVATE 129

typedef void (*sv_par_fn_t)(int y0, int y1, void *ctx);
static pthread_mutex_t  g_par_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_t        g_par_thr[2];
static volatile int     g_par_alive = 0;
static volatile int     g_par_stop  = 0;
static volatile uint32_t g_par_kick[2] = { 0u, 0u };
static volatile uint32_t g_par_active  = 1u;
static volatile uint32_t g_par_rem     = 0u;
static volatile uint32_t g_par_waiter  = 0u;
static int              g_par_y0 = 0, g_par_y1 = 0;
static sv_par_fn_t      g_par_fn = NULL;
static void            *g_par_ctx = NULL;

#ifndef SCHED_RESET_ON_FORK
#define SCHED_RESET_ON_FORK 0x40000000
#endif
static volatile int g_sv_rt_want = 0;

/* HDZero decodes on all four cores, with its sample threads at real-time priority. The kernel
 * counts real time per core and takes it from all of them (docs/safety.md, 2026-12-25), so its
 * pictures are painted outside of that: a late one is better than lost samples. */
#define SV_RT_HDZERO 2

/* Filling the video layer takes a tenth of the time and may be real-time, but not on core 0,
 * where the receiver's own real-time thread works. */
static void sv_cores_from(int first)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = first; i < 4; i++) CPU_SET(i, &set);
    sched_setaffinity(0, sizeof set, &set);
}

/* Dynamic SCHED_FIFO for the blit threads (calling thread only), same priority as demod.
 * Active only on the live video path, menu rows included (N3, 2026-12-17: 5.6 ms a field,
 * 7.5 ms with the menu blended in). On the composited path (a UI card, video idle) all 3
 * presenter threads step down to SCHED_OTHER so they never saturate all 4 Cortex-A55 cores
 * at RT priority and starve dji_sys's 1 Hz fan PWM controller (TID 1678) or s2_sdr_daemon's
 * strip demodulator. */
static void sv_apply_rt_mode(int want_rt, int *cur_rt)
{
    if (cur_rt && *cur_rt == want_rt) return;
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    if (want_rt == 1) {
        setpriority(PRIO_PROCESS, 0, -10);
        sp.sched_priority = 2;
        if (sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &sp) == 0) {
            if (cur_rt) *cur_rt = 1;
            return;
        }
    } else {
        sp.sched_priority = 0;
        sched_setscheduler(0, SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, 0, want_rt ? -10 : -5);
    }
    if (cur_rt) *cur_rt = want_rt;
}

static void *sv_par_helper(void *arg)
{
    int id = (int)(intptr_t)arg;
    int my_rt = -1;
    sv_apply_rt_mode(__atomic_load_n(&g_sv_rt_want, __ATOMIC_ACQUIRE), &my_rt);
    uint32_t seen = 0u;
    for (;;) {
        uint32_t g = __atomic_load_n(&g_par_kick[id], __ATOMIC_ACQUIRE);
        if (g == seen) {
            if (__atomic_load_n(&g_par_stop, __ATOMIC_ACQUIRE)) break;
            uint32_t spin = 0u;
            while (g == seen && ++spin < 600u) {
#if defined(__aarch64__)
                __asm__ volatile("yield" ::: "memory");
#endif
                g = __atomic_load_n(&g_par_kick[id], __ATOMIC_ACQUIRE);
            }
            if (g == seen) {
                if (__atomic_load_n(&g_par_stop, __ATOMIC_ACQUIRE)) break;
#ifdef SYS_futex
                syscall(SYS_futex, (uint32_t *)&g_par_kick[id], SV_FUTEX_WAIT_PRIVATE, seen, NULL, NULL, 0);
#else
                usleep(200);
#endif
                continue;
            }
        }
        seen = g;
        if (__atomic_load_n(&g_par_stop, __ATOMIC_ACQUIRE)) break;
        sv_apply_rt_mode(__atomic_load_n(&g_sv_rt_want, __ATOMIC_ACQUIRE), &my_rt);
        int base = g_par_y0;
        int span = g_par_y1 - base;
        uint32_t nhelp = g_par_active;
        sv_par_fn_t fn = g_par_fn;
        void *ctx = g_par_ctx;
        int a, b;
        if (nhelp <= 1u) {
            a = base + span / 2;
            b = base + span;
        } else {
            a = base + ((id == 0) ? (span / 3) : ((span * 2) / 3));
            b = base + ((id == 0) ? ((span * 2) / 3) : span);
        }
        if (fn && b > a) fn(a, b, ctx);
        if (__atomic_sub_fetch(&g_par_rem, 1u, __ATOMIC_ACQ_REL) == 0u) {
            if (__atomic_load_n(&g_par_waiter, __ATOMIC_ACQUIRE) != 0u) {
#ifdef SYS_futex
                syscall(SYS_futex, (uint32_t *)&g_par_rem, SV_FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#endif
            }
        }
    }
    return NULL;
}

static void sv_par_init(void)
{
    g_par_stop = 0;
    g_par_kick[0] = g_par_kick[1] = 0u;
    g_par_rem = 0u;
    g_par_waiter = 0u;
    int ok0 = (pthread_create(&g_par_thr[0], NULL, sv_par_helper, (void *)(intptr_t)0) == 0);
    int ok1 = (pthread_create(&g_par_thr[1], NULL, sv_par_helper, (void *)(intptr_t)1) == 0);
    if (ok0 && ok1) {
        g_par_alive = 1;
    } else {
        __atomic_store_n(&g_par_stop, 1, __ATOMIC_RELEASE);
        for (int i = 0; i < 2; i++) {
            __atomic_store_n(&g_par_kick[i], 1u, __ATOMIC_RELEASE);
#ifdef SYS_futex
            syscall(SYS_futex, (uint32_t *)&g_par_kick[i], SV_FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#endif
        }
        if (ok0) pthread_join(g_par_thr[0], NULL);
        if (ok1) pthread_join(g_par_thr[1], NULL);
        g_par_alive = 0;
    }
}

static void sv_par_shutdown(void)
{
    if (!g_par_alive) return;
    __atomic_store_n(&g_par_stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 2; i++) {
        uint32_t nk = __atomic_load_n(&g_par_kick[i], __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&g_par_kick[i], nk, __ATOMIC_RELEASE);
#ifdef SYS_futex
        syscall(SYS_futex, (uint32_t *)&g_par_kick[i], SV_FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#endif
    }
    pthread_join(g_par_thr[0], NULL);
    pthread_join(g_par_thr[1], NULL);
    g_par_alive = 0;
}

static void sv_par_dispatch(int y0, int y1, sv_par_fn_t fn, void *ctx, int all3)
{
    int span = y1 - y0;
    if (!g_par_alive || span < 24 || pthread_mutex_trylock(&g_par_mtx) != 0) {
        fn(y0, y1, ctx);
        return;
    }
    uint32_t nhelp = ((all3 || span >= 200) && __atomic_load_n(&g_sv_rt_want, __ATOMIC_ACQUIRE)) ? 2u : 1u;
    g_par_y0     = y0;
    g_par_y1     = y1;
    g_par_active = nhelp;
    g_par_fn     = fn;
    g_par_ctx    = ctx;
    __atomic_store_n(&g_par_waiter, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_par_rem, nhelp, __ATOMIC_RELEASE);
    for (uint32_t i = 0u; i < nhelp; i++) {
        uint32_t nk = __atomic_load_n(&g_par_kick[i], __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&g_par_kick[i], nk, __ATOMIC_RELEASE);
#ifdef SYS_futex
        syscall(SYS_futex, (uint32_t *)&g_par_kick[i], SV_FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#endif
    }
    fn(y0, y0 + ((nhelp <= 1u) ? (span / 2) : (span / 3)), ctx);
    uint32_t spin = 0u;
    while (__atomic_load_n(&g_par_rem, __ATOMIC_ACQUIRE) != 0u) {
        if (++spin < 600u) {
#if defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#endif
        } else {
            __atomic_store_n(&g_par_waiter, 1u, __ATOMIC_RELEASE);
            uint32_t rem = __atomic_load_n(&g_par_rem, __ATOMIC_ACQUIRE);
            if (rem != 0u) {
#ifdef SYS_futex
                syscall(SYS_futex, (uint32_t *)&g_par_rem, SV_FUTEX_WAIT_PRIVATE, rem, NULL, NULL, 0);
#else
                sched_yield();
#endif
            }
            __atomic_store_n(&g_par_waiter, 0u, __ATOMIC_RELAXED);
            spin = 0u;
        }
    }
    pthread_mutex_unlock(&g_par_mtx);
}

typedef struct {
    uint32_t **surfs;
    int nsurf;
    const uint32_t *src_px;
    int is_4_3;
    int full_clear_bars;
    const g3h_cache_t *hud;
    const sv_scaler_t *scl;
} sv_direct_par_t;

static void sv_direct_par_slice(int y0, int y1, void *arg)
{
    const sv_direct_par_t *p = (const sv_direct_par_t *)arg;
    sv_blit_3x_direct_rows_hud(p->surfs, p->nsurf, p->src_px, y0, y1, p->is_4_3, p->full_clear_bars,
                               p->hud, p->scl);
}

/* Ultra-low-latency 3-core parallel direct L1-row NEON upscaler straight into DMA-BUF surfaces!
 * Blits ONLY the dirty source band [dirty_y0..dirty_y1) with HUD fused in L1 cache! */
static void sv_blit_3x_direct_surfs_band(uint32_t **surfs, int nsurf, const uint32_t *src_px,
                                         int dirty_y0, int dirty_y1, uint32_t shm_flags,
                                         int *io_pillar_cleared, const g3h_cache_t *hud,
                                         const sv_scaler_t *scl)
{
    /* The daemon always sets bit 0 for 4:3; guessing from black pixels froze the side
     * strips of dark 16:9 scenes. */
    int is_4_3 = (shm_flags & 1u) ? 1 : 0;
    int bar_mask = is_4_3 ? (1 | ((shm_flags & 16u) ? 2 : 0) | ((shm_flags & 32u) ? 4 : 0)) : 0;
    int full_clear_bars = (is_4_3 && !(*io_pillar_cleared));
    if (!is_4_3) *io_pillar_cleared = 0;

    int y0 = dirty_y0, y1 = dirty_y1;
    if (full_clear_bars || y1 <= y0 || y0 < 0 || y1 > (int)SV_CANVAS_H) {
        y0 = 0;
        y1 = (int)SV_CANVAS_H;
    }
    sv_direct_par_t ctx = { surfs, nsurf, src_px, bar_mask, full_clear_bars, hud, scl };
    sv_par_dispatch(y0, y1, sv_direct_par_slice, &ctx, 0);
    if (is_4_3 && y0 == 0 && y1 == (int)SV_CANVAS_H) *io_pillar_cleared = 1;
}

/* Validate the exact active scanout surface exported by mod_display_hook against our
 * known 1920x1080 dmabuf table. Returns that single pointer when valid (2x faster DMA-BUF!),
 * or NULL to fall back safely to updating all g_nsurf surfaces. */
static uint32_t *sv_get_verified_active_surf(void)
{
    if (!g_get_active_surf) return NULL;
    uint32_t *act = g_get_active_surf();
    if (!act) return NULL;
    for (int i = 0; i < g_nsurf; i++) {
        if (g_surfs[i] == act) return act;
    }
    return NULL;
}

typedef struct {
    const uint32_t *src;
    uint32_t **surfs;
    int nsurf;
    int y0;
    int y1;
    int used_single;
} sv_copy_ctx_t;

static void sv_copy_par_slice(int y0, int y1, void *arg)
{
    const sv_copy_ctx_t *c = (const sv_copy_ctx_t *)arg;
    size_t off = (size_t)y0 * (size_t)SV_FRAME_W;
    size_t cnt = (size_t)(y1 - y0) * (size_t)SV_FRAME_W;
    for (int i = 0; i < c->nsurf; i++) {
        sv_wc_copy_u32(c->surfs[i] + off, c->src + off, cnt);
    }
}

static int sv_surf_index(const uint32_t *va)
{
    if (!va) return -1;
    for (int i = 0; i < g_nsurf; i++) {
        if (g_surfs[i] == va) return i;
    }
    return -1;
}

static void sv_sync_copy_flip_cb(uint32_t *dst_surf, int is_backbuf, void *arg)
{
    sv_copy_ctx_t *c = (sv_copy_ctx_t *)arg;
    int sidx = sv_surf_index(dst_surf);
    uint32_t *one[1];
    int y0 = c->y0, y1 = c->y1;
    if (sidx >= 0) {
        if (is_backbuf || dst_surf != g_last_blit_surf) {
            y0 = 0;
            y1 = SV_FRAME_H;
            g_last_blit_surf = dst_surf;
        }
        one[0] = dst_surf;
        c->surfs = one;
        c->nsurf = 1;
        c->used_single = is_backbuf ? 2 : 1;
    } else {
        c->surfs = g_surfs;
        c->nsurf = g_nsurf;
        c->used_single = 0;
        g_last_blit_surf = NULL;
    }
    sv_par_dispatch(y0, y1, sv_copy_par_slice, (void *)c, 0);
}

static void sv_sync_copy_cb(void *arg)
{
    sv_sync_copy_flip_cb(sv_get_verified_active_surf(), 0, arg);
}

typedef struct {
    uint32_t *dst_fb;
    const uint32_t *src_px;
    const sv_scaler_t *scl;
} sv_up_par_t;

static void sv_up_par_slice(int y0, int y1, void *arg)
{
    const sv_up_par_t *u = (const sv_up_par_t *)arg;
    if (u->scl) {
        uint32_t *one[1] = { u->dst_fb };
        sv_blit_scaled_rows_hud(one, 1, u->scl, y0, y1, 0, 1, NULL);
        return;
    }
    sv_blit_3x_fullscreen_rows(u->dst_fb, SV_FRAME_W, SV_FRAME_H,
                               u->src_px, (int)SV_CANVAS_W, (int)SV_CANVAS_H, y0, y1);
}

typedef struct {
    const uint32_t *src_px;
    int dirty_y0;
    int dirty_y1;
    int extra_y0;
    int extra_y1;
    uint32_t shm_flags;
    int *pillar_cleared;
    int used_single;
    long blit_end_us;
    const sv_scaler_t *scl; /* SHM3 native frame scaler, NULL = 640x360 3x path */
    int stage_y0;           /* canvas rows [0..stage_y0) already staged into stage_surf */
    uint32_t *stage_surf;
    uint32_t stage_fgen;    /* display_hook flip generation when they were staged */
    int staged_used;
} sv_direct_ctx_t;

static uint32_t (*g_flip_gen_fn)(void) = NULL;
static int (*g_stage_back)(void (*)(uint32_t *, uint32_t, void *), void *) = NULL;
static volatile long g_last_stock_us = 0L;
static volatile unsigned long g_staged_commits = 0UL;

static void sv_sync_direct_flip_cb(uint32_t *dst_surf, int is_backbuf, void *arg)
{
    sv_direct_ctx_t *c = (sv_direct_ctx_t *)arg;
    int sidx = sv_surf_index(dst_surf);
    if (sidx >= 0) {
        int dy0 = c->dirty_y0, dy1 = c->dirty_y1;
        int ey0 = c->extra_y0, ey1 = c->extra_y1;
        int pc_local = 0;
        int sbit = (sidx < 16) ? (1 << sidx) : 0;
        if (is_backbuf) {
            /* Hardware double-buffered backbuffer: always paint complete frame off-screen (0% OLED tear!) */
            dy0 = 0;
            dy1 = (int)SV_CANVAS_H;
            ey0 = ey1 = 0;
            pc_local = (c->pillar_cleared && (*c->pillar_cleared & sbit)) ? 1 : 0;
            g_last_blit_surf = dst_surf;
            /* Staged FIELD presentation: rows [0..stage_y0) already drawn into THIS back buffer
             * while strip 3 arrived, and nothing pushed or claimed it since -> draw tail only. */
            if (c->stage_y0 > 0 && c->stage_y0 < (int)SV_CANVAS_H && dst_surf == c->stage_surf &&
                g_flip_gen_fn && g_flip_gen_fn() == c->stage_fgen) {
                dy0 = c->stage_y0;
                c->staged_used = 1;
            }
        } else {
            if (dst_surf != g_last_blit_surf) {
                dy0 = 0;
                dy1 = (int)SV_CANVAS_H;
                ey0 = ey1 = 0;
                if (c->pillar_cleared) *c->pillar_cleared &= ~sbit;
                g_last_blit_surf = dst_surf;
            }
            pc_local = (c->pillar_cleared && (*c->pillar_cleared & sbit)) ? 1 : 0;
        }
        uint32_t *one[1] = { dst_surf };
        c->used_single = is_backbuf ? 2 : 1;
        int locked = (pthread_mutex_lock(&g_hud_mtx) == 0);
        const g3h_cache_t *hud = locked ? &g_hud_cache : NULL;
        if (c->staged_used && is_backbuf) {
            int bm = (c->shm_flags & 1u) ? (1 | ((c->shm_flags & 16u) ? 2 : 0) | ((c->shm_flags & 32u) ? 4 : 0)) : 0;
            sv_direct_par_t pctx = { one, 1, c->src_px, bm, 1, hud, c->scl };
            sv_par_dispatch(dy0, dy1, sv_direct_par_slice, &pctx, 1); /* commit tail: daemon idle, use all 3 cores */
            if (locked) pthread_mutex_unlock(&g_hud_mtx);
            if (c->pillar_cleared && sbit) *c->pillar_cleared &= ~sbit;
            c->blit_end_us = sv_now_us();
            return;
        }
        if (ey1 > ey0) {
            sv_blit_3x_direct_surfs_band(one, 1, c->src_px, ey0, ey1, c->shm_flags, &pc_local, hud, c->scl);
        }
        sv_blit_3x_direct_surfs_band(one, 1, c->src_px, dy0, dy1, c->shm_flags, &pc_local, hud, c->scl);
        if (locked) pthread_mutex_unlock(&g_hud_mtx);
        if (c->pillar_cleared && sbit) {
            if (pc_local) *c->pillar_cleared |= sbit;
            else          *c->pillar_cleared &= ~sbit;
        }
    } else {
        c->used_single = 0;
        g_last_blit_surf = NULL;
        int pc_all = (c->pillar_cleared && *c->pillar_cleared == 0x0f) ? 1 : 0;
        int locked = (pthread_mutex_lock(&g_hud_mtx) == 0);
        const g3h_cache_t *hud = locked ? &g_hud_cache : NULL;
        if (c->extra_y1 > c->extra_y0) {
            sv_blit_3x_direct_surfs_band(g_surfs, g_nsurf, c->src_px, c->extra_y0, c->extra_y1, c->shm_flags, &pc_all, hud, c->scl);
        }
        sv_blit_3x_direct_surfs_band(g_surfs, g_nsurf, c->src_px, c->dirty_y0, c->dirty_y1, c->shm_flags, &pc_all, hud, c->scl);
        if (locked) pthread_mutex_unlock(&g_hud_mtx);
        if (c->pillar_cleared) *c->pillar_cleared = pc_all ? 0x0f : 0;
    }
    c->blit_end_us = sv_now_us();
}

static void sv_sync_direct_cb(void *arg)
{
    sv_sync_direct_flip_cb(sv_get_verified_active_surf(), 0, arg);
}

/* ---- Tear-free staged FIELD presentation (SHM3, adapted from HaloG3N) ----
 * Rows of the field being decoded are scaled into the inactive BACK buffer as strips 0..2
 * finish; at field end only the remaining tail is scaled before the atomic page flip.
 * Protected by BOTH our display_hook EW render gate (GfxBeginUpdate/GfxEndUpdate bumps
 * flip_gen and blocks stage_back while EW draws) AND a 1 s quiet window after stock pushes. */
typedef struct {
    uint32_t gen;
    unsigned slot;
    int done;
    uint32_t *surf;
    uint32_t fgen;
    int src_h, field, parity, nearest, out_x0, out_w;
} sv_stage_cursor_t;
static sv_stage_cursor_t g_stc;
static sv_scaler_t g_scl_stage __attribute__((unused));

typedef struct {
    const sv_scaler_t *scl;
    int y0, y1;
    uint32_t flags;
    int ok;
} sv_stage_ctx_t;

static int sv_stage_bar_mask(uint32_t flags)
{
    return (flags & 1u) ? (1 | ((flags & 16u) ? 2 : 0) | ((flags & 32u) ? 4 : 0)) : 0;
}

static void sv_stage_back_cb(uint32_t *dst_surf, uint32_t fgen, void *arg)
{
    sv_stage_ctx_t *c = (sv_stage_ctx_t *)arg;
    c->ok = 0;
    if (sv_surf_index(dst_surf) < 0) return;
    if (dst_surf != g_stc.surf || fgen != g_stc.fgen) c->y0 = 0;
    uint32_t *one[1] = { dst_surf };
    int locked = (pthread_mutex_lock(&g_hud_mtx) == 0);
    sv_direct_par_t pctx = { one, 1, NULL, sv_stage_bar_mask(c->flags), 1,
                             locked ? &g_hud_cache : NULL, c->scl };
    sv_par_dispatch(c->y0, c->y1, sv_direct_par_slice, &pctx, 0);
    if (locked) pthread_mutex_unlock(&g_hud_mtx);
    g_stc.surf = dst_surf;
    g_stc.fgen = fgen;
    c->ok = 1;
}

static void sv_try_stage(uint32_t flags)
{
    const sdr_shm3_t *m = g_shm3;
    if (!m || !g_stage_back) return;
    unsigned b = __atomic_load_n(&m->build_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
    if (b == __atomic_load_n(&m->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS) return;
    const sdr_shm3_slot_t *sl = &m->slot[b];
    uint32_t gen = __atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE);
    if (gen == 0u || (sl->fmt & (SHM3_FMT_UI | SHM3_FMT_NV12))) return;
    unsigned rr = __atomic_load_n(&sl->rows_ready, __ATOMIC_ACQUIRE);
    if (gen != g_stc.gen || b != g_stc.slot) {
        memset(&g_stc, 0, sizeof g_stc);
        g_stc.gen = gen;
        g_stc.slot = b;
    }
    if (sv_now_us() - __atomic_load_n(&g_last_stock_us, __ATOMIC_RELAXED) < 1000000L) return;
    sv_scaler_prepare(&g_scl_stage, m, b, flags);
    if (__atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE) != gen) return;
    const sdr_scale_t *sc = &g_scl_stage.sc;
    if (g_stc.done > 0 && (g_stc.src_h != sc->src_h || g_stc.field != sc->field ||
                           g_stc.parity != sc->parity || g_stc.nearest != sc->nearest ||
                           g_stc.out_x0 != sc->out_x0 || g_stc.out_w != sc->out_w)) {
        g_stc.done = 0;
        g_stc.surf = NULL;
    }
    int upto = sdr_scale_out_rows_ready(sc, (int)rr) / 3;
    if (upto >= (int)SV_CANVAS_H) upto = (int)SV_CANVAS_H - 1;
    if (upto <= g_stc.done) return;
    sv_stage_ctx_t c = { &g_scl_stage, g_stc.done, upto, flags, 0 };
    int rc = g_stage_back(sv_stage_back_cb, &c);
    if (rc != 0 || !c.ok) {
        g_stc.done = 0;
        g_stc.surf = NULL;
        return;
    }
    if (__atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE) != gen) {
        memset(&g_stc, 0, sizeof g_stc);
        return;
    }
    g_stc.done = upto;
    g_stc.src_h = sc->src_h; g_stc.field = sc->field; g_stc.parity = sc->parity;
    g_stc.nearest = sc->nearest; g_stc.out_x0 = sc->out_x0; g_stc.out_w = sc->out_w;
}

static int sv_stage_matches_commit(void)
{
    if (!g_shm3 || !g_cur_scl || g_stc.done <= 0) return 0;
    const sdr_scale_t *sc = &g_cur_scl->sc;
    return g_stc.gen == g_cur_gen && g_stc.slot == g_cur_slot &&
           g_stc.src_h == sc->src_h && g_stc.field == sc->field && g_stc.parity == sc->parity &&
           g_stc.nearest == sc->nearest && g_stc.out_x0 == sc->out_x0 && g_stc.out_w == sc->out_w;
}

/* The UI layer above the picture: the top bar, the HUD and the open menu, clear everywhere else. */
static void sv_clear_layer(uint32_t **surfs, int nsurf)
{
    uint32_t row[SV_FRAME_W] __attribute__((aligned(64)));
    const uint32_t *mpx = __atomic_load_n(&g_ml.px, __ATOMIC_ACQUIRE);
    pthread_mutex_lock(&g_hud_mtx);
    for (int y = 0; y < SV_FRAME_H; y++) {
        const size_t at = (size_t)y * SV_FRAME_W;
        memset(row, 0, sizeof row);
        if (y < 3 * (int)SHM3_OVL_H) {
            const uint32_t *bar = g_bar + (size_t)(y / 3) * SHM3_OVL_W;
            for (int x = 0; x < SV_FRAME_W; x++)
                if (bar[x / 3] >> 24) row[x] = bar[x / 3] | 0xff000000u;
        }
        if (g3h_row_hits(&g_hud_cache, y, y + 1)) g3h_blend_row_1080p(&g_hud_cache, row, y, 0, SV_FRAME_W);
        if (mpx && y >= g_ml.y0 && y < g_ml.y1 && g_ml.x1[y] > g_ml.x0[y])
            g_menu_blend(row + g_ml.x0[y], mpx + at + g_ml.x0[y], g_ml.x1[y] - g_ml.x0[y]);
        for (int i = 0; i < nsurf; i++) sv_wc_copy_u32(surfs[i] + at, row, SV_FRAME_W);
    }
    pthread_mutex_unlock(&g_hud_mtx);
}

static void sv_clear_layer_cb(uint32_t *dst_surf, int is_backbuf, void *arg)
{
    (void)is_backbuf; (void)arg;
    uint32_t *one[1] = { dst_surf };
    const int known = sv_surf_index(dst_surf) >= 0;
    g_last_blit_surf = known ? dst_surf : NULL;
    sv_clear_layer(known ? one : g_surfs, known ? 1 : g_nsurf);
}

/* Draws the UI layer above the picture again: at once for the menu (`now`), for what the HUD and
 * the top bar say of the signal five times a second at most. While a menu of DJI's is open that
 * layer is its own, and ours comes back at once when it closes. */
static unsigned g_hud_drawn;
static int g_ui_was_shown;
static int sv_ui_shown(void) { return g_ui_shown && g_ui_shown(); }
static void sv_update_clear_layer(int now)
{
    static long at_us;
    const int shown = sv_ui_shown();
    now |= g_ui_was_shown;
    g_ui_was_shown = shown;
    if (shown) return;
    const long t = sv_now_us();
    if (!now && t - at_us < 200000L) return;
    static uint32_t bar[SHM3_OVL_W * SHM3_OVL_H];
    const unsigned drawn = __atomic_load_n(&g_shm3->ovl_gen, __ATOMIC_ACQUIRE);
    memcpy(bar, g_shm3->ovl, sizeof bar);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const int whole = !(drawn & 1u) && drawn == g_shm3->ovl_gen, other = whole && memcmp(g_bar, bar, sizeof bar);
    if (!now && !other && g_hud_drawn == g_hud_cache.changes) return;
    if (other) {
        pthread_mutex_lock(&g_hud_mtx);
        memcpy(g_bar, bar, sizeof bar);
        pthread_mutex_unlock(&g_hud_mtx);
    }
    at_us = t;
    g_hud_drawn = g_hud_cache.changes;
    g_push_flip(sv_clear_layer_cb, NULL);
}

/* 1 while the picture is on the video layer. `fresh`: g_cur_slot holds a new one. */
static int sv_show_on_layer(int fresh)
{
    if (!g_push_flip) return 0;
    if (g_on_layer && !fresh) return 1;
    const int nv12 = (g_shm3->slot[g_cur_slot].fmt & SHM3_FMT_NV12) != 0;
    const int r = (nv12 ? vp_show : fl_show)(g_shm3, g_cur_slot, g_cur_gen, (uint64_t)sv_now_us());
    return !r || (r > 0 && g_on_layer);
}

static void sv_sync_popup_cb(void *arg)
{
    const uint32_t *pfb = (const uint32_t *)arg;
    size_t row_bytes = (size_t)SV_POP_W * 4u;
    for (int i = 0; i < g_nsurf; i++) {
        for (int y = 0; y < SV_POP_H; y++) {
            memcpy(g_surfs[i] + (size_t)(SV_POP_Y + y) * (size_t)SV_FRAME_W + SV_POP_X,
                   pfb + (size_t)y * (size_t)SV_POP_W,
                   row_bytes);
        }
    }
}

static void sv_pre_push(void)
{
    sv_battery_poll_ew_thread();
    if (g_nsurf <= 0 || (__atomic_load_n(&g_on_layer, __ATOMIC_ACQUIRE) && sv_ui_shown())) return;
    __atomic_add_fetch(&g_stock_push_gen, 1UL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_stock_us, sv_now_us(), __ATOMIC_RELAXED);

    int fb_valid = __atomic_load_n(&g_fb_valid, __ATOMIC_ACQUIRE);
    int fb_has_menu = __atomic_load_n(&g_fb_has_menu, __ATOMIC_ACQUIRE);
    int direct_live = __atomic_load_n(&g_fb_direct_live, __ATOMIC_ACQUIRE);
    int video_live = __atomic_load_n(&g_video_live, __ATOMIC_ACQUIRE);

    uint32_t *act = sv_get_verified_active_surf();
    uint32_t *one[1] = { act };
    uint32_t **dst_surfs = act ? one : g_surfs;
    int dst_nsurf = act ? 1 : g_nsurf;
    long tp0 = sv_now_us();

    /* The picture is on the layer below: keep this one clear above it. */
    if (__atomic_load_n(&g_on_layer, __ATOMIC_ACQUIRE)) {
        sv_clear_layer(dst_surfs, dst_nsurf);
        if (act) g_last_blit_surf = act;
        __atomic_add_fetch(&g_prepush_blits, 1UL, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_prepush_us_sum, (unsigned long)(sv_now_us() - tp0), __ATOMIC_RELAXED);
        return;
    }

    /* Case 1: Menu is open (or composited backbuffer is active) -> lock-free copy of
     * the latest complete, already-menu-composited front buffer (ZERO trylock failure!) */
    if (fb_valid && (fb_has_menu || !direct_live)) {
        int front = __atomic_load_n(&g_fb_front, __ATOMIC_ACQUIRE) & 1;
        const uint32_t *src = g_framebuf[front];
        if (src) {
            for (int i = 0; i < dst_nsurf; i++) {
                sv_wc_copy_u32(dst_surfs[i], src, (size_t)SV_FRAME_W * (size_t)SV_FRAME_H);
            }
            if (act) g_last_blit_surf = act;
            __atomic_add_fetch(&g_prepush_blits, 1UL, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_prepush_us_sum, (unsigned long)(sv_now_us() - tp0), __ATOMIC_RELAXED);
            return;
        }
    }

    /* Case 2: Live Analog video -> paint active SHM3/SHM2 slot guarded by g_shm_mtx so
     * stock UI pushes never flash black AND unmap never races with pre-push. */
    if ((direct_live || video_live) && pthread_mutex_trylock(&g_shm_mtx) == 0) {
        const sdr_shm3_t *shm3 = g_shm3;
        if (shm3 && __atomic_load_n(&shm3->magic, __ATOMIC_ACQUIRE) == SDR_SHM3_MAGIC &&
            (shm3->mode == 1u || shm3->mode == 2u)) {
            int dummy = 0;
            unsigned s = __atomic_load_n(&shm3->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
            const sdr_shm3_slot_t *sl = &shm3->slot[s];
            uint32_t gen = __atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE);
            const sv_scaler_t *scl = NULL;
            if (gen != 0u && !(sl->fmt & SHM3_FMT_UI)) {
                sv_scaler_prepare(&g_scl_pre, shm3, s, shm3->flags);
                scl = &g_scl_pre;
            }
            if (gen != 0u && (scl || (sl->w == SHM3_UI_W && sl->h == SHM3_UI_H))) {
                int locked = (pthread_mutex_lock(&g_hud_mtx) == 0);
                sv_blit_3x_direct_surfs_band(dst_surfs, dst_nsurf, shm3->pixels[s], 0, (int)SV_CANVAS_H,
                                             shm3->flags, &dummy, locked ? &g_hud_cache : NULL, scl);
                if (locked) pthread_mutex_unlock(&g_hud_mtx);
                if (act) { g_last_blit_surf = act; if (scl) sv_black_probe(act, scl, 3); }
                pthread_mutex_unlock(&g_shm_mtx);
                __atomic_add_fetch(&g_prepush_blits, 1UL, __ATOMIC_RELAXED);
                __atomic_add_fetch(&g_prepush_us_sum, (unsigned long)(sv_now_us() - tp0), __ATOMIC_RELAXED);
                return;
            }
        }
        const sv_shm_buf_t *shm = g_shm;
        if (direct_live && shm && shm->magic == SV_SHM_MAGIC && (shm->mode == 1u || shm->mode == 2u)) {
            int dummy = 0;
            uint32_t idx = __atomic_load_n(&shm->active_idx, __ATOMIC_ACQUIRE) & 1u;
            int locked = (pthread_mutex_lock(&g_hud_mtx) == 0);
            sv_blit_3x_direct_surfs_band(dst_surfs, dst_nsurf, shm->pixels[idx], 0, (int)SV_CANVAS_H,
                                         shm->flags, &dummy, locked ? &g_hud_cache : NULL, NULL);
            if (locked) pthread_mutex_unlock(&g_hud_mtx);
            pthread_mutex_unlock(&g_shm_mtx);
            if (act) g_last_blit_surf = act;
            __atomic_add_fetch(&g_prepush_blits, 1UL, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_prepush_us_sum, (unsigned long)(sv_now_us() - tp0), __ATOMIC_RELAXED);
            return;
        }
        pthread_mutex_unlock(&g_shm_mtx);
    }

    /* Case 3: Modal RF setup / revert status popup */
    if (__atomic_load_n(&g_popup_ready, __ATOMIC_ACQUIRE)) {
        int pf = __atomic_load_n(&g_popup_front, __ATOMIC_ACQUIRE) & 1;
        const uint32_t *pfb = g_popup_fb[pf];
        if (pfb) {
            sv_sync_popup_cb((void *)pfb);
            return;
        }
    }
    if (video_live)
        __atomic_add_fetch(&g_stock_through, 1UL, __ATOMIC_RELAXED);
}

static void sv_resolve_menu_api(void)
{
    if (g_menu_ver && g_menu_composite) return;
    void *h = NULL;
    for (size_t i = 0; !h && i < sizeof SV_MENU_SO_PATHS / sizeof SV_MENU_SO_PATHS[0]; i++)
        h = dlopen(SV_MENU_SO_PATHS[i], RTLD_NOW | RTLD_NOLOAD);
    if (h) {
        g_menu_open = (void (*)(int))dlsym(h, "odji_analog_menu_open");
        g_menu_ver = (unsigned long (*)(void))dlsym(h, "odji_analog_menu_version");
        g_menu_composite = (int (*)(uint32_t *, int))dlsym(h, "odji_analog_menu_composite");
        g_menu_composite_rect = (int (*)(uint32_t *, int, int *, int *, int *, int *))dlsym(h, "odji_analog_menu_composite_rect");
        g_menu_layer = (const uint32_t *(*)(int *, int *, const uint16_t **, const uint16_t **))dlsym(h, "odji_analog_menu_layer");
        g_menu_blend = (void (*)(uint32_t *, const uint32_t *, int))dlsym(h, "odji_analog_menu_blend");
    }
    if (!g_menu_open)
        g_menu_open = (void (*)(int))sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_open");
    if (!g_menu_ver || !g_menu_composite) {
        g_menu_ver = (unsigned long (*)(void))sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_version");
        g_menu_composite = (int (*)(uint32_t *, int))sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_composite");
        g_menu_composite_rect = (int (*)(uint32_t *, int, int *, int *, int *, int *))
            sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_composite_rect");
        g_menu_layer = (const uint32_t *(*)(int *, int *, const uint16_t **, const uint16_t **))
            sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_layer");
        g_menu_blend = (void (*)(uint32_t *, const uint32_t *, int))sv_loaded_sym("mod_analog_menu.so", "odji_analog_menu_blend");
    }
    if (!g_menu_ver)
        g_menu_ver = (unsigned long (*)(void))dlsym(RTLD_DEFAULT, "odji_analog_menu_version");
    if (!g_menu_composite)
        g_menu_composite = (int (*)(uint32_t *, int))dlsym(RTLD_DEFAULT, "odji_analog_menu_composite");
    if (!g_menu_composite_rect)
        g_menu_composite_rect = (int (*)(uint32_t *, int, int *, int *, int *, int *))dlsym(RTLD_DEFAULT, "odji_analog_menu_composite_rect");
    if (g_menu_ver && g_menu_composite) {
        sv_log("resolved analog-menu live composite API (%p, %p)",
               (void *)g_menu_ver, (void *)g_menu_composite);
    } else {
        static int warned;
        if (!warned++) sv_log("analog-menu composite API not found yet (will retry)");
    }
}

static struct {
    sv_canvas_hdr_t hdr;
    uint32_t pixels[SV_CANVAS_W * SV_CANVAS_H];
} g_canvas;

static void sv_unmap_shm(void)
{
    __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fb_direct_live, 0, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g_shm_mtx);
    if (g_shm || g_shm3) {
        munmap(g_shm ? (void *)g_shm : (void *)g_shm3, g_shm_map_len);
        g_shm = NULL;
        g_shm3 = NULL;
        g_shm_map_len = 0;
        g_cur_scl = NULL;
    }
    pthread_mutex_unlock(&g_shm_mtx);
}

static int sv_shm_mapped(void) { return g_shm != NULL || g_shm3 != NULL; }

static volatile uint32_t *sv_pub_word(void)
{
    if (g_shm3) return (volatile uint32_t *)&g_shm3->pub_seq;
    if (g_shm)  return (volatile uint32_t *)&g_shm->seq;
    return NULL;
}

static uint32_t sv_pub_seq(void)
{
    volatile uint32_t *w = sv_pub_word();
    return w ? __atomic_load_n(w, __ATOMIC_ACQUIRE) : 0u;
}

/* Configure a scaler for SHM3 slot `s`: 4:3 -> 1440 px centred (or 1280x960 NATIVE 2X for NTSC),
 * 16:9 / ZOOM -> 1920 px full width. */
static void sv_scaler_prepare(sv_scaler_t *scl, const sdr_shm3_t *m, unsigned s, uint32_t flags)
{
    const sdr_shm3_slot_t *sl = &m->slot[s % SHM3_NSLOTS];
    unsigned w = sl->w, h = sl->h, stride = sl->stride;
    if (w < 2u || w > SHM3_MAX_W) w = SHM3_MAX_W;
    if (h < 1u || h > SHM3_MAX_H) h = 1u;
    if (stride < w || stride > SHM3_MAX_W) stride = SHM3_MAX_W;
    const uint32_t *px = m->pixels[s % SHM3_NSLOTS];
    if (sl->fmt & SHM3_FMT_NV12) {
        px = g_nv12_argb;
        w = stride = SHM3_MAX_W;
    }
    int is43 = (flags & 1u) ? 1 : 0;
    unsigned fh = (sl->fmt & SHM3_FMT_FIELD) ? 2u * h : h;
    int native = (is43 && m->scaler_mode == SHM3_SCALER_NATIVE2X && w == 640u &&
                  fh >= 440u && fh <= 540u) ? 1 : 0;
    if (native) {
        sdr_scale_setup(&scl->sc, px, (int)w, (int)h, (int)stride,
                        (sl->fmt & SHM3_FMT_FIELD) ? 1 : 0, (sl->fmt & SHM3_FMT_PARITY) ? 1 : 0,
                        1, (int)(SV_FRAME_W - 2u * w) / 2, (int)(2u * w), (int)SV_FRAME_H);
        sdr_scale_set_window(&scl->sc, ((int)SV_FRAME_H - 2 * (int)fh) / 2, 2 * (int)fh);
    } else {
        sdr_scale_setup(&scl->sc, px, (int)w, (int)h, (int)stride,
                        (sl->fmt & SHM3_FMT_FIELD) ? 1 : 0, (sl->fmt & SHM3_FMT_PARITY) ? 1 : 0,
                        (sl->fmt & SHM3_FMT_NEAREST) ? 1 : 0,
                        is43 ? 240 : 0, is43 ? 1440 : (int)SV_FRAME_W, (int)SV_FRAME_H);
    }
    scl->ovl = m->ovl;
    unsigned e = __atomic_add_fetch(&g_scl_epoch, 1u, __ATOMIC_RELAXED);
    scl->epoch = e ? e : __atomic_add_fetch(&g_scl_epoch, 1u, __ATOMIC_RELAXED);
}

/* Flash append can stall: log off the RT worker (RESET_ON_FORK -> child is SCHED_OTHER). */
static void *sv_log_thr(void *m)
{
    sv_log("%s", (const char *)m);
    return NULL;
}

static long sv_now_ms(void);
static int sv_file_exists(const char *p);
static int sv_read_canvas(uint32_t last_seq, int *seq_changed);

/* Zero-copy lock-free mmap() reader for /tmp/odji-sdr-shm.bin (SHM3 native slots or legacy SHM2). */
static const uint32_t *sv_poll_video(uint32_t last_seq, uint32_t *out_seq,
                                     uint64_t *out_ts_us, int *out_dy0, int *out_dy1,
                                     uint32_t *out_flags, g3h_params_t *out_hud,
                                     int *seq_changed)
{
    if (seq_changed) *seq_changed = 0;
    if (out_ts_us) *out_ts_us = 0ULL;
    if (out_dy0) *out_dy0 = 0;
    if (out_dy1) *out_dy1 = (int)SV_CANVAS_H;
    if (out_flags) *out_flags = 8u; /* full-frame default -> field_end=1 */
    if (out_hud) memset(out_hud, 0, sizeof(*out_hud));
    g_cur_scl = NULL;
    long now = sv_now_ms();

    if (!sv_shm_mapped()) {
        int fd = open(SV_SHM_PATH, O_RDONLY);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0) {
                size_t want = 0;
                int v3 = 0;
                if ((size_t)st.st_size >= sizeof(sdr_shm3_t)) { want = sizeof(sdr_shm3_t); v3 = 1; }
                else if ((size_t)st.st_size >= sizeof(sv_shm_buf_t)) want = sizeof(sv_shm_buf_t);
                if (want) {
                    void *m = mmap(NULL, want, PROT_READ, MAP_SHARED, fd, 0);
                    if (m != MAP_FAILED) {
                        pthread_mutex_lock(&g_shm_mtx);
                        if (v3) g_shm3 = (const sdr_shm3_t *)m;
                        else    g_shm  = (const sv_shm_buf_t *)m;
                        g_shm_map_len = want;
                        pthread_mutex_unlock(&g_shm_mtx);
                        g_shm_last_stat_ms = now;
                        sv_log("mapped zero-copy SHM%s %s (%zu B)", v3 ? "3" : "2", SV_SHM_PATH, want);
                    }
                }
            }
            close(fd);
        }
    }

    if (sv_shm_mapped()) {
        if (now - g_shm_last_stat_ms >= 250L) {
            g_shm_last_stat_ms = now;
            if (!sv_file_exists(SV_SHM_PATH)) {
                sv_unmap_shm();
                return NULL;
            }
        }
    }

    if (g_shm3) {
        const sdr_shm3_t *m = g_shm3;
        g_pub_seen = __atomic_load_n(&m->pub_seq, __ATOMIC_ACQUIRE);
        uint32_t seq;
        unsigned s;
        do {   /* the daemon stores active_slot then commit_seq: reread so slot and seq match */
            seq = __atomic_load_n(&m->commit_seq, __ATOMIC_ACQUIRE);
            s = __atomic_load_n(&m->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
        } while (seq != __atomic_load_n(&m->commit_seq, __ATOMIC_ACQUIRE));
        if (__atomic_load_n(&m->magic, __ATOMIC_ACQUIRE) != SDR_SHM3_MAGIC || (m->mode != 1u && m->mode != 2u)) {
            sv_unmap_shm();
            return NULL;
        }
        const sdr_shm3_slot_t *sl = &m->slot[s];
        uint32_t gen = __atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE);
        if (gen == 0u) return NULL;
        g_cur_slot = s;
        g_cur_gen = gen;
        if (out_seq) *out_seq = seq;
        if (out_ts_us) *out_ts_us = m->frame_ts_us;
        if (out_flags) *out_flags = m->flags;
        if (out_hud) {
            g3h_unpack_params(m->flags, m->hud_meta, m->ant_sel, m->signal_db,
                              sv_battery_read_pct(now), out_hud);
        }
        if (seq != last_seq && seq != 0u && seq_changed) *seq_changed = 1;
        if (sl->fmt & SHM3_FMT_UI) {
            if (sl->w != SHM3_UI_W || sl->h != SHM3_UI_H) return NULL;
            return m->pixels[s];
        }
        sv_scaler_prepare(&g_scl_live, m, s, m->flags);
        if (__atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE) != gen) {
            s = __atomic_load_n(&m->active_slot, __ATOMIC_ACQUIRE) % SHM3_NSLOTS;
            sl = &m->slot[s];
            gen = __atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE);
            if (gen == 0u || (sl->fmt & SHM3_FMT_UI)) return NULL;
            g_cur_slot = s;
            g_cur_gen = gen;
            sv_scaler_prepare(&g_scl_live, m, s, m->flags);
            if (__atomic_load_n(&sl->gen, __ATOMIC_ACQUIRE) != gen) return NULL;
        }
        /* The global timestamp can already describe the following commit. */
        if (out_ts_us && (sl->fmt & SHM3_FMT_FIELD)) *out_ts_us = sl->ts_us;
        g_cur_scl = &g_scl_live;
        return m->pixels[s];
    }

    if (g_shm) {
        uint32_t seq = __atomic_load_n(&g_shm->seq, __ATOMIC_ACQUIRE);
        g_pub_seen = seq;
        if (g_shm->magic != SV_SHM_MAGIC || g_shm->w != SV_CANVAS_W || g_shm->h != SV_CANVAS_H ||
            (g_shm->mode != 1u && g_shm->mode != 2u)) {
            sv_unmap_shm();
            return NULL;
        }
        uint32_t idx = __atomic_load_n(&g_shm->active_idx, __ATOMIC_ACQUIRE) & 1u;
        uint32_t dy0 = g_shm->dirty_y0;
        uint32_t dy1 = g_shm->dirty_y1;
        if (dy1 == 0u || dy1 > SV_CANVAS_H || dy0 >= dy1) { dy0 = 0u; dy1 = SV_CANVAS_H; }
        if (out_seq) *out_seq = seq;
        if (out_ts_us) *out_ts_us = g_shm->frame_ts_us;
        if (out_dy0) *out_dy0 = (int)dy0;
        if (out_dy1) *out_dy1 = (int)dy1;
        if (out_flags) *out_flags = g_shm->flags;
        if (out_hud) {
            g3h_unpack_params(g_shm->flags, g_shm->hud_meta,
                              g_shm->ant_sel, g_shm->signal_db,
                              sv_battery_read_pct(now), out_hud);
        }
        if (seq != last_seq && seq != 0u) {
            if (seq_changed) *seq_changed = 1;
        }
        return g_shm->pixels[idx];
    }

    /* Fallback for legacy full canvas file */
    if (sv_read_canvas(last_seq, seq_changed) == 0 &&
        (g_canvas.hdr.mode == 1u || g_canvas.hdr.mode == 2u)) {
        if (out_seq) *out_seq = g_canvas.hdr.seq;
        return g_canvas.pixels;
    }
    return NULL;
}

static void sv_log(const char *fmt, ...)
{
    FILE *f = fopen(SV_LOG_PATH, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(f, "[sdr-view] ");
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

static long sv_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int sv_file_exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

/* Older menu builds support the default page via the existing flag. */
static void sv_open_menu(int key)
{
    if (g_menu_open) {
        g_menu_open(key);
        return;
    }
    int fd = open(SV_ANALOG_ON, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd >= 0) close(fd);
}

/* Discover exact 1920x1080 rw-s dmabuf mappings (matches analog-menu v0.3.0 safety rule) */
static int sv_find_surfaces(void)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    g_nsurf = 0;
    char line[512];
    while (fgets(line, sizeof line, f) && g_nsurf < SV_MAX_SURF) {
        if (!strstr(line, "dmabuf") && !strstr(line, "ion") && !strstr(line, "gralloc"))
            continue;
        unsigned long lo = 0, hi = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3) continue;
        if (perms[0] != 'r' || perms[1] != 'w') continue;
        size_t sz = (size_t)(hi - lo);
        if (sz != SV_FRAME_BYTES) continue; /* exact 1920x1080x4 only! */
        g_surfs[g_nsurf++] = (uint32_t *)(uintptr_t)lo;
    }
    fclose(f);
    return g_nsurf;
}

/* Under the push lock, where DJI's UI cannot be drawing its screen, and without other add-ons' sheets over it. */
static void sv_with_stock_ui(void (*cb)(void *))
{
    if (g_push_sync) {
        g_push_sync(cb, NULL);
    } else {
        cb(NULL);
        if (g_repush) g_repush();
    }
}

/* Both save DJI's screen from the buffer on display: the other one is a screen behind, with a menu that has just
 * closed for instance, and DJI's UI may show it before the backup is put back. */
static void sv_save_popup_cb(void *unused)
{
    (void)unused;
    const uint32_t *shown = sv_get_verified_active_surf();
    size_t row_bytes = (size_t)SV_POP_W * 4u;
    for (int i = 0; i < g_nsurf; i++) {
        if (!g_pop_bak[i]) {
            g_pop_bak[i] = (uint32_t *)malloc((size_t)SV_POP_W * (size_t)SV_POP_H * 4u);
        }
        if (!g_pop_bak[i]) continue;
        for (int y = 0; y < SV_POP_H; y++) {
            memcpy(g_pop_bak[i] + (size_t)y * (size_t)SV_POP_W,
                   (shown ? shown : g_surfs[i]) + (size_t)(SV_POP_Y + y) * (size_t)SV_FRAME_W + SV_POP_X,
                   row_bytes);
        }
        g_pop_have[i] = 1;
    }
}

static void sv_save_popup_bg(void)
{
    sv_with_stock_ui(sv_save_popup_cb);
}

static void sv_restore_popup_cb(void *unused)
{
    (void)unused;
    size_t row_bytes = (size_t)SV_POP_W * 4u;
    for (int i = 0; i < g_nsurf; i++) {
        if (!g_pop_have[i] || !g_pop_bak[i]) continue;
        for (int y = 0; y < SV_POP_H; y++) {
            memcpy(g_surfs[i] + (size_t)(SV_POP_Y + y) * (size_t)SV_FRAME_W + SV_POP_X,
                   g_pop_bak[i] + (size_t)y * (size_t)SV_POP_W,
                   row_bytes);
        }
        g_pop_have[i] = 0;
    }
}

static void sv_restore_popup_bg(void)
{
    sv_with_stock_ui(sv_restore_popup_cb);
}

/* 8 MB each: one does for every buffer when the one on display is known, and none stays after the picture. */
static void sv_save_video_cb(void *unused)
{
    (void)unused;
    const uint32_t *shown = sv_get_verified_active_surf();
    for (int i = 0; i < (shown ? 1 : g_nsurf); i++) {
        if (!g_vid_bak[i]) g_vid_bak[i] = (uint32_t *)malloc(SV_FRAME_BYTES);
        if (g_vid_bak[i]) memcpy(g_vid_bak[i], shown ? shown : g_surfs[i], SV_FRAME_BYTES);
    }
}

static void sv_save_video_bg(void)
{
    sv_with_stock_ui(sv_save_video_cb);
}

static void sv_restore_video_cb(void *unused)
{
    (void)unused;
    for (int i = 0; i < g_nsurf; i++) {
        const uint32_t *bak = g_vid_bak[i] ? g_vid_bak[i] : g_vid_bak[0];
        if (bak) memcpy(g_surfs[i], bak, SV_FRAME_BYTES);
    }
    for (int i = 0; i < SV_MAX_SURF; i++) {
        free(g_vid_bak[i]);
        g_vid_bak[i] = NULL;
    }
}

static void sv_restore_video_bg(void)
{
    __atomic_store_n(&g_on_layer, 0, __ATOMIC_RELEASE);
    if (g_ui_over_video) g_ui_over_video(0, 0);
    sv_with_stock_ui(sv_restore_video_cb);
    /* DJI's screen covers the video layer again, and its live view needs it. */
    vp_close();
    g_vp.retry_us = 0;
    sv_cores_from(0);
}

static void sv_free_backups(void)
{
    for (int i = 0; i < SV_MAX_SURF; i++) {
        free(g_pop_bak[i]); g_pop_bak[i] = NULL; g_pop_have[i] = 0;
        free(g_vid_bak[i]); g_vid_bak[i] = NULL;
    }
}

static int sv_read_popup(sv_popup_t *out)
{
    memset(out, 0, sizeof(*out));
    int fd = open(SV_POPUP_PATH, O_RDONLY);
    if (fd < 0) return 0;
    char buf[256];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return sv_parse_popup(buf, out);
}

/* Header-first canvas read: reads ONLY 64 bytes when seq is unchanged
 * (eliminating 307 MB/s of unnecessary tmpfs polling reads). */
static int sv_read_canvas(uint32_t last_seq, int *seq_changed)
{
    if (seq_changed) *seq_changed = 0;
    int fd = open(SV_CANVAS_PATH, O_RDONLY);
    if (fd < 0) return -1;
    sv_canvas_hdr_t hdr;
    ssize_t hn = read(fd, &hdr, sizeof(hdr));
    if (hn != (ssize_t)sizeof(hdr) ||
        hdr.magic != SV_CANVAS_MAGIC ||
        hdr.w != SV_CANVAS_W || hdr.h != SV_CANVAS_H) {
        close(fd);
        return -1;
    }
    if (last_seq != 0u && hdr.seq == last_seq && g_canvas.hdr.seq == last_seq) {
        g_canvas.hdr = hdr;
        close(fd);
        return 0;
    }
    size_t need = sizeof(g_canvas.pixels);
    size_t got = 0;
    uint8_t *dst = (uint8_t *)g_canvas.pixels;
    while (got < need) {
        ssize_t n = read(fd, dst + got, need - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got < need) return -1;
    g_canvas.hdr = hdr;
    if (seq_changed) *seq_changed = 1;
    return 0;
}

/* Minimal raw Linux input_event struct for BACK button handling */
struct sv_input_event {
    long tv_sec;
    long tv_usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

static const char *const SV_EV_PATHS[3] = {
    "/dev/input/event0", /* gpio_keys (ENTER, BACK) */
    "/dev/input/event2", /* ext_key (created ~4s after dji_glasses boot) */
    "/dev/input/event3"  /* omc_keys (5D joystick UP/DOWN/LEFT/RIGHT, created ~7s after boot!) */
};

static void sv_ensure_evfds(int *fds, int nfds)
{
    for (int i = 0; i < nfds; i++) {
        if (fds[i] >= 0) continue;
        int fd = open(SV_EV_PATHS[i], O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            fds[i] = fd;
            sv_log("opened %s (fd=%d)", SV_EV_PATHS[i], fd);
        }
    }
}

static void sv_poll_buttons(int *fds, int nfds,
                            long *back_down_ms, int *back_trig, int *back_in_menu,
                            long *up_down_ms, int *up_trig,
                            int video_active, int popup_active, int scanning,
                            int menu_open, long menu_closed_ms, int theirs)
{
    long now = sv_now_ms();
    int scan_card = scanning && !popup_active;
    popup_active |= scanning;
    menu_open |= theirs;        /* a menu of DJI's over the picture has the keys */
    for (int i = 0; i < nfds; i++) {
        if (fds[i] < 0) continue;
        struct sv_input_event ev;
        for (;;) {
            ssize_t n = read(fds[i], &ev, sizeof(ev));
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
                /* uinput device disconnected / recreated -> close so sv_ensure_evfds reopens */
                sv_log("closing %s after read errno=%d", SV_EV_PATHS[i], errno);
                close(fds[i]);
                fds[i] = -1;
                break;
            }
            if (n != (ssize_t)sizeof(ev)) break;
            if (ev.type != 1u) continue; /* EV_KEY */
            int available = !popup_active && !menu_open &&
                            (!menu_closed_ms || now - menu_closed_ms >= 350L);
            if (ev.code == TG_KEY_OK_CODE && ev.value == 1 && available && video_active)
                sv_open_menu(TG_KEY_OK_CODE);
            /* A Left that closes DJI's menu may reach us 50 ms after the UI went home. */
            if (ev.code == TG_KEY_LEFT_CODE && ev.value == 1 && available) {
                static long (*ui_home_ms)(void);
                if (!video_active && !ui_home_ms) ui_home_ms = (long (*)(void))dlsym(RTLD_DEFAULT, "odji_ui_home_ms");
                if (video_active || (ui_home_ms && ui_home_ms() >= 500L))
                    sv_open_menu(TG_KEY_LEFT_CODE);
            }
            /* Open on release, so a hold can still open the console. Never act on
             * a key pressed in another menu and released over the picture. */
            if (ev.code == TG_KEY_UP_CODE) {
                if (ev.value == 1) {
                    *up_down_ms = available ? now : 0;
                    *up_trig = 0;
                } else if (ev.value == 0) {
                    if (*up_down_ms && !*up_trig && available) {
                        if (now - *up_down_ms >= 600L) sv_open_menu(TG_KEY_LEFT_CODE);
                        else if (video_active) sv_open_menu(TG_KEY_UP_CODE);
                    }
                    *up_down_ms = 0;
                    *up_trig = 0;
                }
            }
            /* In addition to the contract Back key N3 also reports Escape. */
            if (ev.code == 1u || ev.code == TG_KEY_BACK_CODE) {
                if (ev.value == 1) {
                    *back_down_ms = now;
                    *back_trig = 0;
                    /* The release of a Back press inside a menu belongs to that menu. */
                    *back_in_menu = (menu_open || sv_file_exists(SV_ANALOG_ON)) ? 1 : 0;
                } else if (ev.value == 0) {
                    long held = (*back_down_ms > 0) ? (now - *back_down_ms) : 0;
                    /* The menu may already have closed on press before this worker polls. */
                    int cooled_down = (menu_closed_ms == 0L) || ((*back_down_ms - menu_closed_ms) >= 450L);
                    if (scan_card && !*back_trig && !*back_in_menu && !menu_open &&
                        held > 20L && held < 800L && g_menu_open)
                        g_menu_open(ODJI_SCAN_BACK);
                    /* A short Back selects Exit, without taking the picture away. */
                    if (!*back_trig && !*back_in_menu && cooled_down &&
                        held > 20L && held < 800L &&
                        !popup_active && !menu_open && !sv_file_exists(SV_ANALOG_ON)) {
                        if (video_active) sv_open_menu(TG_KEY_BACK_CODE);
                        /* Only the menu can check the receiver while HDZero is searching. */
                        else if (g_menu_open) g_menu_open(TG_KEY_BACK_CODE);
                    }
                    *back_down_ms = 0;
                    *back_trig = 0;
                    *back_in_menu = 0;
                }
            }
        }
    }
    if (*up_down_ms > 0 && !*up_trig && (now - *up_down_ms) >= 600L) {
        *up_trig = 1;
        if (!popup_active && !menu_open) sv_open_menu(TG_KEY_LEFT_CODE);
    }
    /* Secondary fallback: hold BACK (>= 1200 ms) toggles analog-on */
    if (*back_down_ms > 0 && !*back_trig && (now - *back_down_ms) >= 1200L) {
        *back_trig = 1;
        if (sv_file_exists(SV_ANALOG_ON)) {
            unlink(SV_ANALOG_ON);
            sv_log("long-press BACK -> closed analog-on");
        } else if (!*back_in_menu && !menu_open && video_active && !popup_active) {
            sv_open_menu(TG_KEY_LEFT_CODE);
        }
    }
}

static void *sv_worker_main(void *arg)
{
    (void)arg;
    int worker_rt = -1;
    __atomic_store_n(&g_sv_rt_want, 0, __ATOMIC_RELEASE);
    sv_apply_rt_mode(0, &worker_rt);
    sleep(3); /* allow dji_glasses + display-hook to settle */
    g_repush = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_display_hook_repush");
    g_push_sync = (int (*)(void (*)(void *), void *))dlsym(RTLD_DEFAULT, "odji_display_hook_push_sync");
    g_push_flip = (int (*)(void (*)(uint32_t *, int, void *), void *))dlsym(RTLD_DEFAULT, "odji_display_hook_push_flip");
    g_flip_gen_fn = (uint32_t (*)(void))dlsym(RTLD_DEFAULT, "odji_display_hook_flip_gen");
    g_stage_back = (int (*)(void (*)(uint32_t *, uint32_t, void *), void *))dlsym(RTLD_DEFAULT, "odji_display_hook_stage_back");
    if (!g_flip_gen_fn) g_stage_back = NULL;
    g_set_sdr_pre_push = (void (*)(void (*)(void)))dlsym(RTLD_DEFAULT, "odji_display_hook_set_sdr_pre_push");
    g_notify_analog_present = (void (*)(uint64_t, int, int, int))dlsym(RTLD_DEFAULT, "odji_display_hook_notify_analog_present");
    g_get_active_surf = (uint32_t *(*)(void))dlsym(RTLD_DEFAULT, "odji_display_hook_get_active_surface");
    g_ui_shown = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_ui_shown");
    g_ui_theirs = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_ui_theirs");
    g_ui_recording_s = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_ui_recording_s");
    g_ui_over_video = (void (*)(int, int))dlsym(RTLD_DEFAULT, "odji_ui_over_video");
    if (g_set_sdr_pre_push) {
        g_set_sdr_pre_push(sv_pre_push);
        sv_log("registered lock-free sdr pre-push hook (push_flip=%p push_sync=%p genlock=%p act=%p)",
               (void *)g_push_flip, (void *)g_push_sync, (void *)g_notify_analog_present, (void *)g_get_active_surf);
    }
    for (int b = 0; b < 2; b++) {
        if (posix_memalign((void **)&g_framebuf[b], 64, SV_FRAME_BYTES) != 0) g_framebuf[b] = NULL;
        if (posix_memalign((void **)&g_popup_fb[b], 64, (size_t)SV_POP_W * (size_t)SV_POP_H * 4u) != 0) g_popup_fb[b] = NULL;
    }
    sv_par_init();
    sv_resolve_menu_api();
    sv_resolve_battery_api();
    int ns = sv_find_surfaces();
    sv_log("online: surfaces=%d par3=%d repush=%p push_sync=%p fb0=%p fb1=%p",
           ns, g_par_alive, (void *)g_repush, (void *)g_push_sync, (void *)g_framebuf[0], (void *)g_framebuf[1]);

    int evfds[3] = { -1, -1, -1 };
    long last_ev_scan = 0;
    long back_down = 0;
    int back_trig = 0;
    int back_in_menu = 0;
    long up_down = 0;
    int up_trig = 0;
    uint32_t last_seq = 0;
    unsigned long last_menu_ver = 0;
    int was_menu_open = 0;
    long menu_closed_ms = 0;
    int scan_tick = 0;
    int popup_active = 0;
    int scanning = 0;
    int video_active = 0;
    unsigned long perf_frames = 0;
    long perf_sum_up_us = 0, perf_sum_menu_us = 0, perf_sum_dma_us = 0, perf_sum_repush_us = 0;
    long perf_sum_lat_us = 0, perf_lat_cnt = 0;
    long perf_max_tot_us = 0;
    long perf_win_start_us = sv_now_us();
    int prev_my0 = 0, prev_my1 = 0;
    int prev_dy1 = 0;
    int pillar_cleared = 0;
    uint32_t prev_layout_flags = 0xffffffffu;
    unsigned long last_stock_gen = 0;
    long last_hk_us = 0;
    int deferred = 0;
    unsigned priority = 0, submit_n = 0;
    uint64_t submit_sum = 0, submit_max = 0;
    long t_wake_us = 0;
    long perf_sum_wake_us = 0, perf_wake_cnt = 0, perf_sum_pre_us = 0, perf_pre_cnt = 0;
    unsigned long perf_seq_gaps = 0, perf_torn = 0;
    unsigned long perf_lat_hist[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    unsigned long perf_stock0 = __atomic_load_n(&g_stock_push_gen, __ATOMIC_RELAXED);
    unsigned long perf_pp0 = __atomic_load_n(&g_prepush_blits, __ATOMIC_RELAXED);
    unsigned long perf_ppus0 = __atomic_load_n(&g_prepush_us_sum, __ATOMIC_RELAXED);
    int32_t hud_sig_shown = -1000000;
    long last_frame_ms = 0L;
    int own_dvr = 0;

    while (g_run) {
        /* If a committed frame is waiting, present it FIRST and defer housekeeping syscalls
         * to <= 50 Hz so poll/stat overhead never adds wake-to-push jitter. */
        long hk_now_us = sv_now_us();
        int frame_pending = (video_active && !popup_active && sv_shm_mapped() &&
                             sv_pub_seq() != g_pub_seen);
        /* Never wait for a display callback. Defer a due poll at most once, to the next
         * strip or the existing 8 ms futex timeout, even under continuous publication. */
        const int poll_due = !frame_pending || hk_now_us - last_hk_us >= 20000L;
        deferred = !deferred && poll_due && frame_pending && g_on_layer && g_shm3 &&
                   fl_due(g_shm3, last_seq, (uint64_t)hk_now_us,
                          __atomic_load_n(&g_vp.next_us, __ATOMIC_RELAXED));
        priority += (unsigned)deferred;
        if (poll_due && !deferred) {
        last_hk_us = hk_now_us;
        long now = sv_now_ms();
        if ((evfds[0] < 0 || evfds[1] < 0 || evfds[2] < 0 || !g_menu_ver || !g_menu_composite) &&
            (now - last_ev_scan >= 300L)) {
            last_ev_scan = now;
            sv_ensure_evfds(evfds, 3);
            sv_resolve_menu_api();
        }
        /* Music's screens take these keys as well: LEFT in a film goes back 10 s. */
        int menu_open = sv_file_exists(SV_ANALOG_ON) || sv_file_exists(SV_MUSIC_ON);
        if (was_menu_open && !menu_open) {
            menu_closed_ms = now;
        }
        was_menu_open = menu_open;

        sv_poll_buttons(evfds, 3, &back_down, &back_trig, &back_in_menu,
                        &up_down, &up_trig,
                        video_active, popup_active, scanning, menu_open, menu_closed_ms,
                        g_on_layer && g_ui_theirs && g_ui_theirs());

        if (g_nsurf == 0 && (++scan_tick % 20) == 0) {
            sv_find_surfaces();
        }

        /* 1. Highest priority: volatile RF setup / revert status popup */
        sv_popup_t pop;
        if (g_nsurf > 0 && sv_read_popup(&pop)) {
            scanning = 0;
            if (video_active) {
                __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_valid, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_direct_live, 0, __ATOMIC_RELEASE);
                if (g_notify_analog_present) g_notify_analog_present(0ULL, 0, 0, 0);
                sv_restore_video_bg();
                video_active = 0;
                last_seq = 0;
                last_menu_ver = 0;
                prev_my0 = prev_my1 = 0;
            }
            if (!popup_active) {
                sv_save_popup_bg();
                popup_active = 1;
            }
            /* Render popup into lock-free back buffer (zero DMA-BUF reads!), then sync push */
            int pback = (__atomic_load_n(&g_popup_front, __ATOMIC_ACQUIRE) ^ 1) & 1;
            if (g_popup_fb[pback] && g_pop_have[0] && g_pop_bak[0]) {
                /* The opaque card covers the complete buffer. Keep the backup for dismissal only. */
                sv_draw_popup(g_popup_fb[pback], SV_POP_W, SV_POP_H, &pop);
                __atomic_store_n(&g_popup_front, pback, __ATOMIC_RELEASE);
                __atomic_store_n(&g_popup_ready, 1, __ATOMIC_RELEASE);
                if (g_push_sync) {
                    g_push_sync(sv_sync_popup_cb, g_popup_fb[pback]);
                } else {
                    sv_sync_popup_cb(g_popup_fb[pback]);
                    if (g_repush) g_repush();
                }
            } else {
                for (int i = 0; i < g_nsurf; i++) {
                    sv_draw_popup(g_surfs[i], SV_FRAME_W, SV_FRAME_H, &pop);
                }
                if (g_repush) g_repush();
            }
            usleep(30000); /* 33 Hz smooth progress bar update */
            continue;
        } else if (popup_active) {
            __atomic_store_n(&g_popup_ready, 0, __ATOMIC_RELEASE);
            sv_restore_popup_bg();
            popup_active = 0;
        }

        /* 2. Explicitly disabled -> restore stock surface */
        if (sv_file_exists(SV_DISABLE_FLAG)) {
            if (video_active) {
                __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_valid, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_fb_direct_live, 0, __ATOMIC_RELEASE);
                if (g_notify_analog_present) g_notify_analog_present(0ULL, 0, 0, 0);
                sv_restore_video_bg();
                video_active = 0;
                last_seq = 0;
                last_menu_ver = 0;
                prev_my0 = prev_my1 = 0;
            }
            usleep(50000);
            continue;
        }
        } /* housekeeping gate */

        /* 3. Live full-screen 3x NEON Analog FPV video from zero-copy mmap() SHM
         *    + 3-thread dirty-band beam-racing blit + lock-free menu compositing */
        int seq_changed = 0;
        uint32_t cur_seq = 0;
        uint64_t frame_ts_us = 0ULL;
        uint32_t shm_flags = 8u;
        g3h_params_t hud_params;
        int dirty_y0 = 0, dirty_y1 = (int)SV_CANVAS_H;
        const uint32_t *src_px = (g_nsurf > 0 && g_framebuf[0] && g_framebuf[1])
                                     ? sv_poll_video(last_seq, &cur_seq, &frame_ts_us,
                                                     &dirty_y0, &dirty_y1, &shm_flags,
                                                     &hud_params, &seq_changed)
                                     : NULL;
        if (src_px) {
            own_dvr = hud_params.recording;
            const int rec_s = !own_dvr && g_ui_recording_s ? g_ui_recording_s() : -1;
            if (rec_s >= 0) {
                hud_params.recording = 1;
                hud_params.dvr_sec = (uint32_t)rec_s;
            }
        }
        /* Frozen daemon: poll still returns the last slot, so require a new commit_seq.
         * Longer window + menu exemption so a brief commit pause never tears live video
         * down (O03: that unmapped shm, hid the menu and double-blanked the panel). */
        /* A menu that has just closed is taken off the picture first: closing it removes that file. */
        int stale = video_active && !seq_changed && (g_menu_ver ? g_menu_ver() : 0UL) == last_menu_ver &&
                    sv_now_ms() - last_frame_ms >= 2000L && !sv_file_exists(SV_ANALOG_ON);
        if (src_px && (video_active ? !stale : seq_changed)) {
            /* The daemon hides the menu during a scan. The first picture
             * afterwards can return a console-initiated search to its grid. */
            int scan = (g_shm3 ? g_shm3->mode : g_shm ? g_shm->mode : g_canvas.hdr.mode) == 2u;
            if (scanning && !scan && g_menu_open) g_menu_open(0);
            scanning = scan;
            if (seq_changed || !g_cur_scl) last_frame_ms = sv_now_ms(); /* UI cards: commit-driven, exempt */
            /* +-1 dB hysteresis: RSSI jitter must not re-render HUD sprite every field */
            if (hud_params.sig_db - hud_sig_shown <= 1 && hud_sig_shown - hud_params.sig_db <= 1)
                hud_params.sig_db = hud_sig_shown;
            else
                hud_sig_shown = hud_params.sig_db;
            int hud_done = 0;
            if (!video_active) {
                pthread_mutex_lock(&g_hud_mtx);
                g3h_update_cache(&g_hud_cache, &hud_params);
                pthread_mutex_unlock(&g_hud_mtx);
                hud_done = 1;
                sv_save_video_bg();
                video_active = 1;
                __atomic_store_n(&g_video_live, 1, __ATOMIC_RELEASE);
                last_seq = 0;
                last_menu_ver = 0;
                seq_changed = 1;
                dirty_y0 = 0;
                dirty_y1 = (int)SV_CANVAS_H;
                pillar_cleared = 0;
                prev_layout_flags = 0xffffffffu;
                g_last_blit_surf = NULL;
                prev_my0 = prev_my1 = 0;
                prev_dy1 = 0;
                last_stock_gen = __atomic_load_n(&g_stock_push_gen, __ATOMIC_RELAXED);
                perf_win_start_us = sv_now_us();
                perf_frames = 0;
                priority = submit_n = 0;
                submit_sum = submit_max = 0;
            }
            unsigned long cur_menu_ver = g_menu_ver ? g_menu_ver() : 0UL;
            if (!seq_changed && g_on_layer) {
                fl_stage(g_shm3, (uint64_t)sv_now_us());
            } else if (!seq_changed && video_active && g_cur_scl && cur_menu_ver == 0UL && prev_my1 == 0) {
                sv_try_stage(shm_flags); /* scale decoded strips 0..2 into back buffer now */
            }
            if (seq_changed || cur_menu_ver != last_menu_ver) {
                if (perf_frames == 0UL) perf_win_start_us = sv_now_us();
                int menu_just_toggled = ((cur_menu_ver != 0UL) != (last_menu_ver != 0UL));
                /* SHM3 rows take the menu like the HUD (one pass, real-time priority): the composited
                 * framebuffer path below ran at about 21 fps on an N3. Any menu change repaints. */
                int fuse = g_cur_scl && g_menu_layer && g_menu_blend;
                const int menu_changed = cur_menu_ver != last_menu_ver;
                int repaint = fuse && (menu_changed || prev_my1 != 0);
                __atomic_store_n(&g_ml.px, fuse && cur_menu_ver != 0UL ? g_menu_layer(&g_ml.y0, &g_ml.y1, &g_ml.x0, &g_ml.x1) : NULL,
                                 __ATOMIC_RELEASE);   /* DJI's UI thread reads it with its bounds */
                uint32_t seq_gap = (last_seq != 0u && cur_seq > last_seq) ? (cur_seq - last_seq) : 1u;
                last_seq = cur_seq;
                last_menu_ver = cur_menu_ver;

                long t0 = sv_now_us();
                long t1 = t0, t2 = t0, t3 = t0;
                int used_single = 0;
                const int nv12 = g_cur_scl && (g_shm3->slot[g_cur_slot].fmt & SHM3_FMT_NV12);
                const int was_on_layer = g_on_layer;
                const uint32_t before = g_vp.seq;
                const int on_layer = fuse && sv_show_on_layer(seq_changed);
                if (was_on_layer && !on_layer) {
                    __atomic_store_n(&g_on_layer, 0, __ATOMIC_RELEASE);
                    sv_cores_from(0);
                    repaint = fuse;
                    pillar_cleared = 0;
                }
                if (nv12 && !on_layer && (seq_changed || was_on_layer))
                    hdz_argb(g_nv12_argb, (const uint8_t *)g_shm3->pixels[g_cur_slot], VP_SRC_W, VP_SRC_H, VP_SRC_H);
                if (on_layer) {
                    t1 = sv_now_us();
                    /* Successful field submissions only, before HUD work. Scanout comes later. */
                    if (!nv12 && seq_changed && g_vp.seq != before && frame_ts_us && (uint64_t)t1 >= frame_ts_us) {
                        const uint64_t elapsed = (uint64_t)t1 - frame_ts_us;
                        submit_n++;
                        submit_sum += elapsed;
                        if (elapsed > submit_max) submit_max = elapsed;
                    }
                    if (!was_on_layer) {
                        sv_cores_from(nv12);
                        __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
                        __atomic_store_n(&g_fb_direct_live, 1, __ATOMIC_RELEASE);
                        __atomic_store_n(&g_on_layer, 1, __ATOMIC_RELEASE);
                    }
                    sv_apply_rt_mode(1, &worker_rt);
                    sv_update_clear_layer(!was_on_layer || menu_changed);
                    t2 = t3 = sv_now_us();
                } else if (fuse || (cur_menu_ver == 0UL && prev_my1 == 0 && seq_changed && !menu_just_toggled)) {
                    const int rt = g_shm3 && g_shm3->source == SHM3_SOURCE_HDZERO ? SV_RT_HDZERO : 1;
                    __atomic_store_n(&g_sv_rt_want, rt, __ATOMIC_RELEASE);
                    sv_apply_rt_mode(rt, &worker_rt);
                    __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_fb_direct_live, 1, __ATOMIC_RELEASE);
                    sv_direct_ctx_t dctx;
                    dctx.src_px = src_px;
                    dctx.dirty_y0 = dirty_y0;
                    dctx.dirty_y1 = dirty_y1;
                    dctx.extra_y0 = 0;
                    dctx.extra_y1 = 0;
                    if (seq_gap == 2u) {
                        if (prev_dy1 > 0 && prev_dy1 < dirty_y0) {
                            dctx.dirty_y0 = prev_dy1;
                        } else if (prev_dy1 > 0 && prev_dy1 < (int)SV_CANVAS_H && dirty_y0 == 0) {
                            dctx.extra_y0 = prev_dy1;
                            dctx.extra_y1 = (int)SV_CANVAS_H;
                        } else {
                            dctx.dirty_y0 = 0;
                            dctx.dirty_y1 = (int)SV_CANVAS_H;
                        }
                    } else if (seq_gap > 2u) {
                        dctx.dirty_y0 = 0;
                        dctx.dirty_y1 = (int)SV_CANVAS_H;
                    }
                    if (repaint) {
                        dctx.dirty_y0 = dctx.extra_y0 = dctx.extra_y1 = 0;
                        dctx.dirty_y1 = (int)SV_CANVAS_H;
                        pillar_cleared = 0;   /* the rail reaches into the right bar */
                        prev_my0 = prev_my1 = 0;
                    }
                    uint32_t layout_flags = (shm_flags & (1u | 16u | 32u | 64u | (3u << 10) | (1u << 15) | (3u << 16))) |
                                            (g_shm3 ? ((g_shm3->scaler_mode & 3u) << 24) : 0u);
                    if (layout_flags != prev_layout_flags) {
                        pillar_cleared = 0;
                        prev_layout_flags = layout_flags;
                    }
                    dctx.shm_flags = shm_flags;
                    dctx.pillar_cleared = &pillar_cleared;
                    dctx.used_single = 0;
                    dctx.blit_end_us = t0;
                    dctx.scl = g_cur_scl;
                    dctx.stage_y0 = 0;
                    dctx.stage_surf = NULL;
                    dctx.stage_fgen = 0u;
                    dctx.staged_used = 0;
                    if (!repaint && !g_ml.px && sv_stage_matches_commit()) {
                        dctx.stage_y0 = g_stc.done;
                        dctx.stage_surf = g_stc.surf;
                        dctx.stage_fgen = g_stc.fgen;
                    }
                    memset(&g_stc, 0, sizeof g_stc);
                    if (g_push_flip) {
                        const long fts = g_shm3 ? (long)g_shm3->frame_ts_us : 0L;   /* the commit shown now */
                        g_push_flip(sv_sync_direct_flip_cb, &dctx);
                        if (fts) {   /* [lat] every 256 flips: daemon commit -> flip returned, and DJI's push_frame */
                            static long s_c2f, s_push, s_max;
                            static int s_n;
                            const long tf = sv_now_us(), c2f = tf - fts;
                            s_c2f += c2f;
                            s_push += tf - dctx.blit_end_us;
                            if (c2f > s_max) s_max = c2f;
                            if (++s_n == 256) {
                                sv_log("[lat] buf2flip_us=%ld (max %ld) push_us=%ld over %d flips",
                                       s_c2f / s_n, s_max, s_push / s_n, s_n);
                                s_c2f = s_push = s_max = 0;
                                s_n = 0;
                            }
                        }
                    } else if (g_push_sync) {
                        g_push_sync(sv_sync_direct_cb, &dctx);
                    } else {
                        sv_sync_direct_cb(&dctx);
                        if (g_repush) g_repush();
                    }
                    used_single = dctx.used_single;
                    if (dctx.staged_used) __atomic_add_fetch(&g_staged_commits, 1UL, __ATOMIC_RELAXED);
                    if (g_cur_scl && g_last_blit_surf)
                        sv_black_probe(g_last_blit_surf, g_cur_scl, dctx.staged_used ? 1 : 0);
                    prev_dy1 = dirty_y1;
                    t1 = t2 = t3 = (dctx.blit_end_us >= t0) ? dctx.blit_end_us : sv_now_us();
                } else {
                    __atomic_store_n(&g_sv_rt_want, 0, __ATOMIC_RELEASE);
                    sv_apply_rt_mode(0, &worker_rt);
                    pillar_cleared = 0;
                    int front = __atomic_load_n(&g_fb_front, __ATOMIC_ACQUIRE) & 1;
                    int back = front ^ 1;
                    uint32_t *dst_fb = g_framebuf[back];
                    unsigned long cur_stock_gen = __atomic_load_n(&g_stock_push_gen, __ATOMIC_RELAXED);
                    int stock_ticked = (cur_stock_gen != last_stock_gen);
                    last_stock_gen = cur_stock_gen;

                    const sv_scaler_t *mscl = NULL;
                    if (g_cur_scl && g_shm3) {
                        sv_scaler_prepare(&g_scl_menu, g_shm3, g_cur_slot, shm_flags);
                        mscl = &g_scl_menu;
                    }
                    sv_up_par_t upctx = { dst_fb, src_px, mscl };
                    sv_par_dispatch(0, (int)SV_CANVAS_H, sv_up_par_slice, &upctx, 0);
                    pthread_mutex_lock(&g_hud_mtx);
                    if (mscl) g3h_blend_band_inplace(&g_hud_cache, dst_fb, 0, (int)SV_FRAME_H);
                    else      g3h_composite_band(&g_hud_cache, &dst_fb, 1, src_px, 0, (int)SV_CANVAS_H);
                    pthread_mutex_unlock(&g_hud_mtx);
                    t1 = sv_now_us();

                    int mx = 0, my = 0, mw = 0, mh = 0;
                    int menu_drawn = 0;
                    int new_my0 = 0, new_my1 = 0;
                    if (cur_menu_ver != 0UL && g_menu_composite_rect) {
                        if (g_menu_composite_rect(dst_fb, SV_FRAME_W, &mx, &my, &mw, &mh)) {
                            new_my0 = my < 0 ? 0 : my;
                            new_my1 = my + mh > SV_FRAME_H ? SV_FRAME_H : my + mh;
                            menu_drawn = 1;
                        }
                    } else if (cur_menu_ver != 0UL && g_menu_composite) {
                        if (g_menu_composite(dst_fb, SV_FRAME_W)) {
                            new_my0 = 0;
                            new_my1 = SV_FRAME_H;
                            menu_drawn = 1;
                        }
                    }
                    t2 = sv_now_us();

                    /* Publish completed frame atomically BEFORE DMA-BUF copy so sv_pre_push()
                     * immediately sees the fresh composited frame with ZERO locks! */
                    __atomic_store_n(&g_fb_front, back, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_fb_has_menu, menu_drawn, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_fb_direct_live, menu_drawn ? 0 : 1, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_fb_valid, 1, __ATOMIC_RELEASE);

                    /* Choose DMA-BUF copy span */
                    int copy_y0 = 0, copy_y1 = SV_FRAME_H;
                    if (!seq_changed && !menu_just_toggled && !stock_ticked &&
                        prev_my1 > prev_my0 && new_my1 > new_my0) {
                        copy_y0 = (new_my0 < prev_my0) ? new_my0 : prev_my0;
                        copy_y1 = (new_my1 > prev_my1) ? new_my1 : prev_my1;
                    }
                    prev_my0 = new_my0;
                    prev_my1 = new_my1;

                    sv_copy_ctx_t cctx;
                    cctx.src = dst_fb;
                    cctx.surfs = g_surfs;
                    cctx.nsurf = g_nsurf;
                    cctx.y0 = copy_y0;
                    cctx.y1 = copy_y1;
                    cctx.used_single = 0;
                    if (g_push_flip) {
                        g_push_flip(sv_sync_copy_flip_cb, &cctx);
                    } else if (g_push_sync) {
                        g_push_sync(sv_sync_copy_cb, &cctx);
                    } else {
                        sv_sync_copy_cb(&cctx);
                        if (g_repush) g_repush();
                    }
                    used_single = cctx.used_single;
                    t3 = sv_now_us();
                }
                long t4 = sv_now_us();
                if (g_notify_analog_present) {
                    /* Only drive OLED genlock phase slew when CVBS sync is genuinely locked! */
                    g_notify_analog_present((uint64_t)t4,
                                            (shm_flags & 4u) ? 1 : 0,
                                            1,
                                            ((shm_flags & 8u) && hud_params.cvbs_ok) ? 1 : 0);
                }

                long tot = t4 - t0;
                perf_sum_up_us += (t1 - t0);
                perf_sum_menu_us += (t2 - t1);
                perf_sum_dma_us += (t3 - t2);
                perf_sum_repush_us += (t4 - t3);
                if (frame_ts_us > 0ULL && (uint64_t)t4 >= frame_ts_us) {
                    long lat = (long)((uint64_t)t4 - frame_ts_us);
                    if (lat < 500000L) {
                        perf_sum_lat_us += lat; perf_lat_cnt++;
                        int hb = (lat < 2000L) ? 0 : (lat < 4000L) ? 1 : (lat < 6000L) ? 2 :
                                 (lat < 8000L) ? 3 : (lat < 12000L) ? 4 : (lat < 16000L) ? 5 :
                                 (lat < 25000L) ? 6 : 7;
                        perf_lat_hist[hb]++;
                    }
                }
                if (t_wake_us > 0L && t0 >= t_wake_us && t0 - t_wake_us < 100000L) {
                    perf_sum_pre_us += t0 - t_wake_us; perf_pre_cnt++;
                    if (frame_ts_us > 0ULL && (uint64_t)t_wake_us >= frame_ts_us &&
                        (uint64_t)t_wake_us - frame_ts_us < 100000ULL) {
                        perf_sum_wake_us += (long)((uint64_t)t_wake_us - frame_ts_us); perf_wake_cnt++;
                    }
                }
                t_wake_us = 0L;
                if (seq_gap > 1u) perf_seq_gaps += seq_gap - 1u;
                if (seq_changed && g_shm &&
                    __atomic_load_n(&g_shm->seq, __ATOMIC_ACQUIRE) - cur_seq >= 2u) {
                    perf_torn++;
                }
                if (seq_changed && g_shm3 &&
                    __atomic_load_n(&g_shm3->slot[g_cur_slot].gen, __ATOMIC_ACQUIRE) != g_cur_gen) {
                    perf_torn++;
                }
                if (tot > perf_max_tot_us) perf_max_tot_us = tot;
                if (++perf_frames >= 120UL) {
                    static char perf_msg[512];
                    long win_us = t4 - perf_win_start_us;
                    long fps_x10 = (win_us > 0) ? (1200000000L / win_us) : 0L;
                    long avg_lat = perf_lat_cnt ? (perf_sum_lat_us / perf_lat_cnt) : 0L;
                    static const int hb_ms[8] = { 2, 4, 6, 8, 12, 16, 25, 999 };
                    unsigned long p95_need = (unsigned long)perf_lat_cnt - (unsigned long)perf_lat_cnt / 20UL;
                    unsigned long acc = 0UL;
                    int p95_ms = 0;
                    for (int k = 0; k < 8; k++) {
                        acc += perf_lat_hist[k];
                        if (acc >= p95_need && perf_lat_cnt > 0) { p95_ms = hb_ms[k]; break; }
                    }
                    unsigned long st_now = __atomic_load_n(&g_stock_push_gen, __ATOMIC_RELAXED);
                    unsigned long pp_now = __atomic_load_n(&g_prepush_blits, __ATOMIC_RELAXED);
                    unsigned long ppus_now = __atomic_load_n(&g_prepush_us_sum, __ATOMIC_RELAXED);
                    unsigned long pp_n = pp_now - perf_pp0;
                    long stock_x10 = (win_us > 0) ? (long)((st_now - perf_stock0) * 10000000UL / (unsigned long)win_us) : 0L;
                    const int used = snprintf(perf_msg, sizeof perf_msg, "perf (120f, %ld.%ldfps, shm->oled=%ldus p95<%dms, menu=%d, surfs=%d, 1surf=%d): up=%ldus menu=%ldus dma=%ldus repush=%ldus max=%ldus | wake=%ldus pre=%ldus gaps=%lu torn=%lu stock=%ld.%ld/s prepush=%lu(%ldus) staged=%lu shm=%d blk=%lu/%lu/%lu/%lu stk=%lu layer=%s skipped=%lu",
                           fps_x10 / 10L, fps_x10 % 10L, avg_lat, p95_ms,
                           cur_menu_ver != 0UL ? 1 : 0, g_nsurf, used_single,
                           perf_sum_up_us / 120L, perf_sum_menu_us / 120L,
                           perf_sum_dma_us / 120L, perf_sum_repush_us / 120L,
                           perf_max_tot_us,
                           perf_wake_cnt ? perf_sum_wake_us / perf_wake_cnt : 0L,
                           perf_pre_cnt ? perf_sum_pre_us / perf_pre_cnt : 0L,
                           perf_seq_gaps, perf_torn, stock_x10 / 10L, stock_x10 % 10L,
                           pp_n, pp_n ? (long)((ppus_now - perf_ppus0) / pp_n) : 0L,
                           __atomic_exchange_n(&g_staged_commits, 0UL, __ATOMIC_RELAXED),
                           g_shm3 ? 3 : (g_shm ? 2 : 0),
                           __atomic_exchange_n(&g_blk_ev[0], 0UL, __ATOMIC_RELAXED),
                           __atomic_exchange_n(&g_blk_ev[1], 0UL, __ATOMIC_RELAXED),
                           __atomic_exchange_n(&g_blk_ev[2], 0UL, __ATOMIC_RELAXED),
                           __atomic_exchange_n(&g_blk_ev[3], 0UL, __ATOMIC_RELAXED),
                           __atomic_exchange_n(&g_stock_through, 0UL, __ATOMIC_RELAXED),
                           g_on_layer ? "video" : "ui", g_vp.skipped);
                    if (submit_n && used > 0 && (size_t)used < sizeof perf_msg)
                        snprintf(perf_msg + used, sizeof perf_msg - (size_t)used,
                                 " priority=%u submit_n=%u submit_avg_us=%llu submit_max_us=%llu",
                                 priority, submit_n, (unsigned long long)(submit_sum / submit_n), (unsigned long long)submit_max);
                    priority = submit_n = 0;
                    submit_sum = submit_max = 0;
                    g_vp.skipped = 0UL;
                    pthread_t lt;
                    if (pthread_create(&lt, NULL, sv_log_thr, perf_msg) == 0) pthread_detach(lt);
                    perf_frames = 0;
                    perf_sum_up_us = perf_sum_menu_us = perf_sum_dma_us = perf_sum_repush_us = 0;
                    perf_sum_lat_us = perf_lat_cnt = 0;
                    perf_max_tot_us = 0;
                    perf_win_start_us = t4;
                    perf_sum_wake_us = perf_wake_cnt = perf_sum_pre_us = perf_pre_cnt = 0;
                    perf_seq_gaps = perf_torn = 0UL;
                    for (int k = 0; k < 8; k++) perf_lat_hist[k] = 0UL;
                    perf_stock0 = st_now; perf_pp0 = pp_now; perf_ppus0 = ppus_now;
                }
            }
            if (!hud_done && pthread_mutex_trylock(&g_hud_mtx) == 0) {
                g3h_update_cache(&g_hud_cache, &hud_params);
                pthread_mutex_unlock(&g_hud_mtx);
            }
        } else if (video_active && !sv_shm_mapped()) {
            scanning = 0;
            /* Daemon left analog (shm unmapped): full teardown, and tell display_hook
             * analog ended so it restores stock panel timing. */
            __atomic_store_n(&g_fb_valid, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&g_fb_direct_live, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
            if (g_notify_analog_present) g_notify_analog_present(0ULL, 0, 0, 0);
            sv_restore_video_bg();
            sv_unmap_shm();
            video_active = 0;
            __atomic_store_n(&g_sv_rt_want, 0, __ATOMIC_RELEASE);
            sv_apply_rt_mode(0, &worker_rt);
            last_seq = 0;
            last_menu_ver = 0;
            prev_my0 = prev_my1 = 0;
        } else if (video_active && stale) {
            /* Frozen daemon but still mapped: keep it mapped and video_active=1 so the menu
             * and BACK/ENTER keep working and the panel stays at 100 Hz (no stock double
             * blank). The last frame stays frozen on screen; just stop calling it live. */
            __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
        }
        /* HDZero's status screen comes once: no next picture brings what changes beside it, such as the battery. */
        if (src_px && !seq_changed && g_on_layer) {
            if (stale && pthread_mutex_trylock(&g_hud_mtx) == 0) {
                g3h_update_cache(&g_hud_cache, &hud_params);
                pthread_mutex_unlock(&g_hud_mtx);
            }
            if (g_hud_drawn != g_hud_cache.changes || g_ui_was_shown != sv_ui_shown()) sv_update_clear_layer(0);
        }
        if (g_ui_over_video) g_ui_over_video(video_active && g_on_layer, own_dvr);

        if (video_active && sv_shm_mapped()) {
            /* A single wake can cover the commit and the next strip. Scale that strip
             * before the next sleep, unless a newer publication will wake us anyway. */
            if (seq_changed && g_on_layer && g_shm3 && g_shm3->source == SHM3_SOURCE_ANALOG &&
                __atomic_load_n(&g_shm3->build_slot, __ATOMIC_ACQUIRE) != g_cur_slot &&
                sv_pub_seq() == g_pub_seen)
                fl_stage(g_shm3, (uint64_t)sv_now_us());
            /* Cross-process FUTEX_WAIT on publish word (SHM3 pub_seq / SHM2 seq). */
#ifdef SYS_futex
            struct timespec fts = { 0, 8000000L };
            long fr = syscall(SYS_futex, (uint32_t *)sv_pub_word(), SV_FUTEX_WAIT, g_pub_seen, &fts, NULL, 0);
            t_wake_us = sv_now_us();
            if (fr < 0 && errno != EAGAIN && errno != ETIMEDOUT && errno != EINTR) {
                usleep(500);
            }
#else
            usleep(500);
#endif
        } else {
            usleep(8000);
        }
    }

    __atomic_store_n(&g_video_live, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fb_valid, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fb_has_menu, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fb_direct_live, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_popup_ready, 0, __ATOMIC_RELEASE);
    if (g_notify_analog_present) g_notify_analog_present(0ULL, 0, 0, 0);
    sv_par_shutdown();
    sv_unmap_shm();
    if (g_set_sdr_pre_push) g_set_sdr_pre_push(NULL);
    if (popup_active) sv_restore_popup_bg();
    if (video_active) sv_restore_video_bg();
    sv_free_backups();
    for (int b = 0; b < 2; b++) {
        free(g_framebuf[b]); g_framebuf[b] = NULL;
        free(g_popup_fb[b]); g_popup_fb[b] = NULL;
    }
    for (int i = 0; i < 3; i++) {
        if (evfds[i] >= 0) close(evfds[i]);
    }
    return NULL;
}

static int sv_is_ui(void)
{
    char comm[32] = {0};
    FILE *f = fopen("/proc/self/comm", "r");
    if (!f) return 0;
    if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
    fclose(f);
    return strstr(comm, "dji_glasses") != NULL;
}

static int sv_init(void)
{
    if (!sv_is_ui()) return 0;
    sv_log("init: AnalG3N v" ANALG3N_VERSION);
    g_run = 1;
    if (pthread_create(&g_worker, NULL, sv_worker_main, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    return 0;
}

static void sv_exit(void)
{
    if (g_run) {
        g_run = 0;
        pthread_join(g_worker, NULL);
    }
}

static const odji_mod_t g_mod = {
    .name        = "sdr-view",
    .version     = ANALG3N_VERSION,
    .api_version = ODJI_MOD_API_VERSION,
    .init        = sv_init,
    .exit        = sv_exit,
    .register_menu = NULL,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void)
{
    return &g_mod;
}

#endif /* ODJI_SDR_VIEW_TEST */
