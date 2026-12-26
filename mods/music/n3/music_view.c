// SPDX-License-Identifier: AGPL-3.0-or-later
/* mod_music_view: shows the Music program's UI canvas over the N3's own UI layer and its film
 * frames on the display's video layer (plane 4). It runs inside dji_glasses so the display hook
 * can keep the stock UI from covering a film; the Music program itself runs in its own process. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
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

#define MV_MAX_SURF 8

static uint32_t *(*g_active_surface)(void);
static int (*g_pre_push_fresh)(void);

static struct {
    pthread_mutex_t mu;
    int run;
    pthread_t thread;
    music_ui_shm *ui;
    int ui_fd;
    ino_t ui_ino;
    music_video_shm *vid;
    int vid_fd;
    ino_t vid_ino;
    uint32_t *surf[MV_MAX_SURF];
    int nsurf;
    uint32_t *backup[MV_MAX_SURF];  /* clean stock pixels under each surface's overlay */
    int backup_have[MV_MAX_SURF];
    int backup_mode;                /* 1 rect, 2 full screen */
    int bx, by, bw, bh;
    int cur_active;                 /* what the surfaces show: 0 none, 1 card/bar, 2 film */
    uint32_t cur_seq;
    long last_scan_ms;
    int have_api;
} g = { .mu = PTHREAD_MUTEX_INITIALIZER, .ui_fd = -1, .vid_fd = -1 };

static void sv_log(const char *fmt, ...) {
    char line[512];
    int n = snprintf(line, sizeof line, "[music-view] ");
    va_list ap;
    va_start(ap, fmt);
    if (n > 0 && (size_t)n < sizeof line) vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    const int fd = open(TG_N3_VIEW_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    size_t len = strlen(line);
    if (len + 1 < sizeof line) { line[len++] = '\n'; line[len] = 0; }
    if (write(fd, line, len) < 0) {}
    close(fd);
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

/* ---- display surfaces (1920x1080 ARGB dmabufs mapped rw-s in this process) --------------------- */

static int find_surfs(const char *text, uint32_t **out, int max) {
    const unsigned long want = (unsigned long)MUSIC_PANEL_W * MUSIC_PANEL_H * 4;
    int count = 0;
    const char *p = text;
    while (p && *p && count < max) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[1024];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        char *dash = strchr(line, '-');
        if (dash) {
            unsigned long start = strtoul(line, NULL, 16), end = strtoul(dash + 1, NULL, 16);
            if (start && end > start && (end - start) == want && strstr(line, "dmabuf")) {
                int dup = 0;
                for (int i = 0; i < count; i++)
                    if (out[i] == (uint32_t *)start) { dup = 1; break; }
                if (!dup) out[count++] = (uint32_t *)start;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return count;
}

static void scan_surfs_locked(void) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return;
    size_t cap = 1 << 20, off = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); return; }
    for (;;) {
        if (off + 65536 > cap) {
            char *nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb; cap *= 2;
        }
        size_t got = fread(buf + off, 1, 65536, f);
        off += got;
        if (got < 65536) break;
    }
    fclose(f);
    buf[off < cap ? off : cap - 1] = 0;
    g.nsurf = find_surfs(buf, g.surf, MV_MAX_SURF);
    free(buf);
    g.last_scan_ms = now_ms();
}

/* ---- premultiplied ARGB compositing onto the display's UI layer --------------------------------- */

static inline uint32_t over(uint32_t d, uint32_t s) {
    const unsigned a = s >> 24;
    if (!a) return d;
    if (a >= 200u) return s | 0xff000000u;     /* N3's bright UI wallpaper must not show through a sheet */
    const unsigned ia = 255 - a;
    const unsigned da = d >> 24;
    const unsigned r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * ia + 127) / 255;
    const unsigned gr = (((s >> 8) & 255) * a + ((d >> 8) & 255) * ia + 127) / 255;
    const unsigned b = ((s & 255) * a + (d & 255) * ia + 127) / 255;
    const unsigned oa = a + (da * ia + 127) / 255;
    return oa << 24 | r << 16 | gr << 8 | b;
}

/* blend rows [y0,y1) and columns [x0,x1) of the canvas into dst */
static void blend_canvas(uint32_t *dst, const uint32_t *canvas, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > MUSIC_PANEL_W) x1 = MUSIC_PANEL_W;
    if (y1 > MUSIC_PANEL_H) y1 = MUSIC_PANEL_H;
    for (int y = y0; y < y1; y++) {
        const uint32_t *s = canvas + (size_t)y * MUSIC_PANEL_W;
        uint32_t *d = dst + (size_t)y * MUSIC_PANEL_W;
        int x = x0;
        while (x < x1) {
            if (!(s[x] >> 24)) { x++; continue; }
            d[x] = over(d[x], s[x]);
            x++;
        }
    }
}

static int surf_index_locked(const uint32_t *p) {
    for (int i = 0; i < g.nsurf; i++) if (g.surf[i] == p) return i;
    return -1;
}

static void free_all_backups_locked(void) {
    for (int i = 0; i < MV_MAX_SURF; i++) {
        free(g.backup[i]);
        g.backup[i] = NULL;
        g.backup_have[i] = 0;
    }
    g.backup_mode = 0;
    g.bx = g.by = g.bw = g.bh = 0;
}

static void restore_one_locked(int i, int clear) {
    if (i < 0 || i >= g.nsurf || !g.backup_have[i] || !g.backup[i] || !g.surf[i]) return;
    uint32_t *d = g.surf[i];
    if (g.backup_mode == 2) {
        memcpy(d, g.backup[i], (size_t)MUSIC_PANEL_W * MUSIC_PANEL_H * 4);
    } else if (g.backup_mode == 1) {
        for (int j = 0; j < g.bh; j++)
            memcpy(d + (size_t)(g.by + j) * MUSIC_PANEL_W + g.bx,
                   g.backup[i] + (size_t)j * (size_t)g.bw, (size_t)g.bw * 4);
    }
    if (clear) g.backup_have[i] = 0;
}

static void restore_all_locked(void) {
    for (int i = 0; i < g.nsurf; i++) restore_one_locked(i, 1);
}

static int capture_one_locked(int i) {
    if (i < 0 || i >= g.nsurf || !g.surf[i]) return -1;
    const size_t bytes = g.backup_mode == 2 ? (size_t)MUSIC_PANEL_W * MUSIC_PANEL_H * 4
                                            : (size_t)g.bw * (size_t)g.bh * 4;
    if (bytes && !g.backup[i]) {
        g.backup[i] = malloc(bytes);
        if (!g.backup[i]) { g.backup_have[i] = 0; return -1; }
    }
    uint32_t *src = g.surf[i];
    if (g.backup_mode == 2) {
        memcpy(g.backup[i], src, bytes);
    } else if (g.backup_mode == 1) {
        for (int j = 0; j < g.bh; j++)
            memcpy(g.backup[i] + (size_t)j * (size_t)g.bw,
                   src + (size_t)(g.by + j) * MUSIC_PANEL_W + g.bx, (size_t)g.bw * 4);
    } else return -1;
    g.backup_have[i] = 1;
    return 0;
}

static void configure_mode_locked(int mode, int x, int y, int w, int h) {
    if (g.backup_mode == mode && (mode == 2 || (g.bx == x && g.by == y && g.bw == w && g.bh == h))) return;
    restore_all_locked();
    free_all_backups_locked();
    g.backup_mode = mode;
    g.bx = x; g.by = y; g.bw = w; g.bh = h;
}

static void update_state_locked(void) {
    int active = 0;
    uint32_t seq = 0;
    if (g.ui && g.ui->magic == MUSIC_UI_MAGIC) {
        active = (int)__atomic_load_n(&g.ui->active, __ATOMIC_ACQUIRE);
        if (active) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            seq = __atomic_load_n(&g.ui->seq, __ATOMIC_ACQUIRE);
        }
    }
    if (active != g.cur_active) { g.cur_active = active; g.cur_seq = seq; }
    else if (active) g.cur_seq = seq;
}

static int ensure_mode_locked(void) {
    if (g.cur_active <= 0 || !g.ui) return 0;
    const int mode = g.cur_active;
    const int x = g.ui->x, y = g.ui->y, w = g.ui->w, h = g.ui->h;
    configure_mode_locked(mode, mode == 1 ? x : 0, mode == 1 ? y : 0,
                          mode == 1 ? w : MUSIC_PANEL_W, mode == 1 ? h : MUSIC_PANEL_H);
    return 1;
}

/* Paint the overlay on one stock surface, using its clean backup as the base. */
static void paint_overlay_on_locked(uint32_t *surf) {
    if (!surf || !g.ui || g.ui->magic != MUSIC_UI_MAGIC) return;
    const int idx = surf_index_locked(surf);
    if (idx < 0) return;
    if (g.backup_have[idx]) {
        restore_one_locked(idx, 0);
    } else if (capture_one_locked(idx) < 0) {
        return;
    }
    const uint32_t *canvas = g.ui->canvas;
    if (g.cur_active == 1) {
        const int x = g.ui->x, y = g.ui->y, w = g.ui->w, h = g.ui->h;
        blend_canvas(surf, canvas, x, y, x + w, y + h);
    } else if (g.cur_active == 2) {
        const int top = (int)__atomic_load_n(&g.ui->ovl_top, __ATOMIC_ACQUIRE);
        const int bottom = (int)__atomic_load_n(&g.ui->ovl_bottom, __ATOMIC_ACQUIRE);
        memset(surf, 0, (size_t)MUSIC_PANEL_W * MUSIC_PANEL_H * 4);
        if (bottom > top) blend_canvas(surf, canvas, 0, top, MUSIC_PANEL_W, bottom);
    }
}

/* called by display-hook before forwarding a stock UI push */
static void paint_pre_push_locked(void) {
    if (!g.ui || g.ui->magic != MUSIC_UI_MAGIC || !g.nsurf) return;
    update_state_locked();
    uint32_t *target = g_active_surface ? g_active_surface() : NULL;
    int ti = target ? surf_index_locked(target) : -1;
    if (g.cur_active <= 0) {
        const int fresh = g_pre_push_fresh ? g_pre_push_fresh() : 1;
        if (fresh) {
            for (int i = 0; i < g.nsurf; i++) if (i != ti) restore_one_locked(i, 1);
            if (ti >= 0) g.backup_have[ti] = 0;   /* fresh stock frame: leave it untouched */
        } else {
            restore_all_locked();                 /* an older buffer with our overlay is put back */
        }
        return;
    }
    ensure_mode_locked();
    if (ti < 0) {
        target = g.surf[0];
        ti = 0;
    }
    if (target) paint_overlay_on_locked(target);
}

static void music_pre_push(void) {
    pthread_mutex_lock(&g.mu);
    paint_pre_push_locked();
    pthread_mutex_unlock(&g.mu);
}

/* called by display-hook before Embedded Wizard draws into this surface */
static void music_pre_draw(uint32_t *surf) {
    pthread_mutex_lock(&g.mu);
    const int i = surf_index_locked(surf);
    restore_one_locked(i, 1);
    pthread_mutex_unlock(&g.mu);
}

/* push_flip paints an off-screen buffer and atomically flips to it: no scanout tearing. */
static void flip_cb(uint32_t *dst, int is_back, void *unused) {
    (void)is_back; (void)unused;
    pthread_mutex_lock(&g.mu);
    update_state_locked();
    if (g.cur_active > 0 && ensure_mode_locked()) {
        paint_overlay_on_locked(dst);
    } else {
        restore_all_locked();
    }
    pthread_mutex_unlock(&g.mu);
}

static void sync_fallback_cb(void *unused) {
    (void)unused;
    pthread_mutex_lock(&g.mu);
    update_state_locked();
    if (g.cur_active > 0) {
        if (ensure_mode_locked()) {
            uint32_t *target = g_active_surface ? g_active_surface() : NULL;
            if (!target && g.nsurf) target = g.surf[0];
            paint_overlay_on_locked(target);
        }
    } else {
        restore_all_locked();
    }
    pthread_mutex_unlock(&g.mu);
}

/* ---- shared file mapping ----------------------------------------------------------------------- */

static void unmap_ui_locked(void) {
    if (g.ui) { munmap(g.ui, sizeof *g.ui); g.ui = NULL; }
    if (g.ui_fd >= 0) { close(g.ui_fd); g.ui_fd = -1; g.ui_ino = 0; }
}
static void unmap_vid_locked(void) {
    if (g.vid) { munmap(g.vid, sizeof *g.vid); g.vid = NULL; }
    if (g.vid_fd >= 0) { close(g.vid_fd); g.vid_fd = -1; g.vid_ino = 0; }
}

static void refresh_maps_locked(void) {
    struct stat st;
    const int have_ui = stat(TG_N3_UI_SHM, &st) == 0;
    if (!have_ui || !g.ui || st.st_ino != g.ui_ino) {
        unmap_ui_locked();
        if (have_ui) {
            const int fd = open(TG_N3_UI_SHM, O_RDONLY | O_CLOEXEC);
            if (fd >= 0 && fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(music_ui_shm)) {
                void *m = mmap(NULL, sizeof(music_ui_shm), PROT_READ, MAP_SHARED, fd, 0);
                if (m != MAP_FAILED) { g.ui = m; g.ui_fd = fd; g.ui_ino = st.st_ino; }
                else { sv_log("mmap ui failed errno=%d", errno); close(fd); }
            } else { if (fd >= 0) close(fd); sv_log("open/fstat ui failed fd=%d size=%ld errno=%d", fd, (long)st.st_size, errno); }
        }
    }
    const int have_vid = stat(TG_N3_VIDEO_SHM, &st) == 0;
    if (!have_vid || !g.vid || st.st_ino != g.vid_ino) {
        unmap_vid_locked();
        if (have_vid) {
            const int fd = open(TG_N3_VIDEO_SHM, O_RDONLY | O_CLOEXEC);
            if (fd >= 0 && fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(music_video_shm)) {
                void *m = mmap(NULL, sizeof(music_video_shm), PROT_READ, MAP_SHARED, fd, 0);
                if (m != MAP_FAILED) { g.vid = m; g.vid_fd = fd; g.vid_ino = st.st_ino; }
                else close(fd);
            } else if (fd >= 0) close(fd);
        }
    }
}

/* ---- the plane 4 film picture ------------------------------------------------------------------- */

static int push_film(const music_video_shm *vid) {
    vp_buf_t *b = vp_get(MUSIC_PANEL_W, MUSIC_PANEL_H, now_us());
    if (!b) return g_vp.disp ? 0 : -1;
    memcpy(b->px, vid->data, MUSIC_FRAME_BYTES);
    return vp_push(b, now_us());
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

typedef struct { const char *name; void *out; } symq;
static int symcb(struct dl_phdr_info *info, size_t sz, void *arg) {
    (void)sz;
    symq *q = arg;
    if (!info->dlpi_name || !*info->dlpi_name) return 0;
    void *h = dlopen(info->dlpi_name, RTLD_NOW | RTLD_NOLOAD);
    if (!h) return 0;
    void *p = dlsym(h, q->name);
    dlclose(h);
    if (p) { q->out = p; return 1; }
    return 0;
}
static void *any_sym(const char *name) {
    void *p = dlsym(RTLD_DEFAULT, name);
    if (p) return p;
    symq q = { name, NULL };
    dl_iterate_phdr(symcb, &q);
    return q.out;
}

static void *worker(void *arg) {
    (void)arg;
    uint32_t seen_ui_seq = 0, seen_vid_seq = 0;
    int seen_ui_active = 0, seen_vid_active = 0;
    int plane_open = 0;
    long last_stat = 0;
    typedef int (*push_sync_fn)(void (*)(void *), void *);
    typedef int (*push_flip_fn)(void (*)(uint32_t *, int, void *), void *);
    typedef void (*set_pre_fn)(void (*)(void));
    typedef int (*repush_fn)(void);
    push_sync_fn push_sync = (push_sync_fn)any_sym("odji_display_hook_push_sync");
    push_flip_fn push_flip = (push_flip_fn)any_sym("odji_display_hook_push_flip");
    repush_fn repush = (repush_fn)any_sym("odji_display_hook_repush");
    set_pre_fn set_pre = (set_pre_fn)any_sym("odji_display_hook_set_music_pre_push");
    typedef void (*set_draw_fn)(void (*)(uint32_t *));
    set_draw_fn set_draw = (set_draw_fn)any_sym("odji_display_hook_set_music_pre_draw");
    g_active_surface = (uint32_t *(*)(void))any_sym("odji_display_hook_get_active_surface");
    g_pre_push_fresh = (int (*)(void))any_sym("odji_display_hook_pre_push_fresh");
    if (set_pre) { set_pre(music_pre_push); g.have_api = 1; }
    else sv_log("display hook not found");
    if (set_draw) set_draw(music_pre_draw);
    else sv_log("display pre-draw hook not found");
    int logged_active = -1;
    while (g.run) {
        const long now = now_ms();
        int need_sync = 0;
        pthread_mutex_lock(&g.mu);
        if (now - last_stat >= 200) {
            last_stat = now;
            refresh_maps_locked();
        }
        if (!g.have_api || now - g.last_scan_ms >= 2000) {
            if (!g.have_api) {
                if (!set_pre) set_pre = (set_pre_fn)any_sym("odji_display_hook_set_music_pre_push");
                if (set_pre) { set_pre(music_pre_push); g.have_api = 1; }
            }
            scan_surfs_locked();
        }
        if (g.ui && g.ui->magic == MUSIC_UI_MAGIC) {
            int active = (int)__atomic_load_n(&g.ui->active, __ATOMIC_ACQUIRE);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            uint32_t seq = __atomic_load_n(&g.ui->seq, __ATOMIC_ACQUIRE);
            if (active != seen_ui_active || (active && seq != seen_ui_seq)) need_sync = 1;
            if (active != logged_active) { logged_active = active; sv_log("ui active=%d seq=%u film=%u nsurf=%d ui=%p vid=%p", active, seq, g.ui->film, g.nsurf, (void*)g.ui, (void*)g.vid); }
            seen_ui_active = active;
            seen_ui_seq = seq;
        } else if (seen_ui_active) {
            seen_ui_active = 0; logged_active = 0; need_sync = 1;
        }
        const int vid_on = g.vid && g.vid->magic == MUSIC_VIDEO_MAGIC &&
                           __atomic_load_n(&g.vid->active, __ATOMIC_ACQUIRE);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint32_t vid_seq = g.vid ? __atomic_load_n(&g.vid->seq, __ATOMIC_ACQUIRE) : 0;
        const int ui_film = g.ui && g.ui->active == 2 && g.ui->film;
        pthread_mutex_unlock(&g.mu);

        if (need_sync) {
            if (push_flip) push_flip(flip_cb, NULL);
            else if (push_sync) push_sync(sync_fallback_cb, NULL);
            else if (repush) { sync_fallback_cb(NULL); repush(); }
        }
        if (ui_film && vid_on && (vid_seq != seen_vid_seq || !seen_vid_active)) {
            pthread_mutex_lock(&g.mu);
            const music_video_shm *vid = g.vid;
            int r = -9;
            if (vid) { r = push_film(vid); plane_open = 1; }
            pthread_mutex_unlock(&g.mu);
            if (!seen_vid_active && r < 0) sv_log("video push failed r=%d seq=%u disp=%p", r, vid_seq, g_vp.disp);
            seen_vid_seq = vid_seq;
            seen_vid_active = 1;
        } else if (!ui_film && plane_open) {
            vp_close();
            plane_open = 0;
            seen_vid_active = 0;
            sv_log("video layer given back");
        } else if (!vid_on) {
            seen_vid_active = 0;
        }
        usleep(8000);
    }
    if (plane_open) vp_close();
    return NULL;
}

static int mv_init(void) {
    if (!is_ui()) return 0;
    g.run = 1;
    if (pthread_create(&g.thread, NULL, worker, NULL) != 0) {
        g.run = 0;
        return -1;
    }
    return 0;
}

static void mv_exit(void) {
    if (g.run) {
        g.run = 0;
        pthread_join(g.thread, NULL);
    }
    pthread_mutex_lock(&g.mu);
    unmap_ui_locked();
    unmap_vid_locked();
    free_all_backups_locked();
    pthread_mutex_unlock(&g.mu);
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
