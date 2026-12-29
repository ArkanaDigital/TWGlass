// SPDX-License-Identifier: AGPL-3.0-or-later
/* mod_music_view: shows what the Music program draws. Its canvas is a sheet over DJI's screen
 * (display-hook), a film's pictures go to the display's video layer below. It runs inside
 * dji_glasses, the Music program in a process of its own.
 *
 * There is no lock here, on purpose. The first version held one while it pushed a film's picture
 * and took it again in display-hook's callbacks: DJI's UI and this thread waited for each other
 * for good (docs/safety.md, 2026-12-26). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "api.h"
#include "music_shm.h"
#include "tg_music_contract.h"

static void sv_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#include "video_plane.h"

#define LOOKS_MS 200        /* so often: is the program still there */

static volatile int g_run;
static pthread_t g_thread;
/* The screen that is shown. music_row() runs in other threads, but only while its sheet is on. */
static music_shm *g_m;
static odji_sheet_t g_sheet;

static void sv_log(const char *fmt, ...) {
    FILE *f = fopen(TG_N3_VIEW_LOG, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(f, "%lld ", (long long)time(NULL));
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

/* ---- the canvas over DJI's screen ----------------------------------------------------------------- */

/* Straight alpha over what the display takes, premultiplied. */
static inline uint32_t over(uint32_t d, uint32_t s) {
    const unsigned a = s >> 24;
    if (a >= 200u) return s | 0xff000000u;     /* N3's bright UI wallpaper must not show through a sheet */
    const unsigned ia = 255 - a;
    const unsigned r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * ia + 127) / 255;
    const unsigned g = (((s >> 8) & 255) * a + ((d >> 8) & 255) * ia + 127) / 255;
    const unsigned b = ((s & 255) * a + (d & 255) * ia + 127) / 255;
    return (a + ((d >> 24) * ia + 127) / 255) << 24 | r << 16 | g << 8 | b;
}

static void music_row(uint32_t *px, int y) {
    uint32_t *to = px + g_sheet.x;
    if (g_m->film) memset(to, 0, (size_t)g_sheet.w * 4);
    if (!music_get(&g_m->row[y])) return;
    const uint32_t *from = g_m->canvas + (size_t)(y - g_sheet.y) * (size_t)g_sheet.w;
    for (int i = 0; i < g_sheet.w; i++) if (from[i] >> 24) to[i] = over(to[i], from[i]);
}

/* ---- the film's picture --------------------------------------------------------------------------- */

static void show_picture(uint32_t n) {
    vp_buf_t *b = vp_get(MUSIC_PANEL_W, MUSIC_PANEL_H, now_us());
    if (b) memcpy(b->px, g_m->pixels, MUSIC_FRAME_BYTES);
    music_set(&g_m->taken, n);
    music_wake(&g_m->answers);
    if (b) vp_push(b, now_us(), 0);
    else if (g_vp.disp) vp_miss();
}

/* DJI's own live view has the video layer: a film is not to cover it. */
static int layer_taken(void) { return !vp_get(MUSIC_PANEL_W, MUSIC_PANEL_H, now_us()) && !g_vp.disp; }

/* ---- one screen of the program, from its opening to its end --------------------------------------- */

static int is_gone(const music_shm *m) { return kill(m->owner, 0) && errno == ESRCH; }

/* What a program that died has left. With its flag there DJI's UI gets no more keys (input-guard). */
static void take_away(ino_t ino) {
    struct stat st;
    if (!stat(TG_N3_UI_SHM, &st) && st.st_ino != ino) return;       /* the next screen is open, the flag is its own */
    unlink(TG_N3_UI_SHM);
    unlink(TG_N3_FLAG);
    sv_log("the program is gone");
}

static music_shm *map_screen(ino_t *ino) {
    struct stat st;
    const int fd = open(TG_N3_UI_SHM, O_RDWR | O_CLOEXEC);
    if (fd < 0) return NULL;
    music_shm *m = MAP_FAILED;
    if (!fstat(fd, &st) && (size_t)st.st_size == sizeof *m)
        m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return NULL;
    const int ours = m->magic == MUSIC_UI_MAGIC && m->version == MUSIC_SHM_VERSION, gone = ours && is_gone(m);
    if (gone) take_away(st.st_ino);
    if (!ours || gone || music_get(&m->closed) || music_get(&m->state) == MUSIC_REFUSED ||
        m->x < 0 || m->y < 0 || m->w <= 0 || m->h <= 0 || m->w > MUSIC_PANEL_W - m->x || m->h > MUSIC_PANEL_H - m->y) {
        munmap(m, sizeof *m);
        return NULL;
    }
    *ino = st.st_ino;
    return m;
}

/* 1: the program has closed this screen, opened another one or is gone. */
static int over_with(ino_t ino) {
    struct stat st;
    if (music_get(&g_m->closed) || (!stat(TG_N3_UI_SHM, &st) && st.st_ino != ino)) return 1;
    if (!is_gone(g_m)) return 0;
    take_away(ino);
    return 1;
}

static void show_screen(odji_sheet_fn sheet, ino_t ino) {
    static uint32_t drawn[MUSIC_PANEL_H];       /* the rows as they are on the screen */
    uint32_t picture = 0;
    uint64_t looked = now_us();
    g_sheet = (odji_sheet_t){ g_m->x, g_m->y, g_m->w, g_m->h, music_row };
    const int refused = g_m->film && layer_taken();
    music_set(&g_m->state, refused ? MUSIC_REFUSED : MUSIC_SHOWN);
    music_wake(&g_m->answers);
    sv_log("%s %s at %d,%d %dx%d", g_m->film ? "film" : "card", refused ? "refused" : "shown", g_m->x, g_m->y, g_m->w, g_m->h);
    memset(drawn, 0, sizeof drawn);
    for (int first = 1; !refused; first = 0) {
        const uint32_t seen = music_get(&g_m->changes);
        uint8_t changed[MUSIC_PANEL_H] = { 0 };
        int any = first;
        for (int y = 0; y < MUSIC_PANEL_H; y++) {
            const uint32_t n = music_get(&g_m->row[y]);
            if (n == drawn[y]) continue;
            drawn[y] = n;
            any = changed[y] = 1;
        }
        if (any) sheet(ODJI_SHEET_MUSIC, &g_sheet, changed);
        const uint32_t n = music_get(&g_m->picture);
        if (n != picture) show_picture(picture = n);
        const uint64_t now = now_us();
        if (!g_run || music_get(&g_m->closed)) break;
        if (now - looked >= LOOKS_MS * 1000u) {
            looked = now;
            if (over_with(ino)) break;
        }
        music_wait(&g_m->changes, seen, LOOKS_MS);
    }
    if (!refused) sheet(ODJI_SHEET_MUSIC, NULL, NULL);
    vp_close();
    g_vp.retry_us = 0;
    sv_log("DJI's screen again");
}

static void *worker(void *arg) {
    odji_sheet_fn sheet = NULL;
    ino_t ino;
    while (g_run) {
        if (!sheet) sheet = (odji_sheet_fn)dlsym(RTLD_DEFAULT, "odji_display_hook_sheet");
        if (sheet && (g_m = map_screen(&ino))) {
            show_screen(sheet, ino);
            munmap(g_m, sizeof *g_m);
            g_m = NULL;
        }
        usleep(50000);
    }
    return arg;
}

/* ---- loader entry ------------------------------------------------------------------------------- */

static int is_ui(void) {
    char comm[32] = { 0 };
    FILE *f = fopen("/proc/self/comm", "r");
    if (!f) return 0;
    if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
    fclose(f);
    return strstr(comm, "dji_glasses") != NULL;
}

static int mv_init(void) {
    if (!is_ui()) return 0;
    g_run = 1;
    if (pthread_create(&g_thread, NULL, worker, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    return 0;
}

static void mv_exit(void) {
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thread, NULL);
}

static const odji_mod_t MOD = {
    .name = "music-view",
    .version = "0.1.0",
    .api_version = ODJI_MOD_API_VERSION,
    .init = mv_init,
    .exit = mv_exit,
    .register_menu = NULL,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void) { return &MOD; }
