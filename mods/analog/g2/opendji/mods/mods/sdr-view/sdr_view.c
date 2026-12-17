/*
 * mod_sdr_view — Companion live RF Spectrum / Waterfall / Analog Video overlay
 * and hardware button launcher for ODJI Analog SDR on DJI Goggles N3.
 *
 * Works alongside mod_analog_menu.so and mod_display_hook.so with ZERO hook
 * collision:
 *   - NEVER overwrites odji_display_hook_set_pre_push (reserved for analog-menu).
 *   - Discovers exact 1920x1080 ARGB8888 dmabuf surfaces via /proc/self/maps
 *     (same safety check as analog-menu v0.3.0) and blits /data/local/tmp/odji/sdr-canvas.bin
 *     (640x360 live RF spectrum + waterfall + Raceband scanner + FM baseband scope
 *     produced by s2_sdr_daemon) when ANALOG/SCAN mode is active and analog-on is absent.
 *   - Restores original pixels cleanly whenever switching back to DIGITAL mode
 *     or when analog-on opens.
 *   - Reads raw /dev/input/event0 & event3 for a hardware long-press BACK (>1.2 s)
 *     shortcut that toggles /data/local/tmp/odji/analog-on directly from the goggles.
 *
 * License: MIT. Original code for OpenDJI.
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
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <dlfcn.h>

#include "../../api.h"
#include "../../../sdr/canvas_shm.h"

#define SV_FRAME_W      1920
#define SV_FRAME_H      1080
#define SV_FRAME_BYTES  ((size_t)SV_FRAME_W * SV_FRAME_H * 4u)
#define SV_MAX_SURF     8

#define SV_CANVAS_MAGIC 0x5244534fu /* "OSDR" */
#define SV_CANVAS_W     640u
#define SV_CANVAS_H     360u

#define SV_DIR          "/data/local/tmp/odji"
#define SV_CANVAS_PATH  SV_DIR "/sdr-canvas.bin"
#define SV_CANVAS_SHM   SV_DIR "/sdr-canvas.shm"
#define SV_ANALOG_ON    SV_DIR "/analog-on"
#define SV_DISABLE_FLAG SV_DIR "/sdr-view-off"
#define SV_G2_FULL_FLAG SV_DIR "/g2-fullscreen"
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

/* Decoder IDs, not proof of optical presentation. Unsigned differences
 * allow the low word of the monotonic microsecond clock to wrap. */
typedef struct {
    uint32_t epoch, last, received, missed, repeats, pushed, failed;
    uint32_t last_us, max_gap_us, max_age_us, start_us;
} sv_cadence_t;

static void sv_record(sv_cadence_t *c, const sv_canvas_hdr_t *h, uint32_t now, int rc)
{
    uint32_t id = h->reserved[1], epoch = h->reserved[3];
    if (!epoch) return;
    if (epoch != c->epoch) {
        *c = (sv_cadence_t){ .epoch = epoch, .start_us = now };
    } else {
        uint32_t delta = id - c->last;
        if (!delta) c->repeats++;
        else c->missed += delta - 1u;
        uint32_t gap = now - c->last_us;
        if (gap > c->max_gap_us) c->max_gap_us = gap;
    }
    c->received++;
    c->last = id;
    c->last_us = now;
    uint32_t age = now - h->reserved[2];
    if (age > c->max_age_us) c->max_age_us = age;
    if (rc == 0) c->pushed++;
    else c->failed++;
}


/* Pure 2x centered upscale blit (640x360 -> 1280x720 at x=320, y=180) into 1920x1080 ARGB.
 * Also exported for host unit testing. */
void sv_blit_2x_centered(uint32_t *dst_fb, int dst_w, int dst_h,
                         const uint32_t *src_px, int src_w, int src_h)
{
    if (!dst_fb || !src_px || dst_w < src_w * 2 || dst_h < src_h * 2) return;
    int ox = (dst_w - src_w * 2) / 2;
    int oy = (dst_h - src_h * 2) / 2;
    /* Thin 2 px cyan accent frame around the 1280x720 live RF view */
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
    /* Four scalar stores per source pixel beat every "clever" variant measured
     * on the host (row-expand+memcpy and 64-bit-pair stores were both slower at
     * the -O2 the mod is built with).  The compiler already vectorises this. */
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

/* Exact 3x opaque fullscreen upscale (640x360 -> 1920x1080) used when G2
 * fullscreen takeover mode (/data/local/tmp/odji/g2-fullscreen) is active. */
void sv_scale_3x_argb(uint32_t *dst_fb, const uint32_t *src_px)
{
    if (!dst_fb || !src_px) return;
    for (int y = 0; y < (int)SV_CANVAS_H; y++) {
        const uint32_t *srow = src_px + (size_t)y * SV_CANVAS_W;
        uint32_t *d0 = dst_fb + (size_t)(y * 3) * SV_FRAME_W;
        uint32_t *d1 = d0 + SV_FRAME_W;
        uint32_t *d2 = d1 + SV_FRAME_W;
        for (int x = 0; x < (int)SV_CANVAS_W; x++) {
            uint32_t p = srow[x] | 0xff000000u;
            int dx = x * 3;
            d0[dx] = p; d0[dx + 1] = p; d0[dx + 2] = p;
            d1[dx] = p; d1[dx + 1] = p; d1[dx + 2] = p;
            d2[dx] = p; d2[dx + 1] = p; d2[dx + 2] = p;
        }
    }
}

int sv_validate_canvas(const sv_canvas_hdr_t *h, size_t file_size)
{
    if (!h || h->magic != SV_CANVAS_MAGIC) return 0;
    if (h->w != SV_CANVAS_W || h->h != SV_CANVAS_H) return 0;
    size_t need = sizeof(*h) + (size_t)h->w * (size_t)h->h * 4u;
    return file_size >= need ? 1 : 0;
}

/* Read one complete canvas through the seqlock protocol.  Split out so the host
 * test can drive it with a temp fd.  dst must be at least `need` bytes. */
static int sv_read_canvas_fd(int fd, void *dstbuf, size_t need)
{
    int ok = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        sv_canvas_hdr_t h0;
        if (pread(fd, &h0, sizeof h0, 0) != (ssize_t)sizeof h0) break;
        /* Legacy producer (reserved[0] != 1) wrote the whole file with an atomic
         * rename, so there is nothing to tear; accept it as-is. */
        if (h0.reserved[0] != 1u) {
            size_t got = 0;
            uint8_t *dst = (uint8_t *)dstbuf;
            while (got < need) {
                ssize_t n = pread(fd, dst + got, need - got, (off_t)got);
                if (n <= 0) break;
                got += (size_t)n;
            }
            if (got == need) ok = 0;
            break;
        }
        if ((h0.seq & 1u) != 0u) continue;   /* writer active */
        size_t got = 0;
        uint8_t *dst = (uint8_t *)dstbuf;
        while (got < need) {
            ssize_t n = pread(fd, dst + got, need - got, (off_t)got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        if (got != need) break;
        sv_canvas_hdr_t h1;
        if (pread(fd, &h1, sizeof h1, 0) != (ssize_t)sizeof h1) break;
        if (h1.seq != h0.seq || (h1.seq & 1u) != 0u) continue;  /* torn */
        ok = 0;
        break;
    }
    return ok;
}

/* True when two surface snapshots describe a different set of mappings.
 * The DVR/gallery player creates and destroys 1920x1080 dmabufs, so a pointer
 * cached while it was open can be unmapped when it closes.  Re-scan on a
 * timer and drop the frame whose snapshot just changed instead of blitting
 * through a pointer that may already be gone. */
int sv_surfaces_differ(uint32_t **a, int na, uint32_t **b, int nb)
{
    if (na != nb) return 1;
    for (int i = 0; i < na; i++)
        if (a[i] != b[i]) return 1;
    return 0;
}


#ifndef ODJI_SDR_VIEW_TEST

static volatile int g_run = 0;
static pthread_t g_worker;
static uint32_t *g_surfs[SV_MAX_SURF];
static int g_nsurf = 0;
static int (*g_repush)(void) = NULL;
static int (*g_repush_with_pre)(void) = NULL;
static void (*g_set_pre_push)(void (*)(void)) = NULL;
static void (*g_set_hold_ui)(int) = NULL;
static pthread_mutex_t g_px_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_latest_px[SV_CANVAS_W * SV_CANVAS_H];
static volatile int g_has_frame = 0;
static volatile int g_g2_full = 0;

static int sv_addr_mapped(const void *p)
{
    if (!p) return 0;
    long pg = sysconf(_SC_PAGESIZE);
    if (pg <= 0) return 0;
    unsigned char vec = 0;
    return mincore((void *)((uintptr_t)p & ~((uintptr_t)pg - 1u)), (size_t)pg, &vec) == 0;
}

static int sv_file_exists(const char *p);

static void sv_g2_pre_push(void)
{
    if (!g_g2_full || !g_has_frame || g_nsurf <= 0) return;
    if (sv_file_exists(SV_DISABLE_FLAG) || sv_file_exists(SV_ANALOG_ON)) return;
    pthread_mutex_lock(&g_px_mtx);
    int n = g_nsurf;
    for (int i = 0; i < n; i++) {
        uint32_t *dst = g_surfs[i];
        if (sv_addr_mapped(dst)) {
            sv_scale_3x_argb(dst, g_latest_px);
        }
    }
    pthread_mutex_unlock(&g_px_mtx);
}

static struct {
    sv_canvas_hdr_t hdr;
    uint32_t pixels[SV_CANVAS_W * SV_CANVAS_H];
} g_canvas;
_Static_assert(sizeof(g_canvas) == sizeof(odji_canvas_shm_t),
               "mod canvas must stay layout-identical to the shm canvas");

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

/* Shared-memory canvas (POC 1.6): map sdr-canvas.shm once at startup and snap
 * complete frames out of it with plain loads — no 921 KB pread per poll.  If
 * the file is absent (older daemon) the mod falls back to the .bin fd path. */
static volatile const odji_canvas_shm_t *g_shm_canvas;

static int sv_shm_init(void)
{
    int fd = open(SV_CANVAS_SHM, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || st.st_size < (off_t)sizeof(odji_canvas_shm_t)) {
        close(fd);
        return -1;
    }
    void *m = mmap(NULL, sizeof(odji_canvas_shm_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    g_shm_canvas = (volatile const odji_canvas_shm_t *)m;
    return 0;
}

static int sv_read_canvas(void)
{
    if (g_shm_canvas) {
        /* g_canvas is layout-identical (static assert below); the shm helper
         * now takes the header typedef, so make the intent explicit. */
        int r = odji_canvas_shm_read(g_shm_canvas,
                                     (odji_canvas_shm_t *)&g_canvas, 3);
        if (r != 0) return -1;
        if (!sv_validate_canvas(&g_canvas.hdr, sizeof(g_canvas))) return -1;
        return 0;
    }
    int fd = open(SV_CANVAS_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int r = sv_read_canvas_fd(fd, &g_canvas, sizeof(g_canvas));
    close(fd);
    if (r != 0) return -1;
    if (!sv_validate_canvas(&g_canvas.hdr, sizeof(g_canvas))) return -1;
    return 0;
}

/* Minimal raw Linux input_event struct for long-press BACK (>1.2 s) toggle of analog-on */
struct sv_input_event {
    long tv_sec;
    long tv_usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

static void sv_poll_back_longpress(int *fds, int nfds, long *down_ms, int *triggered)
{
    for (int i = 0; i < nfds; i++) {
        if (fds[i] < 0) continue;
        struct sv_input_event ev;
        while (read(fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type != 1u) continue; /* EV_KEY */
            /* N3 BACK button reports KEY_ESC (1) or KEY_BACK (158) */
            if (ev.code == 1u || ev.code == 158u) {
                if (ev.value == 1) {
                    *down_ms = sv_now_ms();
                    *triggered = 0;
                } else if (ev.value == 0) {
                    *down_ms = 0;
                    *triggered = 0;
                }
            }
        }
    }
    if (*down_ms > 0 && !*triggered && (sv_now_ms() - *down_ms) >= 1200L) {
        *triggered = 1;
        if (sv_file_exists(SV_ANALOG_ON)) {
            unlink(SV_ANALOG_ON);
            sv_log("long-press BACK -> closed analog-on");
        } else {
            int fd = open(SV_ANALOG_ON, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) close(fd);
            sv_log("long-press BACK -> opened analog-on");
        }
    }
}

static void *sv_worker_main(void *arg)
{
    (void)arg;
    sleep(3); /* allow dji_glasses + display-hook to settle */
    g_repush = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_display_hook_repush");
    g_repush_with_pre = (int (*)(void))dlsym(RTLD_DEFAULT, "odji_display_hook_repush_with_pre");
    g_set_pre_push = (void (*)(void (*)(void)))dlsym(RTLD_DEFAULT, "odji_display_hook_set_pre_push");
    g_set_hold_ui = (void (*)(int))dlsym(RTLD_DEFAULT, "odji_display_hook_set_hold_ui");
    g_g2_full = sv_file_exists(SV_G2_FULL_FLAG);
    if (g_g2_full && g_set_pre_push) {
        g_set_pre_push(sv_g2_pre_push);
    }
    int ns = sv_find_surfaces();
    if (sv_shm_init() == 0) sv_log("canvas: shared-memory mmap ok");
    else                     sv_log("canvas: no shm, using sdr-canvas.bin");
    sv_log("online: surfaces=%d repush=%p g2_full=%d", ns, (void *)g_repush, g_g2_full);

    int evfds[2];
    evfds[0] = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    evfds[1] = open("/dev/input/event3", O_RDONLY | O_NONBLOCK);
    long back_down = 0;
    int back_trig = 0;
    uint32_t last_seq = 0;
    int held = 0;
    sv_cadence_t cadence = {0};
    long last_scan = sv_now_ms();

    while (g_run) {
        sv_poll_back_longpress(evfds, 2, &back_down, &back_trig);

        if (sv_file_exists(SV_DISABLE_FLAG) || sv_file_exists(SV_ANALOG_ON)) {
            if (held && g_set_hold_ui) {
                g_set_hold_ui(0);
                held = 0;
            }
            usleep(60000);
            continue;
        }
        /* The stock UI, the DVR player and the gallery all map and unmap
         * 1920x1080 dmabufs.  Re-scan even while a set is cached (the old
         * code only scanned when none were found), and skip the tick where
         * the set changed so a pointer the media player just unmapped is
         * never used. */
        long now = sv_now_ms();
        if (now - last_scan >= 2000L) {
            uint32_t *before[SV_MAX_SURF];
            int before_n = g_nsurf;
            for (int i = 0; i < before_n; i++) before[i] = g_surfs[i];
            pthread_mutex_lock(&g_px_mtx);
            sv_find_surfaces();
            pthread_mutex_unlock(&g_px_mtx);
            last_scan = now;
            if (!g_shm_canvas && sv_shm_init() == 0) last_seq = 0;
            if (sv_surfaces_differ(before, before_n, g_surfs, g_nsurf)) {
                usleep(50000);
                continue;
            }
        }
        unsigned poll_us = g_shm_canvas && g_nsurf && g_canvas.hdr.reserved[3]
                           ? 2000u : 16000u;
        /* Poll only the sequence while waiting. A full read copies 921 KB. */
        if (g_nsurf > 0 && g_shm_canvas && last_seq &&
            __atomic_load_n(&g_shm_canvas->hdr.seq, __ATOMIC_ACQUIRE) == last_seq) {
            usleep(poll_us);
            continue;
        }
        if (g_nsurf > 0 && sv_read_canvas() == 0) {
            if ((g_canvas.hdr.mode == 1u || g_canvas.hdr.mode == 2u) &&
                g_canvas.hdr.seq != last_seq) {
                last_seq = g_canvas.hdr.seq;
                int rc = -1;
                if (g_g2_full && g_repush_with_pre) {
                    pthread_mutex_lock(&g_px_mtx);
                    memcpy(g_latest_px, g_canvas.pixels, sizeof(g_latest_px));
                    g_has_frame = 1;
                    pthread_mutex_unlock(&g_px_mtx);
                    rc = g_repush_with_pre();
                    if (rc == 0 && !held && g_nsurf >= 2 && g_set_hold_ui) {
                        g_set_hold_ui(1);
                        held = 1;
                        sv_log("g2_full ui_held=1");
                    }
                } else {
                    for (int i = 0; i < g_nsurf; i++) {
                        sv_blit_2x_centered(g_surfs[i], SV_FRAME_W, SV_FRAME_H,
                                            g_canvas.pixels, (int)SV_CANVAS_W, (int)SV_CANVAS_H);
                    }
                    if (g_repush) rc = g_repush();
                }
                if (g_canvas.hdr.reserved[3]) {
                    struct timespec ts;
                    clock_gettime(CLOCK_MONOTONIC, &ts);
                    uint32_t us = (uint32_t)(ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000);
                    sv_record(&cadence, &g_canvas.hdr, us, rc);
                    if (cadence.received % 120u == 0)
                        sv_log("epoch=%u elapsed_us=%u seen=%u skipped=%u duplicates=%u "
                               "repush_ok=%u failed=%u max_gap_us=%u max_age_us=%u",
                               cadence.epoch, us - cadence.start_us, cadence.received,
                               cadence.missed, cadence.repeats, cadence.pushed,
                               cadence.failed, cadence.max_gap_us, cadence.max_age_us);
                }
            }
        }
        usleep(poll_us);
    }
    if (held && g_set_hold_ui) g_set_hold_ui(0);
    if (g_g2_full && g_set_pre_push) g_set_pre_push(NULL);
    if (evfds[0] >= 0) close(evfds[0]);
    if (evfds[1] >= 0) close(evfds[1]);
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
    .version     = "0.2.0",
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
