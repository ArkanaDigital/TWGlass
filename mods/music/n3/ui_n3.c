// SPDX-License-Identifier: AGPL-3.0-or-later
/* N3 platform part of tg_ui for the Music program: the same font atlases and drawing code as
 * Goggles 3, with its finished rows in a RAM file that mod_music_view shows, and buttons read
 * straight from the goggles' input devices while input-guard holds the stock UI back. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>

#include "tgc.h"
#include "ui_internal.h"
#include "music_shm.h"
#include "tg_music_contract.h"

/* ---- the G3 font atlases, in the program ---------------------------------------------------- */

#define MUSIC_EMBED(name, file) \
    __asm__(".pushsection .rodata\n.balign 4\n.global n3f_" #name "\n.hidden n3f_" #name \
            "\nn3f_" #name ":\n.incbin \"" MUSIC_FONTS "/" file "\"\n.global n3f_" #name "_end\n.hidden n3f_" #name "_end" \
            "\nn3f_" #name "_end:\n.popsection\n")
MUSIC_EMBED(body, "body.tgf");
MUSIC_EMBED(strong, "strong.tgf");
MUSIC_EMBED(small, "small.tgf");
MUSIC_EMBED(title, "title.tgf");
MUSIC_EMBED(mono, "mono.tgf");

extern const uint8_t n3f_body[], n3f_body_end[];
extern const uint8_t n3f_strong[], n3f_strong_end[];
extern const uint8_t n3f_small[], n3f_small_end[];
extern const uint8_t n3f_title[], n3f_title_end[];
extern const uint8_t n3f_mono[], n3f_mono_end[];

static volatile sig_atomic_t g_stop;
static void on_stop(int sig) { (void)sig; g_stop = 1; }

void ui_log(tg_ui *ui, char level, const char *fmt, ...) {
    char line[512], path[TGC_PATH_MAX];
    int n = snprintf(line, sizeof line, "%lld %c %s: ", (long long)tgc_now_ms(), level, ui ? ui->app : "ui");
    va_list ap;
    va_start(ap, fmt);
    if (n > 0 && (size_t)n < sizeof line) vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    tgc_join(path, sizeof path, getenv("TG_RUN_DIR") ? getenv("TG_RUN_DIR") : "/tmp", TG_MUSIC_LOG);
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    size_t len = strlen(line);
    if (len + 1 < sizeof line) { line[len++] = '\n'; line[len] = 0; }
    if (write(fd, line, len) < 0) {}
    close(fd);
}

static int put_font(const char *name, const uint8_t *data, size_t n) {
    char path[TGC_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", TG_N3_FONTS, name);
    struct stat st;
    if (stat(path, &st) == 0 && (size_t)st.st_size == n) return 0;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    size_t k = 0;
    while (k < n) {
        ssize_t w = write(fd, data + k, n - k);
        if (w < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        k += (size_t)w;
    }
    return close(fd);
}

static int ensure_fonts(void) {
    tgc_mkdirs(TG_N3_FONTS, 0755);
    return put_font("body.tgf", n3f_body, (size_t)(n3f_body_end - n3f_body)) ||
           put_font("strong.tgf", n3f_strong, (size_t)(n3f_strong_end - n3f_strong)) ||
           put_font("small.tgf", n3f_small, (size_t)(n3f_small_end - n3f_small)) ||
           put_font("title.tgf", n3f_title, (size_t)(n3f_title_end - n3f_title)) ||
           put_font("mono.tgf", n3f_mono, (size_t)(n3f_mono_end - n3f_mono)) ? -1 : 0;
}

/* ---- the screen that mod_music_view shows ------------------------------------------------------- */

#define CANVAS_BYTES ((size_t)TG_UI_W * TG_UI_H * 4)
#define ANSWERS_MS 2000     /* the view, on a film */
#define TAKES_MS 40         /* the view, a picture */
#define OPENING TG_N3_UI_SHM ".new"
#ifndef LIVE_FILES
#define LIVE_FILES "/tmp/odji-sdr-shm.bin", "/tmp/odji-sdr-canvas.bin"      /* there while sdr-view shows analog or HDZero */
#endif

static music_shm *g_shm;    /* of the screen that is open */
static int g_fd = -1;
static ino_t g_ino;
static int g_top, g_bottom; /* the rows over a film's picture */

/* A film covers the whole screen and has the layer that this needs. */
static int live_video(void) {
    static const char *const files[] = { LIVE_FILES };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) if (!access(files[i], F_OK)) return 1;
    return 0;
}

/* Takes the memory first: writing to a RAM disk that is full would end the program. */
static int room(const void *at, size_t n) {
    return fallocate(g_fd, 0, (const char *)at - (const char *)g_shm, (off_t)n);
}

static void close_shm(void) {
    struct stat st;
    if (g_shm) {
        music_set(&g_shm->closed, 1);
        music_wake(&g_shm->changes);
        if (!stat(TG_N3_UI_SHM, &st) && st.st_ino == g_ino) unlink(TG_N3_UI_SHM);
        munmap(g_shm, sizeof *g_shm);
    }
    if (g_fd >= 0) close(g_fd);
    g_shm = NULL;
    g_fd = -1;
}

/* A new file for each screen, complete before it gets its name. Its memory goes back with the screen. */
static int open_shm(int film, int x, int y, int w, int h) {
    struct stat st;
    g_fd = open(OPENING, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (g_fd < 0) return -1;
    void *m = ftruncate(g_fd, sizeof *g_shm) || fstat(g_fd, &st) ? MAP_FAILED :
              mmap(NULL, sizeof *g_shm, PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, 0);
    if (m != MAP_FAILED) {
        g_shm = m;
        g_ino = st.st_ino;
        g_top = g_bottom = 0;
        if (!room(g_shm, offsetof(music_shm, canvas)) && (!film || !room(g_shm->pixels, sizeof g_shm->pixels))) {
            g_shm->magic = MUSIC_UI_MAGIC;
            g_shm->version = MUSIC_SHM_VERSION;
            g_shm->owner = getpid();
            g_shm->film = (uint32_t)film;
            g_shm->x = x; g_shm->y = y; g_shm->w = w; g_shm->h = h;
            if (!rename(OPENING, TG_N3_UI_SHM)) return 0;
        }
    }
    unlink(OPENING);
    close_shm();
    return -1;
}

/* A film's pictures need a layer of the display that live video may have. The view knows. */
static int view_agrees(void) {
    const int64_t end = tgc_mono_ms() + ANSWERS_MS;
    for (;;) {
        const uint32_t seen = music_get(&g_shm->answers), state = music_get(&g_shm->state);
        const int64_t left = end - tgc_mono_ms();
        if (state != MUSIC_ASKED || left <= 0) return state == MUSIC_SHOWN;
        music_wait(&g_shm->answers, seen, (int)left);
    }
}

/* Hands over which of the canvas' rows from..to have changed. Outside top..bottom they are clear.
 * The view reads them at any time, so nothing half drawn may be seen there. */
static int hand_over(const tg_ui *ui, int from, int to, int top, int bottom) {
    static const uint32_t clear[TG_UI_W];
    const size_t n = (size_t)g_shm->w * 4;
    int any = 0;
    for (int y = from; y < to; y++) {
        const uint32_t *src = y < top || y >= bottom ? clear : ui->px + (size_t)y * TG_UI_W + g_shm->x;
        uint32_t *dst = g_shm->canvas + (size_t)(y - g_shm->y) * (size_t)g_shm->w;
        if (g_shm->row[y] ? !memcmp(dst, src, n) : !src[0] && !memcmp(src, src + 1, n - 4)) continue;
        if (!g_shm->row[y] && room(dst, n)) continue;
        memcpy(dst, src, n);
        music_set(&g_shm->row[y], g_shm->changes + 1);
        any = 1;
    }
    return any;
}

static void flag_on(void) {
    const int fd = open(TG_N3_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
}
static void flag_off(void) { unlink(TG_N3_FLAG); }

#ifdef TG_AVATAR_N3
uint32_t avatar_frame(void) { return g_shm ? music_get(&g_shm->picture) : 0; }
#endif

uint32_t *tg_ui_pixels(tg_ui *ui) { return ui->px; }

/* ---- buttons ------------------------------------------------------------------------------------ */

/* N3 uses the same evdev nodes and codes as Goggles 3 (contract/device.json keys). */
static void key_open_one(tg_ui *ui, int i) {
    if (ui->key_fd[i] >= 0) return;
    const char *devs[2] = { TG_KEY_BACK_DEV, TG_KEY_UP_DEV };
    char p[64];
    snprintf(p, sizeof p, "%s/%s", TG_PATH_INPUT_DIR, devs[i]);
    ui->key_fd[i] = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (ui->key_fd[i] < 0) return;
    ioctl(ui->key_fd[i], EVIOCGRAB, 1);
}

static int keys_open(tg_ui *ui) {
    for (int i = 0; i < 2; i++) key_open_one(ui, i);
    return 0;
}
static void keys_close(tg_ui *ui) {
    for (int i = 0; i < 2; i++) if (ui->key_fd[i] >= 0) { close(ui->key_fd[i]); ui->key_fd[i] = -1; }
}

static const struct { const char *dev; int code; int key; } KEYMAP[] = {
    { TG_KEY_UP_DEV, TG_KEY_UP_CODE, TG_UI_UP },       { TG_KEY_DOWN_DEV, TG_KEY_DOWN_CODE, TG_UI_DOWN },
    { TG_KEY_LEFT_DEV, TG_KEY_LEFT_CODE, TG_UI_LEFT }, { TG_KEY_RIGHT_DEV, TG_KEY_RIGHT_CODE, TG_UI_RIGHT },
    { TG_KEY_OK_DEV, TG_KEY_OK_CODE, TG_UI_OK },       { TG_KEY_BACK_DEV, TG_KEY_BACK_CODE, TG_UI_BACK },
};

#define UI_KEY_BACK_HELD 100

int tg_ui_key(tg_ui *ui, int timeout_ms) {
    int64_t end = timeout_ms < 0 ? -1 : tgc_mono_ms() + timeout_ms;
    const char *devs[2] = { TG_KEY_BACK_DEV, TG_KEY_UP_DEV };
    while (!g_stop) {
        const int64_t now = tgc_mono_ms();
        if (ui->back_down_ms && now - ui->back_down_ms >= 1500) { ui->back_down_ms = 0; return TG_UI_EXIT; }
        if (!ui->popup && live_video()) return TG_UI_EXIT;
        if (end >= 0 && now >= end) return TG_UI_NONE;
        for (int i = 0; i < 2; i++) key_open_one(ui, i);
        struct pollfd pf[2] = { { ui->key_fd[0], POLLIN, 0 }, { ui->key_fd[1], POLLIN, 0 } };
        int wait = end >= 0 && end - now < 100 ? (int)(end - now) : 100;
        int r = poll(pf, 2, wait);
        if (r < 0 && errno != EINTR) return TG_UI_EXIT;
        if (r <= 0) continue;
        for (int i = 0; i < 2; i++) {
            if (pf[i].revents & (POLLERR | POLLHUP | POLLNVAL)) return TG_UI_EXIT;
            if (!(pf[i].revents & POLLIN)) continue;
            struct input_event ev;
            while (read(ui->key_fd[i], &ev, sizeof ev) == (ssize_t)sizeof ev) {
                if (ev.type != EV_KEY) continue;
                if (!ui->console && tgc_mono_ms() - ui->opened_ms < 400) continue;   /* the press that opened us */
                for (size_t k = 0; k < sizeof KEYMAP / sizeof KEYMAP[0]; k++) {
                    if (strcmp(KEYMAP[k].dev, devs[i]) || KEYMAP[k].code != ev.code) continue;
                    if (ui->console && !ui_key_fresh(&ui->pressed, KEYMAP[k].key, ev.value)) continue;
                    if (KEYMAP[k].key == TG_UI_BACK) {
                        if (ev.value == 1) ui->back_down_ms = tgc_mono_ms();
                        else if (ev.value == 0 && ui->back_down_ms) { ui->back_down_ms = 0; return TG_UI_BACK; }
                    } else if (ev.value == 1 || (ev.value == 2 && KEYMAP[k].key != TG_UI_OK)) {
                        ui->held = ev.value == 2;
                        return KEYMAP[k].key;
                    }
                }
            }
        }
    }
    return TG_UI_EXIT;
}

int tg_ui_held(tg_ui *ui) { return ui->held; }
void tg_ui_key_sounds(tg_ui *ui) { ui->key_sounds = 0; }
void tg_ui_key_sound(tg_ui *ui, int k) { (void)ui; (void)k; }

/* ---- open, present, close ----------------------------------------------------------------------- */

static tg_ui *open_at(const char *app, int film, int x, int y, int w, int h) {
    tg_ui *ui = film && live_video() ? NULL : calloc(1, sizeof *ui);
    if (!ui) return NULL;
    ui->key_fd[0] = ui->key_fd[1] = -1;
    ui->lease_fd = ui->sound_fd = ui->popup_fd = ui->popup_lock = -1;
    snprintf(ui->app, sizeof ui->app, "%s", app ? app : "music");
    ui->pop_x = x; ui->pop_y = y; ui->pop_w = w; ui->pop_h = h;
    ui->popup = !film;              /* draw.c uses the opening rect for a popup; films cover the screen */
    ui->opened_ms = tgc_mono_ms();
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    signal(SIGHUP, SIG_IGN);
    if (ensure_fonts() < 0 || ui_fonts_load(ui, TG_N3_FONTS) < 0) { free(ui); return NULL; }
    /* What is drawn here is handed over when it is finished. Only the rows that are drawn take memory. */
    ui->px = mmap(NULL, CANVAS_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ui->px == MAP_FAILED || open_shm(film, x, y, w, h) < 0) {
        ui_log(ui, 'E', "no memory for the screen");
        if (ui->px != MAP_FAILED) munmap(ui->px, CANVAS_BYTES);
        ui_fonts_free(ui);
        free(ui);
        return NULL;
    }
    flag_on();
    keys_open(ui);
    if (film && !view_agrees()) {
        ui_log(ui, 'W', "%s", music_get(&g_shm->state) == MUSIC_REFUSED ? "live video has the screen" : "the view does not answer");
        tg_ui_close(ui);
        return NULL;
    }
    ui_log(ui, 'I', "opened %s, %s at %d,%d %dx%d", ui->app, film ? "a film" : "a card", x, y, w, h);
    return ui;
}

tg_ui *tg_ui_open(const char *app) { return open_at(app, 1, 0, 0, TG_UI_W, TG_UI_H); }

tg_ui *tg_ui_open_popup_at(const char *app, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || x > TG_UI_W - w || y > TG_UI_H - h) return NULL;
    return open_at(app, 0, x, y, w, h);
}

int tg_ui_present(tg_ui *ui) {
    if (!g_shm) return -1;
    const int top = g_shm->y, bottom = top + g_shm->h;
    if (hand_over(ui, top, bottom, top, bottom)) music_wake(&g_shm->changes);
    return 0;
}

/* The picture has a layer of its own here: without `draw` it stays as it is. */
int tg_ui_present_over(tg_ui *ui, tg_ui_picture draw, void *user, int top, int bottom, int64_t at) {
    if (!g_shm) return -1;
    if (top < 0) top = 0;
    if (bottom > TG_UI_H) bottom = TG_UI_H;
    if (bottom <= top) top = bottom = g_top;
    if (draw) {
        /* The last one is still being copied. A view that is late gets a torn picture, the film goes on. */
        const int64_t end = tgc_mono_ms() + TAKES_MS;
        for (;;) {
            const uint32_t seen = music_get(&g_shm->answers);
            const int64_t left = end - tgc_mono_ms();
            if (music_get(&g_shm->taken) == g_shm->picture || left <= 0) break;
            music_wait(&g_shm->answers, seen, (int)left);
        }
        draw(user, 0, MUSIC_PANEL_H, g_shm->pixels, g_shm->pixels + MUSIC_STRIDE * MUSIC_PANEL_H, MUSIC_STRIDE);
        const int64_t wait = at - tgc_mono_ms();
        if (wait > 0) usleep((useconds_t)wait * 1000);
        music_set(&g_shm->picture, g_shm->picture + 1);
    }
    const int any = hand_over(ui, top < g_top ? top : g_top, bottom > g_bottom ? bottom : g_bottom, top, bottom);
    g_top = top;
    g_bottom = bottom;
    if (draw || any) music_wake(&g_shm->changes);
    return 0;
}

void tg_ui_close(tg_ui *ui) {
    if (!ui) return;
    flag_off();                     /* first: the view takes it away for a dead program only while a screen is open */
    close_shm();
    keys_close(ui);
    ui_log(ui, 'I', "closed");
    ui_fonts_free(ui);
    munmap(ui->px, CANVAS_BYTES);
    free(ui);
}
