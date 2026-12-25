// SPDX-License-Identifier: AGPL-3.0-or-later
/* N3 platform part of tg_ui for the Music program: the same font atlases and drawing code as
 * Goggles 3, with the canvas in a RAM file that mod_music_view shows, and buttons read straight
 * from the goggles' input devices while input-guard holds the stock UI back. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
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

/* ---- shared files ------------------------------------------------------------------------------- */

static music_ui_shm *g_ui_map;
static int g_ui_fd = -1;
static music_video_shm *g_vid_map;
static int g_vid_fd = -1;

static void *map_file(const char *path, size_t size, int *out_fd) {
    const int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0 || ((size_t)st.st_size < size && ftruncate(fd, (off_t)size) < 0)) { close(fd); return NULL; }
    void *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { close(fd); return NULL; }
    *out_fd = fd;
    return m;
}

static void unmap_files(void) {
    if (g_ui_map) { munmap(g_ui_map, sizeof *g_ui_map); g_ui_map = NULL; }
    if (g_ui_fd >= 0) { close(g_ui_fd); g_ui_fd = -1; }
    if (g_vid_map) { munmap(g_vid_map, sizeof *g_vid_map); g_vid_map = NULL; }
    if (g_vid_fd >= 0) { close(g_vid_fd); g_vid_fd = -1; }
}

static int map_shm(void) {
    if (!g_ui_map) {
        g_ui_map = map_file(TG_N3_UI_SHM, sizeof *g_ui_map, &g_ui_fd);
        if (!g_ui_map) return -1;
        if (g_ui_map->magic != MUSIC_UI_MAGIC || g_ui_map->version != MUSIC_SHM_VERSION) {
            memset(g_ui_map, 0, sizeof *g_ui_map);
            g_ui_map->magic = MUSIC_UI_MAGIC;
            g_ui_map->version = MUSIC_SHM_VERSION;
        }
    }
    if (!g_vid_map) {
        g_vid_map = map_file(TG_N3_VIDEO_SHM, sizeof *g_vid_map, &g_vid_fd);
        if (!g_vid_map) return -1;
        if (g_vid_map->magic != MUSIC_VIDEO_MAGIC || g_vid_map->version != MUSIC_SHM_VERSION) {
            memset(g_vid_map, 0, sizeof *g_vid_map);
            g_vid_map->magic = MUSIC_VIDEO_MAGIC;
            g_vid_map->version = MUSIC_SHM_VERSION;
        }
    }
    return 0;
}

static void flag_on(void) {
    const int fd = open(TG_N3_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
}
static void flag_off(void) { unlink(TG_N3_FLAG); }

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

static tg_ui *open_at(const char *app, int mode, int x, int y, int w, int h) {
    tg_ui *ui = calloc(1, sizeof *ui);
    if (!ui) return NULL;
    ui->key_fd[0] = ui->key_fd[1] = -1;
    ui->lease_fd = ui->sound_fd = ui->popup_fd = ui->popup_lock = -1;
    snprintf(ui->app, sizeof ui->app, "%s", app ? app : "music");
    ui->pop_x = x; ui->pop_y = y; ui->pop_w = w; ui->pop_h = h;
    ui->popup = mode == 1;          /* draw.c uses the opening rect for a popup; films cover the screen */
    ui->opened_ms = tgc_mono_ms();
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    signal(SIGHUP, SIG_IGN);
    if (ensure_fonts() < 0 || ui_fonts_load(ui, TG_N3_FONTS) < 0) { free(ui); return NULL; }
    if (map_shm() < 0) { ui_fonts_free(ui); free(ui); return NULL; }
    ui->px = g_ui_map->canvas;
    memset(ui->px, 0, (size_t)TG_UI_W * TG_UI_H * 4);
    g_ui_map->x = x; g_ui_map->y = y; g_ui_map->w = w; g_ui_map->h = h;
    g_ui_map->ovl_top = g_ui_map->ovl_bottom = 0;
    g_ui_map->film = 0;
    g_ui_map->active = (uint32_t)mode;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_fetch_add(&g_ui_map->seq, 1, __ATOMIC_RELEASE);
    flag_on();
    keys_open(ui);
    ui_log(ui, 'I', "opened %s, mode %d at %d,%d %dx%d", ui->app, mode, x, y, w, h);
    return ui;
}

tg_ui *tg_ui_open(const char *app) {
    tg_ui *ui = open_at(app, 2, 0, 0, TG_UI_W, TG_UI_H);
    if (ui) ui->popup = 0;
    return ui;
}

tg_ui *tg_ui_open_popup_at(const char *app, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || x > TG_UI_W - w || y > TG_UI_H - h) return NULL;
    return open_at(app, 1, x, y, w, h);
}

int tg_ui_present(tg_ui *ui) {
    (void)ui;
    if (!g_ui_map || !g_ui_map->active) return -1;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_fetch_add(&g_ui_map->seq, 1, __ATOMIC_RELEASE);
    return 0;
}

/* video frame rows for mod_music_view's video layer; canvas overlay rows are top..bottom */
int tg_ui_present_over(tg_ui *ui, tg_ui_picture draw, void *user, int top, int bottom, int64_t at) {
    if (!g_ui_map || !g_vid_map || !ui) return -1;
    if (top < 0) top = 0;
    if (bottom > TG_UI_H) bottom = TG_UI_H;
    g_ui_map->ovl_top = (uint32_t)top;
    g_ui_map->ovl_bottom = (uint32_t)bottom;
    g_ui_map->film = 1;
    if (draw) {
        uint8_t *luma = g_vid_map->data, *chroma = luma + MUSIC_STRIDE * MUSIC_PANEL_H;
        draw(user, 0, MUSIC_PANEL_H, luma, chroma, MUSIC_STRIDE);
    }
    g_vid_map->width = MUSIC_PANEL_W;
    g_vid_map->height = MUSIC_PANEL_H;
    g_vid_map->stride = MUSIC_STRIDE;
    g_vid_map->active = 1;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_fetch_add(&g_vid_map->seq, 1, __ATOMIC_RELEASE);
    const int64_t wait = at - tgc_mono_ms();
    if (wait > 0) usleep((useconds_t)wait * 1000);
    return 0;
}

/* film.c asks for this when the canvas changed, so the overlay is repainted without a video push */
void tg_ui_overlay_changed(tg_ui *ui) {
    (void)ui;
    if (!g_ui_map) return;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_fetch_add(&g_ui_map->seq, 1, __ATOMIC_RELEASE);
}

void tg_ui_close(tg_ui *ui) {
    if (!ui) return;
    if (g_ui_map) {
        g_ui_map->active = 0;
        g_ui_map->film = 0;
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_fetch_add(&g_ui_map->seq, 1, __ATOMIC_RELEASE);
    }
    if (g_vid_map) {
        g_vid_map->active = 0;
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_fetch_add(&g_vid_map->seq, 1, __ATOMIC_RELEASE);
    }
    flag_off();
    keys_close(ui);
    ui_log(ui, 'I', "closed");
    ui_fonts_free(ui);
    unmap_files();
    free(ui);
}
