/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * hdzero_view — HDZero 5.8 GHz digital FPV receiver & band scanner for DJI Goggles 3 (tinkerglass).
 *
 * Modes:
 *   hdzero_view -f <mhz> [--engine hook|s2] [--band auto|narrow|wide] [--gain <db>] [--osd 0|1]
 *       Opens a full-screen VIDEO0 display immediately, loads the Sparrow2 receive hook,
 *       tunes to <mhz>, streams 20.48 MS/s IQ44, decodes HDZero OFDM to NV12, and listens
 *       to BACK (exit) and UP (quick bar).
 *   hdzero_view scan [--gain <db>] [--out <scan-results.txt>]
 *       Sweeps every HDZero channel the Sparrow2 can tune (hdz_channels.h), measures RF power & HDZero
 *       OFDM cyclic-prefix correlation, and writes scan-results.txt.
 *   hdzero_view --replay <file.cs16 | HDZ_DUMP file> [--rate <hz>] [--band narrow|wide] [--offset <hz>] [--ppm <out.ppm>]
 *       A file of the radio's frames (HDZ_DUMP=<file> on a live run, or test_hdz_e2e's) goes the live path.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sched.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "tg_contract.h"
#include "tg_hdzero_contract.h"
#include "tg_radio.h"
#include "tg_status.h"

#include "cpu_radio.h"
#include "hdz_blocks.h"
#include "hdz_channels.h"
#include "hdz_frontend.h"
#include "hdz_hud.h"
#include "hdz_iq.h"
#include "hud.h"
#include "later.h"
#include "load.h"
#include "radio.h"
#include "s2_radio.h"
#include "../s2_levels.h"
#include "screen.h"
#include "settings.h"
#include "../guard.h"
#include "scale.h"
#include "strips.h"
#include "retry.h"
#include "decode.h"
#include "../channel_conf.h"
#include "../quickbar.h"

static volatile int g_stop = 0;
static volatile sig_atomic_t g_terminating;
static int g_target = -1, g_current = -1, g_search;

static void on_sig(int sig) {
    if (sig == SIGTERM) g_terminating = 1;
    g_stop = 1;
}

static int screen_wait_cb(void) {
    return g_stop ? 0 : 1;
}

/* ---- Input thread: BACK exits, UP opens the receiver quick bar ---- */
static pthread_t g_key_th;
static int g_key_started = 0;
static int g_key_error;

/* Ignore key presses while DJI menus, system panels, or a tinkerglass popup hold focus. */
static int buttons_taken(void) {
    const char *root = getenv("TG_RUN_ROOT");
    char p[256];
    if (!root || !*root) root = TG_PATH_RUN;
    snprintf(p, sizeof p, "%s/%s", root, TG_FILE_UI_BUSY);
    if (access(p, F_OK) == 0) return 1;
    snprintf(p, sizeof p, "%s/%s", root, TG_FILE_POPUP_LOCK);
    int fd = open(p, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    int held = flock(fd, LOCK_SH | LOCK_NB) != 0;
    close(fd);
    return held;
}

/* Let the popup own its input queue. Return a selection to this viewer
 * only, without persisting a pending command across a restart. */
static void quickbar(void) {
    int index = __atomic_load_n(&g_current, __ATOMIC_ACQUIRE);
    if (index < 0) return;
    char freq[16];
    snprintf(freq, sizeof freq, "%d", HDZ_CH[index].freq_mhz);
    pid_t owner = getpid(), child = fork();
    if (child < 0) return;
    if (!child) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != owner) _exit(1);
        execl(TG_PATH_CURRENT TG_HDZERO_QUICKBAR, "quickbar", freq, (char *)NULL);
        _exit(1);
    }
    int status = 0;
    while (!g_stop) {
        pid_t done = waitpid(child, &status, WNOHANG);
        if (done == child) {
            if (!WIFEXITED(status)) return;
            int code = WEXITSTATUS(status);
            if (code == HDZ_EXIT || code == HDZ_SEARCH) {
                g_search = code == HDZ_SEARCH;
                g_stop = 1;
            } else if (code >= HDZ_TUNE && code < HDZ_TUNE + HDZ_NUM_CH)
                __atomic_store_n(&g_target, code - HDZ_TUNE, __ATOMIC_RELEASE);
            return;
        }
        if (done < 0 && errno != EINTR) return;
        usleep(25000);
    }
    kill(child, SIGTERM);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
}

static int retune(int *channel, int *mhz) {
    int next = __atomic_exchange_n(&g_target, -1, __ATOMIC_ACQUIRE);
    if (next < 0 || next == *channel) return 0;
    *channel = next;
    *mhz = HDZ_CH[next].freq_mhz;
    if (hdz_save_channel(*mhz) < 0) fprintf(stderr, "hdzero: could not remember channel\n");
    return 1;
}

static void *key_thread(void *arg) {
    int fd_b = (int)(intptr_t)arg;
    int fd_u = !strcmp(TG_KEY_BACK_DEV, TG_KEY_UP_DEV) ? fd_b :
               open(TG_PATH_INPUT_DIR "/" TG_KEY_UP_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct pollfd pfds[2];
    int nfds = 0;
    if (fd_b >= 0) { pfds[nfds].fd = fd_b; pfds[nfds].events = POLLIN; nfds++; }
    if (fd_u >= 0 && fd_u != fd_b) { pfds[nfds].fd = fd_u; pfds[nfds].events = POLLIN; nfds++; }

    while (!g_stop && nfds > 0) {
        int r = poll(pfds, (nfds_t)nfds, 150);
        if (r == 0 || (r < 0 && errno == EINTR)) continue;
        if (r < 0) { g_key_error = g_stop = 1; break; }
        for (int k = 0; k < nfds; k++) {
            if (pfds[k].revents & (POLLERR | POLLHUP | POLLNVAL)) { g_key_error = g_stop = 1; break; }
            if (!(pfds[k].revents & POLLIN)) continue;
            struct input_event ev[16];
            ssize_t n = read(pfds[k].fd, ev, sizeof ev);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) { g_key_error = g_stop = 1; break; }
            for (ssize_t i = 0; i < n / (ssize_t)sizeof ev[0]; i++) {
                if (ev[i].type != EV_KEY || ev[i].value != 1) continue;
                if (buttons_taken()) continue;
                if (ev[i].code == TG_KEY_BACK_CODE) { g_stop = 1; break; }
                if (ev[i].code == TG_KEY_UP_CODE) {
                    quickbar();
                    /* Discard duplicate events from the bar, especially its closing BACK. */
                    for (int j = 0; j < nfds; j++)
                        while (read(pfds[j].fd, ev, sizeof ev) > 0) {}
                    break;
                }
            }
        }
    }
    if (fd_u >= 0 && fd_u != fd_b) close(fd_u);
    if (fd_b >= 0) close(fd_b);
    return NULL;
}

static int keys_start(void) {
    /* Don't take the radio unless the user can get back out. */
    int fd = open(TG_PATH_INPUT_DIR "/" TG_KEY_BACK_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0 && pthread_create(&g_key_th, NULL, key_thread, (void *)(intptr_t)fd) == 0) {
        g_key_started = 1;
        return 0;
    }
    if (fd >= 0) close(fd);
    fprintf(stderr, "hdzero: BACK unavailable\n");
    return -1;
}

static void keys_stop(void) {
    g_stop = 1;
    if (g_key_started) { pthread_join(g_key_th, NULL); g_key_started = 0; }
}

/* ---- Status file for tinkerglass console Home ---- */
static void write_home_status(const char *tone, const char *value, const char *detail,
                              const char *short_word, int level) {
    const char *run_dir = getenv("TG_RUN_DIR");
    if (!run_dir || !run_dir[0]) return;
    char path[256], body[512], self[64];
    snprintf(path, sizeof path, "%s/" TG_HDZERO_STATUS_FILE, run_dir);
    tg_status_self(self, sizeof self);
    snprintf(body, sizeof body,
             "%stone=%s\nvalue=%s\ndetail=%s\nshort=%s\nlevel=%d\npill=picture %s - %d\n",
             self, tone, value, detail, short_word, level, tone, level);
    if (g_later.running) later(LATER_STATUS, path, body);
    else tg_status_store(path, body);
}

/* ---- Live screen helper ---- */
typedef struct {
    int      screen_w, screen_h;
    int      screen_ok;
    pthread_mutex_t screen_mu;
    int      freq_mhz;
    int      band;                  /* -1 while Auto has not picked a decoder yet */
    hdz_frontend_t *fe;             /* of the current tune; on_live_frame runs on its worker */
    uint64_t shown_frames;
    uint64_t last_frame_us;
    uint64_t tuned_us;
    const char *start_error;
} live_ctx_t;

/* What the status screen shows besides its headline; NULL before the stream runs */
typedef struct {
    int      gain_db;
    uint32_t peak;
    int      sync, locked, video; /* acquisition steps reached */
    double   evm_db, cp;
} live_info_t;

static int link_bars(double evm_db) {
    return evm_db < -16.5 ? 4 : evm_db < -13.5 ? 3 : evm_db < -10.5 ? 2 : 1;
}

/* Rough input level: same scale as the scan's estimate */
static int est_dbm(uint32_t peak, int gain_db) {
    return (int)(-95.0 + 20.0 * log10(peak > 1u ? (double)peak : 1.0) - (double)gain_db);
}

/* Lock-free snapshot read every 200 ms by the HUD overlay thread (single writer: run_live loop). */
static uint64_t g_hud_word;   /* peak (0..15) | (gain+128)<<16 | ant<<24 | locked<<26 */
static int      g_hud_evm10;
static int      g_hud_ch_idx = -1;
static uint32_t g_hud_ant_pwr[4];
static int g_show_osd = 1;
static int g_shape, g_beside;
static unsigned g_hud_mrc;
static int      g_diversity = 1;
static int      g_div_changed = 0;

static void hud_update_state(uint32_t peak, int gain_db, int ant, int locked, double evm_db, int ch_idx) {
    const uint32_t pk = peak > 0xffffu ? 0xffffu : peak;
    int g = gain_db + 128;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    const uint64_t w = (uint64_t)pk
                     | ((uint64_t)(uint32_t)g << 16)
                     | ((uint64_t)((unsigned)ant & 3u) << 24)
                     | ((uint64_t)(locked ? 1u : 0u) << 26);
    __atomic_store_n(&g_hud_evm10, (int)lrint(evm_db * 10.0), __ATOMIC_RELAXED);
    __atomic_store_n(&g_hud_ch_idx, ch_idx, __ATOMIC_RELAXED);
    __atomic_store_n(&g_hud_word, w, __ATOMIC_RELEASE);
}

static void hud_sample(hud_in_t *in) {
    const uint64_t w = __atomic_load_n(&g_hud_word, __ATOMIC_ACQUIRE);
    const uint32_t peak = (uint32_t)(w & 0xffffu);
    const int gain = (int)((w >> 16) & 0xffu) - 128;
    const unsigned ant = (unsigned)((w >> 24) & 3u);
    const int locked = (int)((w >> 26) & 1u);
    const int ch = __atomic_load_n(&g_hud_ch_idx, __ATOMIC_RELAXED);
    memset(in, 0, sizeof *in);
    const unsigned mrc = __atomic_load_n(&g_hud_mrc, __ATOMIC_RELAXED);
    in->ants = mrc ? mrc : 1u << ant;
    in->bars_beside = __atomic_load_n(&g_beside, __ATOMIC_RELAXED);
    for (int a = 0; a < 4; a++) in->ant_pwr[a] = __atomic_load_n(&g_hud_ant_pwr[a], __ATOMIC_RELAXED);
    in->locked = locked;
    in->video = locked;
    in->signal_db = est_dbm(peak, gain);
    in->evm_db_x10 = __atomic_load_n(&g_hud_evm10, __ATOMIC_RELAXED);
    snprintf(in->channel, sizeof in->channel, "%s", ch >= 0 && ch < HDZ_NUM_CH ? HDZ_CH[ch].label : "--");
}

static void on_hud_settings(const hdz_settings_t *set) {
    __atomic_store_n(&g_shape, set->shape, __ATOMIC_RELAXED);
    __atomic_store_n(&g_show_osd, set->osd, __ATOMIC_RELAXED);
    const int old = __atomic_exchange_n(&g_diversity, set->diversity, __ATOMIC_RELAXED);
    if (old != set->diversity) __atomic_store_n(&g_div_changed, 1, __ATOMIC_RELAXED);
}

/* Caller must hold ctx->screen_mu. */
static void ensure_screen(live_ctx_t *ctx, int w, int h) {
    if (ctx->screen_ok && ctx->screen_w == w && ctx->screen_h == h) return;
    if (ctx->screen_ok) {
        if (screen_resize(w, h) == 0) {
            ctx->screen_w = w;
            ctx->screen_h = h;
        }
        return;
    }
    if (screen_open(w, h, screen_wait_cb) == 0) {
        ctx->screen_ok = 1;
        ctx->screen_w = w;
        ctx->screen_h = h;
    } else {
        ctx->screen_ok = 0;
    }
}

/* The video plane also carries the brief tuning and recovery screens. */
static void draw_status_screen(live_ctx_t *ctx, const char *headline, hud_color_t tone,
                               const char *subline, const live_info_t *in) {
    pthread_mutex_lock(&ctx->screen_mu);
    /* Allocate for the largest live shape before the radio starts. */
    if (!ctx->screen_ok) ensure_screen(ctx, TG_SCREEN_W, TG_SCREEN_H);
    if (!ctx->screen_ok) { pthread_mutex_unlock(&ctx->screen_mu); return; }
    screen_buf_t *b = screen_get();
    if (!b) { pthread_mutex_unlock(&ctx->screen_mu); return; }
    const int W = ctx->screen_w, H = ctx->screen_h, S = b->stride;
    uint8_t *Y = b->y, *UV = b->uv;
    const int ch = hdz_ch_index(ctx->freq_mhz);
    const char *label = ch < 0 ? "CH" : HDZ_CH[ch].label;
    const hud_color_t panel = { 44, 136, 122 }, edge = { 190, 92, 150 };
    const int pw = 1056, px = (W - pw) / 2, py = (H - 408) / 2;
    const int ix = px + 48, iw = pw - 96;
    char t[96];
    hud_fill(Y, UV, W, H, S, 0, 0, W, H, (hud_color_t){ 27, 132, 126 });
    hud_fill(Y, UV, W, H, S, px, py, pw, 408, panel);
    hud_fill(Y, UV, W, H, S, px, py, 6, 408, edge);
    hud_text_c(Y, UV, W, H, S, ix, py + 42, 4, "HDZERO FPV", edge);
    snprintf(t, sizeof t, "%s   %d MHZ    %s", label, ctx->freq_mhz,
             ctx->band < 0 ? "AUTO" : ctx->band == HDZ_BAND_NARROW ? "NARROW" : "WIDE");
    hud_text(Y, W, H, S, ix + iw - hud_text_w(t, 3), py + 46, 3, t, 200);
    hud_fill(Y, UV, W, H, S, ix, py + 100, iw, 2, HUD_LINE);
    hud_text_c(Y, UV, W, H, S, ix, py + 140, 5, headline, tone);
    if (subline) hud_text(Y, W, H, S, ix, py + 205, 3, subline, 200);
    if (in) {
        int db = est_dbm(in->peak, in->gain_db);
        snprintf(t, sizeof t, "SIGNAL  %d DBM     GAIN  %d DB     %s", db, in->gain_db,
                 in->locked ? "LOCKED" : in->sync ? "SYNC" : "SEARCHING");
        hud_text(Y, W, H, S, ix, py + 270, 3, t, 200);
    }
    hud_fill(Y, UV, W, H, S, ix, py + 320, iw, 2, HUD_LINE);
    hud_text(Y, W, H, S, ix, py + 348, 3, "UP  QUICK BAR     BACK  EXIT", 175);
    screen_push(b);
    pthread_mutex_unlock(&ctx->screen_mu);
}

/* The flight controller's OSD (MSP DisplayPort) in the 5x7 font: letters, digits and the few signs it has;
 * Betaflight's own symbols (arrows, battery, ...) are left out. */
static void draw_osd(screen_buf_t *b, const hdz_mode_t *mode, const hdz_osd_t *o) {
    if (o->cols <= 0 || o->rows <= 0) return;
    const int cw = mode->w / o->cols, chh = mode->h / o->rows;
    int scale = cw / 6 < chh / 8 ? cw / 6 : chh / 8;
    if (scale < 1) scale = 1;
    for (int r = 0; r < o->rows && r < HDZ_OSD_ROWS; r++) {
        for (int c = 0; c < o->cols && c < HDZ_OSD_COLS; c++) {
            const uint16_t v = o->cell[r][c];
            if (!((v >= '0' && v <= '9') || (v >= 'A' && v <= 'Z') || (v && strchr(".:-/%()+=", (int)v)))) continue;
            const char s[2] = { (char)v, 0 };
            hud_text_rim(b->y, mode->w, mode->h, b->stride, c * cw + (cw - 5 * scale) / 2,
                         r * chh + (chh - 7 * scale) / 2, scale, s, 235);
        }
    }
}

typedef struct {
    uint64_t wait, decode, scale, push;
    unsigned count;
} picture_times_t;
typedef struct {
    strips_t          q;                 /* its lock also guards what follows */
    hdz_osd_t         osd[PIC_SLOTS];
    uint64_t          ready[PIC_SLOTS];
    picture_times_t   times;
    live_ctx_t       *lctx;
} pic_worker_t;

/* Window averages start when a complete frame arrives. They exclude the
 * camera, radio and the panel scan after submission. */
static uint64_t picture_report(pic_worker_t *w, char *buf, size_t size) {
    pthread_mutex_lock(&w->q.mu);
    const picture_times_t t = w->times;
    const uint64_t replaced = w->q.replaced;
    w->times = (picture_times_t){0};
    pthread_mutex_unlock(&w->q.mu);
    screen_stats_t display;
    screen_stats(&display);
    const unsigned n = t.count ? t.count : 1;
    snprintf(buf, size, "pic_n=%u wait_us=%u idct_us=%u scale_us=%u push_us=%u hal_skip=%u",
             t.count, (unsigned)(t.wait / n), (unsigned)(t.decode / n),
             (unsigned)(t.scale / n), (unsigned)(t.push / n), display.dropped);
    return replaced;
}

static void first_in_line(int prio);

static void pin_core(int core) {
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 4) return;
    cpu_set_t cs;
    CPU_ZERO(&cs);
    if (core >= 0 && core < n) {
        CPU_SET(core, &cs);
    } else {
        for (long c = 0; c < n && c < CPU_SETSIZE; c++) CPU_SET((int)c, &cs);
    }
    sched_setaffinity(0, sizeof cs, &cs);
}

typedef struct {
    const screen_buf_t *src, *dst;
    int sw, sh, dw, dh, next;
} scale_job;

static void scale_bands(void *arg) {
    enum { BANDS = 4 };
    scale_job *j = arg;
    for (int b; (b = __atomic_fetch_add(&j->next, 1, __ATOMIC_RELAXED)) < BANDS;)
        hdz_scale_nv12(j->src->y, j->src->uv, j->src->stride, j->sw, j->sh,
                       j->dst->y, j->dst->uv, j->dst->stride, j->dw, j->dh, b, BANDS);
}

static void *pic_worker_fn(void *arg) {
    pic_worker_t *w = (pic_worker_t *)arg;
    pin_core(-1);                                           /* free to run on Core 0 without inheriting caller affinity */
    const struct sched_param sp = { .sched_priority = 0 };   /* keep fan/compositor (dji_sys/dji_glasses) responsive */
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    setpriority(PRIO_PROCESS, 0, -10);
    /* Decode in cached memory. Only the final scaled NV12 is written to the display. */
    const int stride = (HDZ_MAX_W + 255) & ~255;
    const size_t ysize = (size_t)stride * HDZ_MAX_H;
    uint8_t *pixels = malloc(ysize + ysize / 2);
    if (!pixels) { fprintf(stderr, "hdzero: cannot allocate video buffer\n"); g_key_error = g_stop = 1; return NULL; }
    screen_buf_t src = { .y = pixels, .uv = pixels + ysize };
    decoder dec = {0};
    decoder_start(&dec);
    for (int s; (s = strips_take(&w->q)) >= 0;) {
        /* Decode what has arrived while the rest is on its way. What is measured below
         * begins with the frame's end: the time its last symbol waits to be seen. */
        const hdz_mode_t *mode = w->q.slot[s].mode;
        src.stride = (mode->w + 63) & ~63;
        uint64_t start = 0;
        int row = 0;
        for (int whole = 0; !whole && row >= 0;) {
            size_t size;
            const int first = row;
            row = strips_wait(&w->q, s, first, &size, &whole);
            if (whole) start = now_us();
            if (row > first) decode_part(&dec, mode, w->q.slot[s].cells, size, first, row, src.y, src.uv, src.stride);
        }
        if (row < 0) continue;
        const uint64_t ready = w->ready[s];
        if (__atomic_load_n(&g_show_osd, __ATOMIC_RELAXED)) draw_osd(&src, mode, &w->osd[s]);
        const uint64_t decoded = now_us();
        int dw, dh;
        hdz_dimensions(mode->w, mode->h, __atomic_load_n(&g_shape, __ATOMIC_RELAXED), &dw, &dh);
        live_ctx_t *ctx = w->lctx;
        pthread_mutex_lock(&ctx->screen_mu);
        ensure_screen(ctx, dw, dh);
        screen_buf_t *dst = ctx->screen_ok && ctx->screen_w == dw && ctx->screen_h == dh ? screen_get() : NULL;
        pthread_mutex_unlock(&ctx->screen_mu);
        if (!dst) continue;
        scale_job scale = { &src, dst, mode->w, mode->h, dw, dh, 0 };
        decoder_share(&dec, scale_bands, &scale);
        const uint64_t scaled = now_us();
        pthread_mutex_lock(&ctx->screen_mu);
        const int sent = screen_push(dst) == 0;
        const uint64_t end = now_us();
        if (sent) {
            __atomic_store_n(&g_beside, dw <= TG_SCREEN_H * 4 / 3, __ATOMIC_RELAXED);
            __atomic_fetch_add(&ctx->shown_frames, 1u, __ATOMIC_RELAXED);
            __atomic_store_n(&ctx->last_frame_us, end, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&ctx->screen_mu);
        if (sent) {
            pthread_mutex_lock(&w->q.mu);
            w->times.wait += start - ready;
            w->times.decode += decoded - start;
            w->times.scale += scaled - decoded;
            w->times.push += end - scaled;
            w->times.count++;
            pthread_mutex_unlock(&w->q.mu);
        }
    }
    decoder_stop(&dec);
    free(pixels);
    return NULL;
}

/* on the decoder's thread: the cells are only valid during the call */
static void on_live_row(void *vctx, int row, const uint8_t *cells, size_t n_cells, const hdz_mode_t *mode) {
    strips_row(&((pic_worker_t *)vctx)->q, row, cells, n_cells, mode);
}

static void on_live_frame(void *vctx, const uint8_t *cells, size_t n_cells, const hdz_mode_t *mode) {
    pic_worker_t *w = (pic_worker_t *)vctx;
    if (!mode) return;
    const uint64_t ready = now_us();
    const unsigned s = strips_whole(&w->q, cells, n_cells, mode);
    w->ready[s] = ready;
    w->osd[s] = *hdz_frontend_osd(w->lctx->fe);
    strips_publish(&w->q);
}

/* ---- Replay ---- */
typedef struct {
    const char *ppm_path;
    int ppm_written;
    int bench_nv12;
    uint64_t frames;
    uint64_t idct_us;
    uint8_t *rgbx;
    uint8_t *nv12_y;
    uint8_t *nv12_uv;
    int nv12_stride;
} replay_ctx_t;

static void on_replay_frame(void *vctx, const uint8_t *cells, size_t n_cells, const hdz_mode_t *mode) {
    replay_ctx_t *ctx = (replay_ctx_t *)vctx;
    ctx->frames++;
    if (ctx->bench_nv12 && mode) {
        if (!ctx->nv12_y) {
            ctx->nv12_stride = (HDZ_MAX_W + 255) & ~255;
            ctx->nv12_y = (uint8_t *)malloc((size_t)ctx->nv12_stride * (size_t)HDZ_MAX_H);
            ctx->nv12_uv = (uint8_t *)malloc((size_t)ctx->nv12_stride * (size_t)(HDZ_MAX_H / 2));
        }
        if (ctx->nv12_y && ctx->nv12_uv) {
            const uint64_t t0 = now_us();
            hdz_decode_frame_nv12(mode, cells, n_cells, ctx->nv12_y, ctx->nv12_uv, ctx->nv12_stride);
            ctx->idct_us += now_us() - t0;
        }
    }
    if (ctx->ppm_path && !ctx->ppm_written) {
        if (!ctx->rgbx) ctx->rgbx = (uint8_t *)malloc((size_t)HDZ_MAX_W * (size_t)HDZ_MAX_H * 4u);
        if (!ctx->rgbx) return;
        hdz_decode_frame_rgbx(mode, cells, n_cells, ctx->rgbx);
        FILE *f = fopen(ctx->ppm_path, "wb");
        if (f) {
            uint8_t row[HDZ_MAX_W * 3u];
            fprintf(f, "P6\n%d %d\n255\n", mode->w, mode->h);
            for (int y = 0; y < mode->h; y++) {
                const uint8_t *src = ctx->rgbx + (size_t)y * (size_t)mode->w * 4u;
                for (int x = 0; x < mode->w; x++) {
                    row[3 * x]     = src[4 * x];
                    row[3 * x + 1] = src[4 * x + 1];
                    row[3 * x + 2] = src[4 * x + 2];
                }
                fwrite(row, 1, (size_t)mode->w * 3u, f);
            }
            fclose(f);
            ctx->ppm_written = 1;
        }
    }
}

/* ---- Band Scanner & Auto-Band Detector: cyclic-prefix correlation ---- */
static double cp_corr_score(const int16_t *iq, size_t pairs, double fs_mhz, int msps) {
    /* Delay = round(1024 * fs_mhz / msps): e.g. 1234 for 17 MS/s @ 20.48, 1165 for 27 MS/s @ 30.72 */
    size_t delay = (size_t)((1024.0 * fs_mhz) / (double)msps + 0.5);
    if (pairs <= delay + 2048u) return 0.0;
    double step = 3.0 * 64.0 * (double)msps / (1056.0 * fs_mhz);
    double re[64] = {0}, im[64] = {0}, pw[64] = {0}, sc[64] = {0};
    double ph = 0.0;
    for (size_t i = 0; i + delay < pairs; i += 3) {
        int b = (int)ph;
        double xr = iq[2 * i], xi = iq[2 * i + 1];
        double ur = iq[2 * (i + delay)], ui = iq[2 * (i + delay) + 1];
        re[b] += xr * ur + xi * ui;
        im[b] += xr * ui - xi * ur;
        pw[b] += xr * xr + xi * xi + ur * ur + ui * ui;
        ph += step;
        if (ph >= 64.0) ph -= 64.0;
    }
    for (int b = 0; b < 64; b++) if (pw[b] > 0.0) sc[b] = 2.0 * hypot(re[b], im[b]) / pw[b];
    for (int i = 1; i < 64; i++) {
        double v = sc[i]; int j = i - 1;
        while (j >= 0 && sc[j] > v) { sc[j + 1] = sc[j]; j--; }
        sc[j + 1] = v;
    }
    return sc[63] - sc[32];
}

static int run_replay(const char *path, uint32_t in_hz, int band_sel, double offset_hz, const char *ppm_path, int bench_nv12) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "hdzero: cannot open %s: %s\n", path, strerror(errno)); return 1; }
    replay_ctx_t rctx = { .ppm_path = ppm_path, .bench_nv12 = bench_nv12 };
    uint32_t magic = 0;
    if (fread(&magic, sizeof magic, 1, f) == 1 && (uint16_t)(magic & 0xffffu) == S2_HDZ_SYM_PKT_MAGIC) {
        /* Phase C Sparrow2 demodulated symbol stream (.s2sym: 480 B/sym `struct s2_hdz_sym_pkt`) */
        rewind(f);
        hdz_band_t band = (band_sel >= 0) ? (hdz_band_t)band_sel : HDZ_BAND_WIDE;
        const uint32_t rate = (band == HDZ_BAND_NARROW) ? 17000000u : RADIO_RATE_HDZ27;
        hdz_frontend_t *fe = hdz_frontend_create(rate, 0.0, 8, band);
        if (!fe) { fclose(f); return 1; }
        struct s2_hdz_sym_pkt pkts[32];
        uint64_t syms = 0u;
        const uint64_t t0 = now_us();
        for (;;) {
            size_t got = fread(pkts, sizeof pkts[0], 32u, f);
            if (got == 0u) break;
            for (size_t i = 0; i < got; i++) {
                if (pkts[i].magic != S2_HDZ_SYM_PKT_MAGIC) continue;
                hdz_frontend_push_s2_pkt(fe, pkts[i].sym_idx, pkts[i].ph, pkts[i].flags,
                                         pkts[i].inner_q15, pkts[i].evm_q15, pkts[i].band_pwr,
                                         pkts[i].dl_iq, pkts[i].nib, on_replay_frame, &rctx);
                syms++;
            }
        }
        const double secs = (double)(now_us() - t0) / 1e6;
        const double sig = (double)syms * 1056.0 / (double)rate;
        hdz_status_t st;
        hdz_frontend_status(fe, &st);
        const hdz_osd_t *osd = hdz_frontend_osd(fe);
        fprintf(stderr, "hdzero replay (s2sym): %llu syms (%.2f s) in %.3f s (%.1f%% RT, idct=%.2fs -> %.1f fps)\n",
                (unsigned long long)syms, sig, secs, 100.0 * secs / (sig + 1e-9),
                (double)rctx.idct_us / 1e6, (double)st.frames / (secs + 1e-9));
        fprintf(stderr, "hdzero replay (s2sym): frames=%llu dropped=%llu locked=%d mode=%s evm=%.1fdB osd_pkts=%llu status=0x%02x\n",
                (unsigned long long)st.frames, (unsigned long long)st.dropped, st.locked,
                st.mode ? st.mode->name : "?", st.evm_db,
                (unsigned long long)osd->packets, osd->have_status ? osd->status[0] : 0u);
        free(rctx.rgbx); free(rctx.nv12_y); free(rctx.nv12_uv); hdz_frontend_destroy(fe); fclose(f);
        return st.frames > 0 ? 0 : 2;
    }
    rewind(f);
    if (fread(&magic, sizeof magic, 1, f) == 1 && magic == IQP_MAGIC) {
        /* the radio's frames as HDZ_DUMP wrote them: the live path, frame by frame (resampler with each frame's
         * shift, the equalizer on its own thread), timed against the samples' own time */
        struct iqp_frame_hdr first_h;
        rewind(f);
        uint32_t rate = RADIO_RATE_HDZ20;
        if (fread(&first_h, sizeof first_h, 1, f) == 1) {
            const uint8_t ff = first_h.fmt & IQP_FMT_MASK;
            if (ff == IQP_FMT_IQ44_30M) rate = RADIO_RATE_HDZ30;
            else if (ff == IQP_FMT_IQ44_27M || ff == IQP_FMT_IQ66_27M || ff == IQP_FMT_IQ88_27M) rate = RADIO_RATE_HDZ27;
        }
        rewind(f);
        hdz_band_t band = (band_sel >= 0) ? (hdz_band_t)band_sel : HDZ_BAND_WIDE;
        if (band_sel < 0) {
            const size_t cap = 65536u;
            int16_t *iq = (int16_t *)malloc(cap * 2u * sizeof *iq);
            uint8_t *tmp = (uint8_t *)malloc(RADIO_FRAME_MAX);
            struct iqp_frame_hdr h;
            size_t got = 0, plen;
            while (iq && tmp && got < cap && fread(&h, sizeof h, 1, f) == 1 && h.magic == IQP_MAGIC &&
                   (plen = iqp_payload_bytes(h.fmt, h.n)) <= RADIO_FRAME_MAX - sizeof h &&
                   fread(tmp, 1, plen, f) == plen) {
                const uint8_t fmt = h.fmt & IQP_FMT_MASK;
                size_t take = (got + h.n <= cap) ? h.n : (cap - got);
                if (fmt == IQP_FMT_IQ66_27M && take < h.n) take &= ~1u;
                if (take > 0) {
                    if (fmt == IQP_FMT_IQ88_27M)      hdz_unpack_iq88(tmp, take, h.shift, iq + 2u * got);
                    else if (fmt == IQP_FMT_IQ66_27M) hdz_unpack_iq66(tmp, take, h.shift, iq + 2u * got);
                    else                              hdz_unpack_iq44(tmp, take, h.shift, iq + 2u * got);
                    got += take;
                }
            }
            if (iq && got > 4096u) {
                double cp17 = cp_corr_score(iq, got, (double)rate / 1e6, 17);
                double cp27 = cp_corr_score(iq, got, (double)rate / 1e6, 27);
                band = (cp27 >= cp17) ? HDZ_BAND_WIDE : HDZ_BAND_NARROW;
                fprintf(stderr, "hdzero replay: auto-band -> %s (cp17=%.2f cp27=%.2f)\n",
                        hdz_band_name(band), cp17, cp27);
            }
            free(iq); free(tmp);
            rewind(f);
        }
        hdz_frontend_t *fe = hdz_frontend_create(in_hz, offset_hz, 8, band);
        hdz_resampler_t rs;
        if (!fe || hdz_resampler_init(&rs, rate, offset_hz, band) < 0 || hdz_frontend_start_thread(fe) < 0) {
            if (fe) hdz_frontend_destroy(fe);
            fclose(f);
            return 1;
        }
        pin_core(1);
        radio_frame_t *fr = (radio_frame_t *)malloc(sizeof *fr);
        hdz_cf_t *y = (hdz_cf_t *)malloc(hdz_resampler_capacity(&rs, RADIO_FRAME_MAX) * sizeof *y);
        uint64_t pairs = 0, frames = 0, lock_at = 0, rs_us = 0, fe_us = 0;
        const uint64_t t0 = now_us();
        size_t plen;
        while (fr && y && fread(&fr->u.h, sizeof fr->u.h, 1, f) == 1 && fr->u.h.magic == IQP_MAGIC &&
               (plen = iqp_payload_bytes(fr->u.h.fmt, fr->u.h.n)) <= RADIO_FRAME_MAX - sizeof fr->u.h &&
               fread(fr->u.bytes + sizeof fr->u.h, 1, plen, f) == plen) {
            const uint8_t fmt = fr->u.h.fmt & IQP_FMT_MASK;
            uint64_t ta = now_us(), tb;
            if (rs.up == 1 && rs.down == 1 && rs.cycles_per_sample == 0.0) {
                if (fmt == IQP_FMT_IQ88_27M)
                    hdz_frontend_push_iq88_direct(fe, &rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, on_replay_frame, &rctx);
                else if (fmt == IQP_FMT_IQ66_27M)
                    hdz_frontend_push_iq66_direct(fe, &rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, on_replay_frame, &rctx);
                else
                    hdz_frontend_push_iq44_direct(fe, &rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, on_replay_frame, &rctx);
                tb = ta;
            } else {
                size_t n = (fmt == IQP_FMT_IQ88_27M)
                         ? hdz_resampler_process_iq88(&rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, y)
                         : (fmt == IQP_FMT_IQ66_27M)
                         ? hdz_resampler_process_iq66(&rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, y)
                         : hdz_resampler_process_iq44(&rs, fr->u.bytes + sizeof fr->u.h, fr->u.h.n, fr->u.h.shift, y);
                tb = now_us();
                hdz_frontend_push_resampled(fe, y, n, on_replay_frame, &rctx);
            }
            uint64_t tc = now_us();
            rs_us += tb - ta;
            fe_us += tc - tb;
            pairs += fr->u.h.n;
            if (!lock_at && (++frames & 63) == 0) {
                hdz_status_t s1;
                hdz_frontend_status(fe, &s1);
                if (s1.locked) lock_at = pairs;
            }
        }
        uint64_t td0 = now_us();
        hdz_frontend_drain(fe);
        fe_us += now_us() - td0;
        const double secs = (double)(now_us() - t0) / 1e6, sig = (double)pairs / (double)rate;
        free(fr); free(y);
        hdz_resampler_free(&rs);
        hdz_status_t st;
        hdz_frontend_status(fe, &st);
        fprintf(stderr, "hdzero replay: %.2f s of radio frames in %.2f s (%.0f %% of real time; rs=%.2fs fe=%.2fs track=%.2fs rot=%.2fs eq=%.2fs wait=%.2fs idct=%.2fs -> %.1f fps), locked after %.0f ms\n",
                sig, secs, 100.0 * secs / (sig + 1e-9), (double)rs_us / 1e6, (double)fe_us / 1e6,
                (double)st.track_us / 1e6, (double)st.rot_us / 1e6, (double)st.eq_us / 1e6, (double)st.wait_us / 1e6,
                (double)rctx.idct_us / 1e6, (double)st.frames / (secs + 1e-9),
                lock_at ? 1e3 * (double)lock_at / (double)rate : -1.0);
        const hdz_osd_t *osd = hdz_frontend_osd(fe);
        fprintf(stderr, "hdzero replay: frames=%llu dropped=%llu locked=%d mode=%s evm=%.1fdB cp=%.2f hr=%.2f pil=%.2f osd_pkts=%llu status=0x%02x\n",
                (unsigned long long)st.frames, (unsigned long long)st.dropped, st.locked,
                st.mode ? st.mode->name : "?", st.evm_db, st.acq_cp, st.acq_hole, st.acq_pil,
                (unsigned long long)osd->packets, osd->have_status ? osd->status[0] : 0u);
        free(rctx.rgbx); free(rctx.nv12_y); free(rctx.nv12_uv); hdz_frontend_destroy(fe); fclose(f);
        return st.frames > 0 ? 0 : 2;
    }
    rewind(f);
    hdz_band_t band = (band_sel >= 0) ? (hdz_band_t)band_sel : HDZ_BAND_WIDE;
    hdz_frontend_t *fe = hdz_frontend_create(in_hz, offset_hz, 8, band);
    if (!fe) { fclose(f); return 1; }
    int16_t *buf = (int16_t *)malloc(65536u * 2u * sizeof(int16_t));
    if (!buf) { hdz_frontend_destroy(fe); fclose(f); return 1; }
    for (;;) {
        size_t got = fread(buf, 2u * sizeof(int16_t), 65536u, f);
        if (got == 0) break;
        hdz_frontend_push(fe, buf, got, on_replay_frame, &rctx);
    }
    hdz_status_t st;
    hdz_frontend_status(fe, &st);
    fprintf(stderr, "hdzero replay: frames=%llu dropped=%llu locked=%d mode=%s evm=%.1fdB\n",
            (unsigned long long)st.frames, (unsigned long long)st.dropped, st.locked,
            st.mode ? st.mode->name : "?", st.evm_db);
    free(buf); free(rctx.rgbx); free(rctx.nv12_y); free(rctx.nv12_uv); hdz_frontend_destroy(fe); fclose(f);
    return st.frames > 0 ? 0 : 2;
}

static int run_scan(int gain_db, const char *hook_path, const char *out_path) {
    char tmp[300];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", out_path) >= (int)sizeof tmp) return 1;
    FILE *f = fopen(tmp, "w");
    if (!f) return 1;
    const size_t cap = 65536u;
    int16_t *iq = (int16_t *)malloc(cap * 2u * sizeof(int16_t));
    int failed = 1, restore = 0;
    if (!iq || g_stop) goto finish;
    restore = 1;
    if (!radio_hooked() && (radio_load(hook_path, &g_stop) < 0 || radio_park(8000, &g_stop) < 0)) goto finish;
    if (radio_open() < 0) goto finish;
    radio_gain(gain_db);

    for (int i = 0; i < HDZ_NUM_CH && !g_stop; i++) {
        if (radio_tune(HDZ_CH[i].freq_mhz) < 0) goto close_radio;
        if (radio_start(RADIO_ALL, HDZ_CPU_FLAGS(RADIO_FLAGS_HDZ20)) < 0) goto close_radio;

        size_t got = 0;
        uint32_t peak_sum = 0, peak_n = 0;
        uint64_t t_start = now_us(), t_first = 0;
        while (!g_stop && got < cap) {
            uint64_t now = now_us();
            if (t_first == 0 && now - t_start > 1500000u) break;
            if (t_first != 0 && now - t_first > 250000u) break;
            radio_frame_t *fr = radio_next(200);
            if (!fr) continue;
            if (t_first == 0) t_first = now_us();
            uint16_t n = fr->u.h.n;
            uint8_t sh = fr->u.h.shift;
            peak_sum += fr->u.h.peak;
            peak_n++;
            size_t take = (got + n <= cap) ? n : (cap - got);
            if (take > 0) {
                hdz_unpack_iq44(fr->u.bytes + sizeof(struct iqp_frame_hdr), take, sh, iq + 2 * got);
                got += take;
            }
            radio_done();
        }
        radio_stop();
        if (!got || g_stop) goto close_radio;

        double avg_pk = peak_n ? (double)peak_sum / (double)peak_n : 1.0;
        int est_dbm = (int)(-95.0 + 20.0 * log10(avg_pk > 1.0 ? avg_pk : 1.0) - (double)gain_db);
        double cp17 = cp_corr_score(iq, got, 20.48, 17);
        double cp27 = cp_corr_score(iq, got, 20.48, 27);
        int hit = (cp17 >= 0.18) ? 1 : (cp27 >= 0.18) ? 2 : 0;
        fprintf(stderr, "scan: %s %dMHz pk=%.0f est=%ddBm cp17=%.2f cp27=%.2f hit=%d\n",
                HDZ_CH[i].label, HDZ_CH[i].freq_mhz, avg_pk, est_dbm, cp17, cp27, hit);
        if (fprintf(f, "%s %d %d %.2f %.2f %d\n", HDZ_CH[i].label, HDZ_CH[i].freq_mhz, est_dbm, cp17, cp27, hit) < 0 ||
            fflush(f)) goto close_radio;
    }
    failed = 0;
close_radio:
    radio_close();
finish:
    if (restore && radio_stock(!g_terminating) < 0) {
        write_home_status("red", "O4 restore failed", "Restart the goggles", "Error", 0);
        failed = 1;
    }
    free(iq);
    if (fclose(f) || failed || g_stop || rename(tmp, out_path)) {
        unlink(tmp);
        return 1;
    }
    return 0;
}

/* The antenna the radio picks as the strongest, over its first frames on this channel (the header's antenna, IQP_FMT
 * high nibble), or 2 (the hook's default). The stream then stays on it: with every antenna (RADIO_ALL) the hook
 * changes over as often as every millisecond, and each change is a step in the channel and in the receiver's DC that
 * the equalizer and the resampler's running mean are wrong about for milliseconds (fpvDROID dsp/hdz/select.h): the
 * prefix was found but the pilots never agreed and the empty centre carriers were full. */
/* Probe strongest antenna and optionally auto-detect Wide (27M) vs Narrow (17M) from cyclic prefix. */
static void probe_channel(int mhz, int auto_band, hdz_band_t fallback_band, int *out_ant, hdz_band_t *out_band) {
    int votes[4] = { 0 }, best = 2;
    const size_t cap = 65536u;
    int16_t *iq = auto_band ? (int16_t *)malloc(cap * 2u * sizeof *iq) : NULL;
    size_t got = 0;
    if (radio_start(RADIO_ALL, HDZ_CPU_FLAGS(RADIO_FLAGS_HDZ20)) >= 0) {
        for (int i = 0; i < 120 && !g_stop; i++) {
            radio_frame_t *f = radio_next(200);
            if (!f) break;
            if (i >= 20) votes[(f->u.h.fmt >> 4) & 3]++; /* the first frames: its pick is still settling */
            if (iq && i >= 10 && got < cap) {
                size_t take = (got + f->u.h.n <= cap) ? f->u.h.n : (cap - got);
                if (take > 0) {
                    hdz_unpack_iq44(f->u.bytes + sizeof(struct iqp_frame_hdr), take, f->u.h.shift, iq + 2u * got);
                    got += take;
                }
            }
            radio_done();
        }
        radio_stop();
    }
    for (int a = 0; a < 4; a++) if (votes[a] > votes[best]) best = a;
    *out_ant = best;
    hdz_band_t det = fallback_band;
    if (auto_band && iq && got > 4096u) {
        double cp17 = cp_corr_score(iq, got, 20.48, 17);
        double cp27 = cp_corr_score(iq, got, 20.48, 27);
        if (cp27 >= 0.18 && cp27 >= cp17) det = HDZ_BAND_WIDE;
        else if (cp17 >= 0.18 && cp17 > cp27) det = HDZ_BAND_NARROW;
        fprintf(stderr, "hdzero: probe %d MHz ant=%d cp17=%.2f cp27=%.2f -> %s\n",
                mhz, best, cp17, cp27, hdz_band_name(det));
    }
    *out_band = det;
    free(iq);
    radio_tune(mhz);
}

/* ---- Multi-threaded resampler -> OFDM frontend queue ---- */
#define FE_Q_SLOTS 16
typedef struct {
    hdz_cf_t       *buf[FE_Q_SLOTS];
#if defined(__aarch64__)
    hdz_cf16_t     *buf_f16[FE_Q_SLOTS];
    int             use_f16;
#endif
    uint8_t        *iq_buf[FE_Q_SLOTS];
    uint8_t         iq_shift[FE_Q_SLOTS];
    uint8_t         ant_changed[FE_Q_SLOTS];
    size_t          len[FE_Q_SLOTS];
    size_t          cap;
    int             direct_iq44;
    uint8_t         iq_fmt;
    hdz_resampler_t *rs;
    _Alignas(64) uint32_t wr;
    _Alignas(64) uint32_t rd;
    _Alignas(64) int      fe_waits;
    int             stop;
    uint32_t        drops;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    hdz_frontend_t *fe;
    pic_worker_t   *pic;
} fe_worker_t;

/* Ahead of the goggles' other programs, as in the analog mod, below the radio's reader (10, radio.c): resampler 7,
 * tracker 6, equalizer 5, together about two cores at 540p60 (2026-12-12). The picture thread stays at normal
 * priority: when the cores are short it shows fewer frames instead of the decoder losing samples. */
static void first_in_line(int prio) {
    const struct sched_param sp = { .sched_priority = prio };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) setpriority(PRIO_PROCESS, 0, -10);
}

static void *fe_worker_fn(void *arg) {
    fe_worker_t *w = (fe_worker_t *)arg;
    first_in_line(5);
    if (hdz_frontend_start_thread(w->fe) < 0) fprintf(stderr, "hdzero: no equalizer thread, decoding on one\n");
    pin_core(1);
    first_in_line(6);           /* the equalizer thread keeps the 6 it pinned with */
    for (;;) {
        uint32_t wr = __atomic_load_n(&w->wr, __ATOMIC_ACQUIRE);
        if (w->rd == wr) {
            pthread_mutex_lock(&w->mu);
            __atomic_store_n(&w->fe_waits, 1, __ATOMIC_SEQ_CST);
            while (w->rd == (wr = __atomic_load_n(&w->wr, __ATOMIC_SEQ_CST)) && !w->stop)
                pthread_cond_wait(&w->cv, &w->mu);
            __atomic_store_n(&w->fe_waits, 0, __ATOMIC_RELEASE);
            const int stop = w->stop && w->rd == wr;
            pthread_mutex_unlock(&w->mu);
            if (stop) break;
            continue;
        }
        while (w->rd != wr) {
            unsigned idx = w->rd % FE_Q_SLOTS;
            hdz_cf_t *data = w->buf[idx];
            uint8_t *iq_data = w->iq_buf[idx];
            unsigned iq_sh = w->iq_shift[idx];
            uint8_t ant_sw = w->ant_changed[idx];
            size_t n = w->len[idx];

            if (ant_sw) hdz_frontend_antenna_changed(w->fe);
            if (w->direct_iq44) {
                if (w->iq_fmt == IQP_FMT_IQ88_27M)      hdz_frontend_push_iq88_direct(w->fe, w->rs, iq_data, n, iq_sh, on_live_frame, w->pic);
                else if (w->iq_fmt == IQP_FMT_IQ66_27M) hdz_frontend_push_iq66_direct(w->fe, w->rs, iq_data, n, iq_sh, on_live_frame, w->pic);
                else                                    hdz_frontend_push_iq44_direct(w->fe, w->rs, iq_data, n, iq_sh, on_live_frame, w->pic);
#if defined(__aarch64__)
            } else if (w->use_f16) {
                hdz_frontend_push_resampled_f16(w->fe, w->buf_f16[idx], n, on_live_frame, w->pic);
#endif
            } else {
                hdz_frontend_push_resampled(w->fe, data, n, on_live_frame, w->pic);
            }

            __atomic_store_n(&w->rd, w->rd + 1u, __ATOMIC_RELEASE);
        }
    }
    return NULL;
}

/* ---- Live receiver ---- */
static int start_picture(pic_worker_t *pic, live_ctx_t *ctx, pthread_t *th) {
    memset(pic, 0, sizeof *pic);
    pthread_mutex_init(&pic->q.mu, NULL);
    pthread_cond_init(&pic->q.cv, NULL);
    pic->lctx = ctx;
    for (int s = 0; s < PIC_SLOTS; s++) {
        pic->q.slot[s].cells = malloc(HDZ_MAX_STREAM);
        if (!pic->q.slot[s].cells) return 0;
    }
    return pthread_create(th, NULL, pic_worker_fn, pic) == 0;
}

static void stop_picture(pic_worker_t *pic, pthread_t *th) {
    if (th) {
        pthread_mutex_lock(&pic->q.mu);
        pic->q.stop = 1;
        pthread_cond_signal(&pic->q.cv);
        pthread_mutex_unlock(&pic->q.mu);
        pthread_join(*th, NULL);
    }
    for (int s = 0; s < PIC_SLOTS; s++) free(pic->q.slot[s].cells);
    pthread_mutex_destroy(&pic->q.mu);
    pthread_cond_destroy(&pic->q.cv);
}

static int finish_live(live_ctx_t *ctx, int lock_fd, int restore, int failed) {
    /* A failed load may already have stopped the O4 service. tgd gives us
     * only a short grace period on SIGTERM, so request the restart then. */
    const char *detail = "HDZero stopped";
    if (restore) {
        draw_status_screen(ctx, "STOPPING", HUD_WHITE, "RESTORING THE O4 RADIO", NULL);
        const int wait = !g_terminating;
        if (radio_stock(wait) < 0) {
            failed = 1;
            detail = "O4 restore failed";
            fprintf(stderr, "hdzero: O4 restore failed\n");
            draw_status_screen(ctx, "O4 RESTORE FAILED", HUD_RED, "RESTART THE GOGGLES", NULL);
            if (!g_terminating) usleep(2000000);
        } else {
            detail = wait ? "O4 radio restarted" : "O4 restart requested";
        }
    }
    hud_stop();
    if (ctx->screen_ok) screen_close();
    pthread_mutex_destroy(&ctx->screen_mu);
    keys_stop();
    later_stop();
    if (g_key_error) failed = 1;
    if (failed) write_home_status("red", ctx->start_error ? ctx->start_error : "HDZero failed", detail, "Error", 0);
    else write_home_status("grey", "Off", detail, "Off", 0);
    close(lock_fd);
    return failed;
}

static int run_live(int freq_mhz, int band_sel, int rf_bw, int gain_db, int show_osd, const char *hook_path) {
    const int auto_band = (band_sel < 0);
    hdz_band_t band = auto_band ? HDZ_BAND_WIDE : (hdz_band_t)band_sel;
    const char *run_dir = getenv("TG_RUN_DIR");

    char lockp[256];
    snprintf(lockp, sizeof lockp, "%s/" TG_HDZERO_VIEW_LOCK, run_dir);
    int lock_fd = open(lockp, O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    if (lock_fd < 0) return 1;
    if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
        fprintf(stderr, "hdzero: another instance is already running\n");
        close(lock_fd);
        return 1;
    }

    hdz_settings_t set;
    const char *cfg_path = getenv("TG_CONFIG_FILE");
    if (!cfg_path || !*cfg_path) cfg_path = TG_PATH_CONFIG "/" TG_HDZERO_CONF_FILE;
    hdz_settings_read(cfg_path, &set);
    __atomic_store_n(&g_shape, set.shape, __ATOMIC_RELAXED);
    __atomic_store_n(&g_show_osd, access(cfg_path, F_OK) == 0 ? set.osd : show_osd, __ATOMIC_RELAXED);
    __atomic_store_n(&g_diversity, access(cfg_path, F_OK) == 0 ? set.diversity : 1, __ATOMIC_RELAXED);

    live_ctx_t lctx = { .freq_mhz = freq_mhz, .band = band_sel };
    pthread_mutex_init(&lctx.screen_mu, NULL);
    int restore = 0, failed = 1;
    if (keys_start() < 0) goto out_screen;
    later_start();
    first_in_line(7);
    draw_status_screen(&lctx, "STARTING", HUD_WHITE, "LOADING THE SPARROW2 RECEIVE HOOK", NULL);
    if (!lctx.screen_ok) {
        fprintf(stderr, "hdzero: failed to open display\n");
        goto out_screen;
    }
    hud_start(hud_sample, cfg_path, on_hud_settings);
    pin_core(3);

    char detail[96];
    snprintf(detail, sizeof detail, "%s %d MHz (%s)", hdz_ch_label(freq_mhz), freq_mhz,
             auto_band ? "auto" : hdz_band_name(band));
    write_home_status("amber", "Starting", detail, "Start", 0);

    if (g_stop || !hdz_permitted(HDZ_READY)) goto out_screen;
    restore = 1;
    if (!radio_hooked()) {
        fprintf(stderr, "hdzero: loading Sparrow2 receive hook from %s\n", hook_path);
        if (radio_load(hook_path, &g_stop) < 0) {
            fprintf(stderr, "hdzero: failed to load radio hook\n");
            draw_status_screen(&lctx, "RADIO HOOK FAILED", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            goto out_screen;
        }
        draw_status_screen(&lctx, "STARTING", HUD_WHITE, "PARKING THE O4 RADIO", NULL);
        if (radio_park(8000, &g_stop) < 0) {
            fprintf(stderr, "hdzero: radio park timed out\n");
            draw_status_screen(&lctx, "RADIO DID NOT START", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            goto out_screen;
        }
    }

    if (radio_open() < 0) {
        fprintf(stderr, "hdzero: radio_open failed\n");
        draw_status_screen(&lctx, "NO RADIO", HUD_RED, "SEE HDZERO LOG", NULL);
        if (!g_stop) usleep(2000000);
        goto out_screen;
    }

    int ch_idx = hdz_ch_index(freq_mhz);
    if (ch_idx < 0) ch_idx = 0;
    hdz_retry again = HDZ_STAY;
    int retried_ring = 0, ant = 2;
    int cur_gain = gain_db; /* kept over a new antenna: the AGC took seconds to come back up */

    failed = 0;
    while (!g_stop) {
        if (lctx.freq_mhz != freq_mhz) {
            again = HDZ_STAY;
            retried_ring = 0;
            if (auto_band) band = HDZ_BAND_WIDE;
        }
        lctx.freq_mhz = freq_mhz;
        __atomic_store_n(&g_current, ch_idx, __ATOMIC_RELEASE);
        lctx.tuned_us = now_us();
        hud_update_state(0u, cur_gain, 2, 0, 0.0, ch_idx);
        if (!again) {
            lctx.band = band_sel;
            draw_status_screen(&lctx, "TUNING", HUD_WHITE, NULL, NULL);
            cur_gain = gain_db;
        }
        radio_gain(cur_gain);
        if (radio_tune(freq_mhz) < 0) {
            failed = 1;
            fprintf(stderr, "hdzero: radio_tune(%d) failed\n", freq_mhz);
            draw_status_screen(&lctx, "TUNE FAILED", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            break;
        }
        const int cur_div = __atomic_load_n(&g_diversity, __ATOMIC_RELAXED);
        __atomic_store_n(&g_div_changed, 0, __ATOMIC_RELAXED);
        if (again == HDZ_ALTERNATE) {
            /* A weak or ambiguous probe can keep picking the same wrong band.
             * Try the other decoder directly on the current antenna. */
            band = band == HDZ_BAND_WIDE ? HDZ_BAND_NARROW : HDZ_BAND_WIDE;
        } else if (auto_band || !cur_div) {
            probe_channel(freq_mhz, auto_band, band, &ant, &band);
        }
        again = HDZ_STAY;
        lctx.band = band;
        snprintf(detail, sizeof detail, "%s %d MHz (%s)", hdz_ch_label(freq_mhz), freq_mhz, hdz_band_name(band));
        const int eff_bw = (rf_bw == 20 || rf_bw == 27 || rf_bw == 270 || rf_bw == 30) ? rf_bw : (band == HDZ_BAND_WIDE ? 27 : 20);
        const uint32_t r_flags = HDZ_CPU_FLAGS((eff_bw == 20) ? RADIO_FLAGS_HDZ20 :
                                               (eff_bw == 30) ? RADIO_FLAGS_HDZ30 :
                                               (eff_bw == 270) ? RADIO_FLAGS_HDZ27_CP : RADIO_FLAGS_HDZ27_HW);
        /* Wideband quad diversity uses MRC4 (IQP_F_FOUR) when CP is active, with IQP_F_ANT_SLOW as
         * graceful fallback if CP is absent and HW 27M runs on a single-antenna ring. */
        const uint32_t div_flag = (eff_bw == 20 || eff_bw == 30) ? IQP_F_ANT_SLOW : (IQP_F_FOUR | IQP_F_ANT_SLOW);
        if (radio_start(cur_div ? RADIO_ALL : (1 << ant), cur_div ? (r_flags | div_flag) : r_flags) < 0) {
            failed = 1;
            fprintf(stderr, "hdzero: radio_start failed\n");
            draw_status_screen(&lctx, "STREAM FAILED", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            break;
        }

        radio_frame_t *first_f = NULL;
        for (int w = 0; w < 8 && !g_stop && !first_f; w++) {
            first_f = radio_next(250);
            if (!first_f) {
                radio_stats_t rst;
                radio_stats(&rst);
                if (rst.failed) break;
            }
        }
        if (!first_f) {
            radio_stop();
            if (g_stop) break;
            failed = 1;
            fprintf(stderr, "hdzero: radio stream failed before first frame\n");
            draw_status_screen(&lctx, "STREAM LOST", HUD_RED, "PRESS BACK AND START AGAIN", NULL);
            usleep(2000000);
            break;
        }
        const uint8_t first_fmt = first_f->u.h.fmt & IQP_FMT_MASK;
        radio_stats_t first_st;
        radio_stats(&first_st);
        const uint32_t r_rate = (first_fmt == IQP_FMT_IQ88_27M || first_fmt == IQP_FMT_IQ66_27M || first_fmt == IQP_FMT_IQ44_27M) ? RADIO_RATE_HDZ27 :
                                (first_fmt == IQP_FMT_IQ44_30M) ? RADIO_RATE_HDZ30 : RADIO_RATE_HDZ20;
        const int is_hw27 = (first_st.hw27 != 0u);
        __atomic_store_n(&g_hud_mrc, first_fmt == IQP_FMT_IQ66_27M && !is_hw27 && cur_div ? 15u : 0u, __ATOMIC_RELAXED);
        const char *bw_tag = (first_fmt == IQP_FMT_IQ88_27M) ? "bw5-27M-cp88" :
                             (first_fmt == IQP_FMT_IQ66_27M && is_hw27) ? "bw5-27M-hw66" :
                             (first_fmt == IQP_FMT_IQ66_27M && cur_div) ? "bw5-27M-mrc4" :
                             (first_fmt == IQP_FMT_IQ66_27M) ? "bw5-27M-cp66" :
                             (first_fmt == IQP_FMT_IQ44_27M) ? (is_hw27 ? "bw5-27M-hw" : "bw5-27M-cp") :
                             (first_fmt == IQP_FMT_IQ44_30M) ? "bw5-30M" : "bw5-20M";
        const char *fmt_tag = (first_fmt == IQP_FMT_IQ88_27M) ? "IQ88" :
                              (first_fmt == IQP_FMT_IQ66_27M) ? "IQ66" : "IQ44";

        hdz_frontend_t *fe = hdz_frontend_create(r_rate, 0.0, 8, band);
        hdz_resampler_t rs;
        if (!fe || hdz_resampler_init(&rs, r_rate, 0.0, band) < 0) {
            failed = 1;
            if (fe) hdz_frontend_destroy(fe);
            radio_done();
            radio_stop();
            break;
        }
        lctx.fe = fe;
        __atomic_store_n(&lctx.last_frame_us, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&lctx.shown_frames, 0u, __ATOMIC_RELAXED);

        fe_worker_t wk;
        memset(&wk, 0, sizeof wk);
        pthread_mutex_init(&wk.mu, NULL);
        pthread_cond_init(&wk.cv, NULL);
        wk.cap = hdz_resampler_capacity(&rs, RADIO_FRAME_MAX);
        pic_worker_t pic;
        pthread_t pic_th, fe_th;
        const int pic_started = start_picture(&pic, &lctx, &pic_th);
        int fe_started = 0, div_restart = 0;
        if (!pic_started) goto stop_workers;
        hdz_frontend_set_row_cb(fe, on_live_row, &pic);

        /* Run unpack/DC on run_live main thread (prio 7) so fe_worker_fn (prio 6) only runs fe_track. */
        const int direct_iq44 = 0;
        wk.direct_iq44 = direct_iq44;
        wk.iq_fmt = first_fmt;
        wk.rs = &rs;
        wk.fe = fe;
        wk.pic = &pic;
#if defined(__aarch64__)
        wk.use_f16 = (!direct_iq44 && rs.up == 1 && rs.down == 1 && rs.cycles_per_sample == 0.0);
#endif
        for (int s = 0; s < FE_Q_SLOTS; s++) {
            if (direct_iq44) {
                wk.iq_buf[s] = malloc(RADIO_FRAME_MAX);
                if (!wk.iq_buf[s]) goto stop_workers;
#if defined(__aarch64__)
            } else if (wk.use_f16) {
                wk.buf_f16[s] = malloc(wk.cap * sizeof(hdz_cf16_t));
                if (!wk.buf_f16[s]) goto stop_workers;
#endif
            } else {
                wk.buf[s] = malloc(wk.cap * sizeof(hdz_cf_t));
                if (!wk.buf[s]) goto stop_workers;
            }
        }
        if (pthread_create(&fe_th, NULL, fe_worker_fn, &wk) != 0) goto stop_workers;
        fe_started = 1;

        uint64_t last_ui = 0, last_log = now_us(), last_agc = now_us(), last_hud = last_agc;
        uint32_t last_peak = 0, usb_frames = 0, prev_usb = 0;
        int checked_start = 0;
        write_home_status("amber", "Searching", detail, "Search", 0);
        uint64_t locked_us = now_us();
        static FILE *dump;
        static int dumped;
        static uint64_t dump_bytes, dump_limit;
        if (!dumped && getenv("HDZ_DUMP")) {
            dump = fopen(getenv("HDZ_DUMP"), "wb");
            dumped = 1;
            long mb = getenv("HDZ_DUMP_MB") ? atol(getenv("HDZ_DUMP_MB")) : 16L;
            if (mb < 1L) mb = 1L;
            if (mb > 512L) mb = 512L;
            dump_limit = (uint64_t)mb << 20;
        }
        int cur_ant = cur_div ? (int)((first_f->u.h.fmt >> 4) & 3u) : ant;
        ant = cur_ant;
        int pending_ant_sw = 0;
        fprintf(stderr, "hdzero: tuned %d MHz (%s, %.2f MS/s %s, %s, nco=%d, gain %d dB, %s antenna %d)\n",
                freq_mhz, hdz_band_name(band), (double)r_rate / 1e6, fmt_tag, bw_tag,
                (r_flags & IQP_F_NCO_500K) ? 1 : 0, cur_gain,
                cur_div ? (is_hw27 || eff_bw == 20 || eff_bw == 30 ? "div" : "quad") : "single", ant);

        while (!g_stop) {
            if (retune(&ch_idx, &freq_mhz)) break;
            if (__atomic_exchange_n(&g_div_changed, 0, __ATOMIC_RELAXED)) { div_restart = 1; break; }
            radio_frame_t *f = first_f ? first_f : radio_next(250);
            first_f = NULL;
            if (!f) {
                radio_stats_t rst;
                radio_stats(&rst);
                if (rst.failed) {
                    failed = 1;
                    fprintf(stderr, "hdzero: radio stream failed (frames=%u restarts=%u)\n", rst.frames, rst.restarts);
                    draw_status_screen(&lctx, "STREAM LOST", HUD_RED, "PRESS BACK AND START AGAIN", NULL);
                    usleep(2000000);
                    break;
                }
                continue;
            }
            uint16_t n = f->u.h.n;
            last_peak = f->u.h.peak;
            usb_frames++;
            if (!checked_start && usb_frames == 256u) {
                checked_start = 1;
                radio_stats_t rst;
                radio_stats(&rst);
                if (!retried_ring && rst.packed && rst.ring_lost * 4u > rst.packed) {
                    fprintf(stderr, "hdzero: high initial ring loss (%.0f%%), restarting stream\n",
                            rst.ring_lost * 100.0 / (double)(rst.packed + rst.ring_lost));
                    again = HDZ_RESTART;
                    retried_ring = 1;
                    radio_done();
                    break;
                }
            }
            const size_t plen = iqp_payload_bytes(f->u.h.fmt, n);
            if (cur_div) {
                const int new_ant = (int)((f->u.h.fmt >> 4) & 3u);
                if (new_ant != cur_ant) {
                    const int old_ant = cur_ant;
                    cur_ant = ant = new_ant;
                    if (first_fmt != IQP_FMT_IQ66_27M || is_hw27) {
                        fprintf(stderr, "hdzero: antenna switch %d -> %d\n", old_ant, new_ant);
                        hdz_resampler_reset_dc(&rs);
                        pending_ant_sw = 1;
                    }
                    hdz_status_t ast_sw;
                    hdz_frontend_status(fe, &ast_sw);
                    hud_update_state(last_peak, cur_gain, ant, ast_sw.locked, ast_sw.evm_db, ch_idx);
                }
            }
            uint64_t now = now_us();
            if (dump && (dump_bytes > 0u ||
                         (now - lctx.tuned_us >= 800000u && f->u.h.peak >= 200u && f->u.h.peak <= 1350u) ||
                         (now - lctx.tuned_us >= 1500000u && f->u.h.peak >= 150u))) {
                const size_t wlen = sizeof(struct iqp_frame_hdr) + plen;
                if (fwrite(f->u.bytes, 1, wlen, dump) == wlen) dump_bytes += wlen;
                if (dump_bytes >= dump_limit) {
                    fclose(dump);
                    dump = NULL;
                    fprintf(stderr, "hdzero: dump done (%llu MiB)\n", (unsigned long long)(dump_bytes >> 20));
                }
            }

            int full = (wk.wr - __atomic_load_n(&wk.rd, __ATOMIC_ACQUIRE)) >= FE_Q_SLOTS;
            unsigned slot = wk.wr % FE_Q_SLOTS;
            if (!full) {
                wk.ant_changed[slot] = (uint8_t)pending_ant_sw;
                pending_ant_sw = 0;
                if (direct_iq44) {
                    memcpy(wk.iq_buf[slot], f->u.bytes + sizeof(struct iqp_frame_hdr), plen);
                    wk.len[slot] = n;
                    wk.iq_shift[slot] = f->u.h.shift;
#if defined(__aarch64__)
                } else if (wk.use_f16) {
                    const uint8_t sfmt = f->u.h.fmt & IQP_FMT_MASK;
                    wk.len[slot] = (sfmt == IQP_FMT_IQ88_27M)
                                 ? hdz_resampler_process_iq88_f16(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf_f16[slot])
                                 : (sfmt == IQP_FMT_IQ66_27M)
                                 ? hdz_resampler_process_iq66_f16(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf_f16[slot])
                                 : hdz_resampler_process_iq44_f16(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf_f16[slot]);
#endif
                } else {
                    const uint8_t sfmt = f->u.h.fmt & IQP_FMT_MASK;
                    wk.len[slot] = (sfmt == IQP_FMT_IQ88_27M)
                                 ? hdz_resampler_process_iq88(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf[slot])
                                 : (sfmt == IQP_FMT_IQ66_27M)
                                 ? hdz_resampler_process_iq66(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf[slot])
                                 : hdz_resampler_process_iq44(&rs, f->u.bytes + sizeof(struct iqp_frame_hdr), n, f->u.h.shift, wk.buf[slot]);
                }
                radio_done();
                __atomic_store_n(&wk.wr, wk.wr + 1u, __ATOMIC_SEQ_CST);
                if (__atomic_load_n(&wk.fe_waits, __ATOMIC_ACQUIRE)) {
                    pthread_mutex_lock(&wk.mu);
                    pthread_cond_signal(&wk.cv);
                    pthread_mutex_unlock(&wk.mu);
                }
            } else {
                radio_done();
                wk.drops++;
            }

            /* Periodic HUD snapshot (150 ms) and decoupled AGC (150 ms search / 1500 ms locked, 100 ms emergency clip). */
            hdz_status_t ast;
            int have_ast = 0;
            if (now - last_hud >= 150000u) {
                last_hud = now;
                hdz_frontend_status(fe, &ast);
                have_ast = 1;
                radio_stats_t hrst;
                radio_stats(&hrst);
                for (int a = 0; a < 4; a++) __atomic_store_n(&g_hud_ant_pwr[a], hrst.ant_pwr[a], __ATOMIC_RELAXED);
                hud_update_state(last_peak, cur_gain, ant, ast.locked, ast.evm_db, ch_idx);
            }
            if (!have_ast && ((last_peak >= 1850u && now - last_agc >= 100000u) || now - last_agc >= 150000u)) {
                hdz_frontend_status(fe, &ast);
                have_ast = 1;
            }
            if (have_ast) {
                const int locked = ast.locked;
                if (locked) locked_us = now;
                else {
                    const uint64_t last = __atomic_load_n(&lctx.last_frame_us, __ATOMIC_ACQUIRE);
                    again = hdz_retry_after_loss(auto_band, now, locked_us, last);
                    if (again) break;
                }
                const uint64_t agc_period = locked ? 1500000u : 150000u;
                if ((last_peak >= 1850u && now - last_agc >= 100000u) || now - last_agc >= agc_period) {
                    last_agc = now;
                    int ng = cur_gain;
                    if (last_peak >= 1850u && cur_gain > RADIO_GAIN_MIN)
                        ng = cur_gain - 9;
                    else if (last_peak > (locked ? 1550u : 1200u) && cur_gain > RADIO_GAIN_MIN)
                        ng = cur_gain - 6;
                    else if (last_peak < (locked ? 250u : 200u) && cur_gain < 35)
                        ng = cur_gain + 6;
                    if (ng < RADIO_GAIN_MIN) ng = RADIO_GAIN_MIN;
                    if (ng > 35) ng = 35;
                    if (ng != cur_gain) { cur_gain = ng; radio_gain(cur_gain); }
                }
            }
            const uint64_t now_ui = now_us();
            const uint64_t last_f = __atomic_load_n(&lctx.last_frame_us, __ATOMIC_ACQUIRE);
            const uint64_t shown_f = __atomic_load_n(&lctx.shown_frames, __ATOMIC_RELAXED);
            const uint64_t grace_us = shown_f ? 1500000u : 500000u;
            if (now_ui - last_ui >= 250000u && (last_f == 0u || (now_ui > last_f && now_ui - last_f >= grace_us))) {
                last_ui = now_ui;
                hdz_status_t st;
                hdz_frontend_status(fe, &st);
                live_info_t in = { .gain_db = cur_gain, .peak = last_peak, .sync = st.acq_cp >= 0.5f,
                                   .locked = st.locked, .video = 0, .evm_db = st.evm_db, .cp = st.acq_cp };
                const int waited = now_ui - lctx.tuned_us > 4000000u;
                const char *hint = st.locked ? "WAITING FOR A WHOLE FRAME"
                                 : !waited ? "LOOKING FOR AN HDZERO SIGNAL"
                                 : in.sync ? "SIGNAL SEEN, NO LOCK YET"
                                 : est_dbm(last_peak, cur_gain) > -85 ? (band == HDZ_BAND_WIDE ? "SIGNAL TOO WEAK OR UNSUPPORTED MODE" : "SET THE VTX TO 540P60 NARROWBAND")
                                 : "NO SIGNAL: CHECK VTX CHANNEL AND POWER";
                draw_status_screen(&lctx, shown_f ? "PICTURE LOST" : st.locked ? "LOCKED" : "SEARCHING",
                                   shown_f ? HUD_RED : st.locked ? HUD_GREEN : HUD_AMBER, hint, &in);
            }
            if (now - last_log >= 2000000u) {
                last_log = now;
                hdz_status_t st;
                hdz_frontend_status(fe, &st);
                radio_stats_t rst;
                radio_stats(&rst);
                uint32_t df = usb_frames - prev_usb; prev_usb = usb_frames;
                const uint64_t log_shown = __atomic_load_n(&lctx.shown_frames, __ATOMIC_RELAXED);
                /* cyc: the hook's packer, core cycles a sample; its budget at 620 MHz and 20.48 MS/s is about 30 */
                char logline[512], timing[128];
                const uint64_t replaced = picture_report(&pic, timing, sizeof timing);
                snprintf(logline, sizeof logline,
                         "hdzero: %dMHz ant=%d usb/2s=%u ovr=%u rlost=%llu qdrop=%u cyc=%.1f ucyc=%.1f cpcyc=%.1f g=%ddB pk=%u locked=%d conj=%d cp=%.2f hr=%.2f pil=%.2f d=%d mode=%s frames=%llu shown=%llu rep=%llu evm=%.1fdB pauses=%u paused=%llu drop=%llu apwr=%u,%u,%u,%u %s\n",
                         freq_mhz, ant, df, rst.overruns, (unsigned long long)rst.ring_lost, wk.drops,
                         rst.packed ? (double)rst.pack_cycles / (double)rst.packed : 0.0,
                         rst.packed ? (double)rst.usb_cycles / (double)rst.packed : 0.0,
                         rst.packed ? (double)rst.cp_cycles / (double)rst.packed : 0.0,
                         cur_gain, last_peak, st.locked, st.conj, st.acq_cp, st.acq_hole, st.acq_pil, st.acq_d,
                         st.mode ? st.mode->name : "?",
                         (unsigned long long)st.frames, (unsigned long long)log_shown,
                         (unsigned long long)replaced, st.evm_db,
                         rst.pauses, (unsigned long long)rst.paused, (unsigned long long)st.dropped,
                         rst.ant_pwr[0], rst.ant_pwr[1], rst.ant_pwr[2], rst.ant_pwr[3], timing);
                if (g_later.running) later_to(LATER_LOG, "", logline, 0);
                else fputs(logline, stderr);
                if (picture_live(st.locked, now_ui, last_f, grace_us)) {
                    char val[64];
                    snprintf(val, sizeof val, "%s %.0fdB", st.mode ? st.mode->name : "HDZ", -st.evm_db);
                    write_home_status("green", val, detail, "Live", link_bars(st.evm_db));
                } else {
                    write_home_status("amber", "Searching", detail, "Wait", 0);
                }
            }
        }
stop_workers:
        if (first_f) radio_done();
        hud_update_state(0u, cur_gain, ant, 0, 0.0, ch_idx);
        pthread_mutex_lock(&wk.mu);
        wk.stop = 1;
        pthread_cond_signal(&wk.cv);
        pthread_mutex_unlock(&wk.mu);
        if (fe_started) pthread_join(fe_th, NULL);
        else { failed = 1; fprintf(stderr, "hdzero: decoder worker unavailable\n"); }
        hdz_frontend_destroy(fe);
        lctx.fe = NULL;
        stop_picture(&pic, pic_started ? &pic_th : NULL);
        __atomic_store_n(&lctx.shown_frames, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&lctx.last_frame_us, 0u, __ATOMIC_RELEASE);
        for (int s = 0; s < FE_Q_SLOTS; s++) {
            free(wk.buf[s]);
#if defined(__aarch64__)
            free(wk.buf_f16[s]);
#endif
            free(wk.iq_buf[s]);
        }
        pthread_mutex_destroy(&wk.mu);
        pthread_cond_destroy(&wk.cv);
        hdz_resampler_free(&rs);
        radio_stop();
        if (lctx.freq_mhz == freq_mhz && !again && !div_restart) break; /* exited due to stop or failure, not retune */
    }

    radio_close();
out_screen:
    return finish_live(&lctx, lock_fd, restore, failed);
}

/* ---- Live receiver (Sparrow2 Phase C standalone demodulator: ap_hdz + cp_hdz + CEVA-XC DSP) ---- */
static int run_live_s2(int freq_mhz, int band_sel, int use_nco, int gain_db, int show_osd,
                       const char *ap_path, const char *cp_path,
                       const char *boot_path, const char *rpc_path) {
    hdz_band_t band = (band_sel == HDZ_BAND_NARROW) ? HDZ_BAND_NARROW : HDZ_BAND_WIDE;
    const char *run_dir = getenv("TG_RUN_DIR");

    char lockp[256];
    snprintf(lockp, sizeof lockp, "%s/" TG_HDZERO_VIEW_LOCK, run_dir);
    int lock_fd = open(lockp, O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    if (lock_fd < 0) return 1;
    if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
        fprintf(stderr, "hdzero: another instance is already running\n");
        close(lock_fd);
        return 1;
    }

    hdz_settings_t set;
    const char *cfg_path = getenv("TG_CONFIG_FILE");
    if (!cfg_path || !*cfg_path) cfg_path = TG_PATH_CONFIG "/" TG_HDZERO_CONF_FILE;
    hdz_settings_read(cfg_path, &set);
    __atomic_store_n(&g_shape, set.shape, __ATOMIC_RELAXED);
    __atomic_store_n(&g_show_osd, access(cfg_path, F_OK) == 0 ? set.osd : show_osd, __ATOMIC_RELAXED);
    __atomic_store_n(&g_diversity, access(cfg_path, F_OK) == 0 ? set.diversity : 1, __ATOMIC_RELAXED);

    live_ctx_t lctx = { .freq_mhz = freq_mhz, .band = band };
    pthread_mutex_init(&lctx.screen_mu, NULL);
    int restore = 0, failed = 1;
    if (keys_start() < 0) goto out_screen;
    later_start();
    draw_status_screen(&lctx, "STARTING", HUD_WHITE, "BOOTING SPARROW2 PHASE C DEMODULATOR", NULL);
    if (!lctx.screen_ok) {
        fprintf(stderr, "hdzero: failed to open display\n");
        goto out_screen;
    }
    hud_start(hud_sample, cfg_path, on_hud_settings);

    char detail[96];
    snprintf(detail, sizeof detail, "%s %d MHz (%s S2)", hdz_ch_label(freq_mhz), freq_mhz, hdz_band_name(band));
    write_home_status("amber", "Starting", detail, "Start", 0);

    if (g_stop || !hdz_permitted(HDZ_READY)) goto out_screen;
    restore = 1;
    if (!s2_radio_present()) {
        int lrc = radio_load_s2(ap_path, cp_path, &g_stop);
        if (lrc < 0) {
            fprintf(stderr, "hdzero: failed to boot standalone Sparrow2 firmware\n");
            draw_status_screen(&lctx, "RADIO BOOT FAILED", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            goto out_screen;
        }
    }

    draw_status_screen(&lctx, "STARTING", HUD_WHITE, "BOOTING CEVA-XC DSP", NULL);
    if (s2_radio_open(boot_path, rpc_path) < 0) {
        fprintf(stderr, "hdzero: s2_radio_open failed\n");
        lctx.start_error = "DSP failed";
        draw_status_screen(&lctx, "DSP BOOT FAILED", HUD_RED, "SELECT CPU IN HDZERO SETTINGS", NULL);
        if (!g_stop) usleep(2000000);
        goto out_screen;
    }

    int ch_idx = hdz_ch_index(freq_mhz);
    if (ch_idx < 0) ch_idx = 0;

    failed = 0;
    while (!g_stop) {
        lctx.freq_mhz = freq_mhz;
        __atomic_store_n(&g_current, ch_idx, __ATOMIC_RELEASE);
        lctx.band = band;
        lctx.tuned_us = now_us();
        const int two_ant = __atomic_load_n(&g_diversity, __ATOMIC_RELAXED) ? 1 : 0;
        __atomic_store_n(&g_div_changed, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_hud_mrc, two_ant ? 12u : 0u, __ATOMIC_RELAXED);
        hud_update_state(0u, gain_db, 2, 0, 0.0, ch_idx);
        snprintf(detail, sizeof detail, "%s %d MHz (%s %d-ant S2)",
                 hdz_ch_label(freq_mhz), freq_mhz, hdz_band_name(band), two_ant ? 2 : 1);
        draw_status_screen(&lctx, "TUNING", HUD_WHITE, NULL, NULL);

        if (s2_radio_tune(freq_mhz, band == HDZ_BAND_NARROW, two_ant, gain_db, use_nco, 1) < 0 ||
            s2_radio_start(two_ant, 1) < 0) {
            failed = 1;
            fprintf(stderr, "hdzero: s2_radio tune/start failed at %d MHz\n", freq_mhz);
            draw_status_screen(&lctx, "TUNE FAILED", HUD_RED, "SEE HDZERO LOG", NULL);
            if (!g_stop) usleep(2000000);
            break;
        }

        const uint32_t rate = (band == HDZ_BAND_NARROW) ? 17000000u : RADIO_RATE_HDZ27;
        hdz_frontend_t *fe = hdz_frontend_create(rate, 0.0, 8, band);
        if (!fe) { failed = 1; s2_radio_stop(); break; }
        lctx.fe = fe;
        __atomic_store_n(&lctx.last_frame_us, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&lctx.shown_frames, 0u, __ATOMIC_RELAXED);

        pic_worker_t pic;
        pthread_t pic_th;
        if (!start_picture(&pic, &lctx, &pic_th)) {
            failed = 1;
            fprintf(stderr, "hdzero: picture worker unavailable\n");
            stop_picture(&pic, NULL);
            hdz_frontend_destroy(fe);
            s2_radio_stop();
            break;
        }
        hdz_frontend_set_row_cb(fe, on_live_row, &pic);

        static FILE *s2_dump;
        static int s2_dumped;
        static uint64_t s2_dump_bytes, s2_dump_limit;
        if (!s2_dumped && getenv("HDZ_DUMP")) {
            s2_dump = fopen(getenv("HDZ_DUMP"), "wb");
            s2_dumped = 1;
            long mb = getenv("HDZ_DUMP_MB") ? atol(getenv("HDZ_DUMP_MB")) : 16L;
            if (mb < 1L) mb = 1L;
            if (mb > 512L) mb = 512L;
            s2_dump_limit = (uint64_t)mb << 20;
        }

        write_home_status("amber", "Searching", detail, "Search", 0);
        uint64_t last_ui = 0u, last_hud = now_us(), last_log = last_hud;
        uint64_t prev_chunks = 0u;
        hdz_levels levels = { .gain = gain_db };
        int div_restart = 0;

        while (!g_stop) {
            if (retune(&ch_idx, &freq_mhz)) break;
            if (__atomic_exchange_n(&g_div_changed, 0, __ATOMIC_RELAXED)) { div_restart = 1; break; }

            size_t cnt = 0u;
            const struct s2_hdz_sym_pkt *pkts = s2_radio_next(200, &cnt);
            if (!pkts) {
                s2_radio_stats_t rst;
                s2_radio_stats(&rst);
                if (rst.failed) {
                    failed = 1;
                    fprintf(stderr, "hdzero (s2): USB 3.0 stream lost\n");
                    draw_status_screen(&lctx, "STREAM LOST", HUD_RED, "PRESS BACK AND START AGAIN", NULL);
                    usleep(2000000);
                    break;
                }
                continue;
            }

            if (s2_dump && cnt > 0u) {
                size_t bytes = cnt * sizeof pkts[0];
                if (fwrite(pkts, 1, bytes, s2_dump) == bytes) s2_dump_bytes += bytes;
                if (s2_dump_bytes >= s2_dump_limit) {
                    fclose(s2_dump);
                    s2_dump = NULL;
                    fprintf(stderr, "hdzero (s2): dump done (%llu MiB)\n", (unsigned long long)(s2_dump_bytes >> 20));
                }
            }

            for (size_t i = 0; i < cnt; i++) {
                if (pkts[i].magic != S2_HDZ_SYM_PKT_MAGIC) continue;
                hdz_frontend_push_s2_pkt(fe, pkts[i].sym_idx, pkts[i].ph, pkts[i].flags,
                                         pkts[i].inner_q15, pkts[i].evm_q15, pkts[i].band_pwr,
                                         pkts[i].dl_iq, pkts[i].nib, on_live_frame, &pic);
            }
            hdz_read_levels(&levels, pkts, cnt, two_ant);
            s2_radio_done();

            const uint64_t now = now_us();
            const uint64_t last_f = __atomic_load_n(&lctx.last_frame_us, __ATOMIC_ACQUIRE);
            const uint64_t shown_f = __atomic_load_n(&lctx.shown_frames, __ATOMIC_RELAXED);
            const uint64_t grace_us = shown_f ? 1500000u : 500000u;
            if (now - last_hud >= 150000u) {
                last_hud = now;
                hdz_status_t ast;
                hdz_frontend_status(fe, &ast);
                __atomic_store_n(&g_hud_ant_pwr[2], levels.a2 * levels.a2, __ATOMIC_RELAXED);
                __atomic_store_n(&g_hud_ant_pwr[3], levels.a3 * levels.a3, __ATOMIC_RELAXED);
                hud_update_state(levels.peak, levels.gain, 2, picture_live(ast.locked, now, last_f, grace_us),
                                 ast.evm_db, ch_idx);
            }

            if (now - last_ui >= 250000u && (last_f == 0u || (now > last_f && now - last_f >= grace_us))) {
                last_ui = now;
                hdz_status_t st;
                hdz_frontend_status(fe, &st);
                live_info_t in = { .gain_db = levels.gain, .peak = levels.peak, .sync = st.locked,
                                   .locked = st.locked, .video = 0, .evm_db = st.evm_db, .cp = st.acq_cp };
                const char *hint = st.locked ? "WAITING FOR A WHOLE FRAME"
                                 : (now - lctx.tuned_us > 4000000u) ? "NO SIGNAL: CHECK VTX CHANNEL AND POWER"
                                 : "SEARCHING FOR HDZERO";
                draw_status_screen(&lctx, shown_f ? "PICTURE LOST" : st.locked ? "LOCKED" : "SEARCHING",
                                   shown_f ? HUD_RED : st.locked ? HUD_GREEN : HUD_AMBER, hint, &in);
            }

            if (now - last_log >= 2000000u) {
                last_log = now;
                hdz_status_t st;
                hdz_frontend_status(fe, &st);
                s2_radio_stats_t rst;
                s2_radio_stats(&rst);
                uint64_t dc = rst.chunks - prev_chunks;
                prev_chunks = rst.chunks;
                const uint64_t log_shown = __atomic_load_n(&lctx.shown_frames, __ATOMIC_RELAXED);
                char logline[512], timing[128];
                const uint64_t replaced = picture_report(&pic, timing, sizeof timing);
                snprintf(logline, sizeof logline,
                         "hdzero (s2): %dMHz %d-ant chunks/2s=%llu rdrop=%u locked=%d mode=%s frames=%llu shown=%llu rep=%llu drop=%llu evm=%.1fdB %s\n",
                         freq_mhz, two_ant ? 2 : 1, (unsigned long long)dc, rst.ring_drops,
                         st.locked, st.mode ? st.mode->name : "?",
                         (unsigned long long)st.frames, (unsigned long long)log_shown,
                         (unsigned long long)replaced,
                         (unsigned long long)st.dropped, st.evm_db, timing);
                if (g_later.running) later_to(LATER_LOG, "", logline, 0);
                else fputs(logline, stderr);
                if (picture_live(st.locked, now, last_f, grace_us)) {
                    char val[64];
                    snprintf(val, sizeof val, "%s %.0fdB", st.mode ? st.mode->name : "HDZ", -st.evm_db);
                    write_home_status("green", val, detail, "Live", link_bars(st.evm_db));
                } else {
                    write_home_status("amber", "Searching", detail, "Wait", 0);
                }
            }
        }

        __atomic_store_n(&g_hud_mrc, two_ant ? 12u : 0u, __ATOMIC_RELAXED);
        hud_update_state(0u, gain_db, 2, 0, 0.0, ch_idx);
        s2_radio_stop();
        {
            s2_radio_stats_t fst;
            s2_radio_stats(&fst);
            fprintf(stderr, "hdzero (s2): stopped (chunks=%llu ap_ovr=%u ap_avg=%u us [dsp=%u ap=%u] max=%u us)\n",
                    (unsigned long long)fst.chunks, fst.ap_overruns, fst.ap_avg_proc_us,
                    fst.ap_avg_dsp_us, fst.ap_avg_ap_us, fst.ap_max_proc_us);
        }
        stop_picture(&pic, &pic_th);
        hdz_frontend_destroy(fe);
        lctx.fe = NULL;
        __atomic_store_n(&lctx.shown_frames, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&lctx.last_frame_us, 0u, __ATOMIC_RELEASE);
        if (lctx.freq_mhz == freq_mhz && !div_restart) break;
    }

    s2_radio_close();
out_screen:
    return finish_live(&lctx, lock_fd, restore, failed);
}

/* Only the two receive engines are shipped. Diagnostics which would leave
 * a different radio running after the lock is released are not exposed. */
static int dispatch(int argc, char **argv) {
    const char *hook = TG_PATH_CURRENT TG_HDZERO_ASSETS "radio_hook.bin";
    const int scan = !strcmp(argv[1], "scan");
    const int replay = !strcmp(argv[1], "--replay");
    int freq = 0, gain = 12, osd = 1, dsp = 0, band = -1;
    const char *out = NULL, *ppm = NULL;
    uint32_t rate = 40000000u;
    double offset = 0.0;
    int bench = 0;
    for (int i = replay ? 3 : scan ? 2 : 1; i < argc; i++) {
        const char *key = argv[i];
        if (replay && !strcmp(key, "--bench-nv12")) { bench = 1; continue; }
        if (++i == argc) return 1;
        const char *arg = argv[i];
        if (!strcmp(key, "-f")) freq = atoi(arg);
        else if (!strcmp(key, "--gain")) gain = atoi(arg);
        else if (!strcmp(key, "--osd")) osd = atoi(arg);
        else if (!strcmp(key, "--engine")) {
            dsp = !strcmp(arg, "s2");
            if (!dsp && strcmp(arg, "hook")) return 1;
        } else if (!strcmp(key, "--band")) {
            if (!strcmp(arg, "wide")) band = HDZ_BAND_WIDE;
            else if (!strcmp(arg, "narrow")) band = HDZ_BAND_NARROW;
            else if (strcmp(arg, "auto")) return 1;
        } else if (replay && !strcmp(key, "--ppm")) ppm = arg;
        else if (replay && !strcmp(key, "--offset")) offset = atof(arg);
        else if (replay && !strcmp(key, "--rate")) rate = (uint32_t)strtoul(arg, NULL, 10);
        else if (scan && !strcmp(key, "--out")) out = arg;
        else return 1;
    }
    if (replay) return rate ? run_replay(argv[2], rate, band, offset, ppm, bench) : 1;
    if (gain < 0 || gain > 35 || g_stop) return 1;
    if (scan) return out ? run_scan(gain, hook, out) : 1;
    if (hdz_ch_index(freq) < 0) return 1;
    if (!dsp) return run_live(freq, band, 0, gain, osd, hook);

    const char *ap = TG_PATH_CURRENT TG_HDZERO_ASSETS "ap_hdz.bin";
    const char *cp = TG_PATH_CURRENT TG_HDZERO_ASSETS "cp_hdz.bin";
    const char *boot = TG_PATH_CURRENT TG_HDZERO_ASSETS "dsp_boot.bin";
    const char *rpc = TG_PATH_CURRENT TG_HDZERO_ASSETS "dsp_rpc.bin";
    if (band < 0 || access(ap, R_OK) || access(cp, R_OK) || access(boot, R_OK) || access(rpc, R_OK)) {
        fprintf(stderr, "hdzero: DSP requires a resolved band and all receiver assets\n");
        return 1;
    }
    return run_live_s2(freq, band, 1, gain, osd, ap, cp, boot, rpc);
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    signal(SIGCHLD, SIG_DFL);
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    hdz_blocks_init();
    if (!strcmp(argv[1], "--replay")) return argc >= 3 ? dispatch(argc, argv) : 1;

    const char *dir = getenv("TG_RUN_DIR");
    if (!dir || !*dir) return 1;
    const int lock = tg_radio_claim();
    if (lock < 0) {
        fprintf(stderr, "hdzero: cannot take the radio: %s\n", strerror(errno));
        return 1;
    }
    if (!hdz_permitted(HDZ_READY)) {
        write_home_status("red", "HDZero refused", "O4 armed or status unavailable", "Busy", 0);
        close(lock);
        return 1;
    }
    if (!isatty(STDERR_FILENO)) {
        char logp[256];
        snprintf(logp, sizeof logp, "%s/%s", dir, TG_HDZERO_LOG_FILE);
        if (freopen(logp, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
    }
    const int rc = dispatch(argc, argv);
    close(lock);
    if (!rc && g_search && !g_terminating) {
        execl(TG_PATH_CURRENT TG_HDZERO_CHANNELS, "channels", "--entry-search", (char *)NULL);
        return 1;
    }
    return rc;
}
