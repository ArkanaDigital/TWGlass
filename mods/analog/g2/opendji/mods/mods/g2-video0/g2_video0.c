/*
 * mod_g2_video0 — Route C direct VIDEO0 hardware plane renderer for DJI Goggles 2 (ZV900).
 *
 * Uses the Ghidra-verified G2 HAL + libduml_fb.so symbols (see
 * findings/mods-and-ui/g2-display-and-liveview.md §3.1-3.4):
 *   - fb_mem_init()
 *   - fb_pixfmt_get_id_by_name("DUSS_PIXFMT_ARGB8_I32")  (20014 on ZV900)
 *   - fb_mem_alloc_with_info(0, 1920, 1080, fmt, 1, 1, 0, &fb)
 *   - duss_hal_display_aquire_plane(inst, 6 (explicit) or 1 (VIDEO), &plane=4)
 *   - odji_display_hook_push_direct(plane, &fb)  -> real duss_hal_display_push_frame
 *
 * Double-buffers two 1920x1080 ARGB8_I32 ION frames, scales the live 640x360
 * ARGB canvas from /data/local/tmp/odji/sdr-canvas.shm 3x full-screen into the
 * back buffer, and flips VIDEO0 (plane 4) directly without disturbing GRAP0
 * (Embedded Wizard UI / stock OSD).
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
#include <pthread.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <dlfcn.h>

#include "../../api.h"
#include "../../../sdr/canvas_shm.h"

#define G2V_OUT_W         1920u
#define G2V_OUT_H         1080u
#define G2V_PLANE_VIDEO0  4
#define G2V_FMT_ARGB8_I32 20014u

#define G2V_DIR           "/data/local/tmp/odji"
#define G2V_SHM_PATH      G2V_DIR "/sdr-canvas.shm"
#define G2V_DISABLE_FLAG  G2V_DIR "/g2-video0-off"
#define G2V_LOG_PATH      G2V_DIR "/g2-video0.log"

/* Exact 3x full-screen upscale: 640x360 -> 1920x1080 ARGB8888.
 * Exported for host unit testing. */
void g2v_scale_3x_argb(uint32_t *dst, const uint32_t *src)
{
    if (!dst || !src) return;
    for (uint32_t y = 0; y < ODJI_CANVAS_H; y++) {
        const uint32_t *srow = src + (size_t)y * ODJI_CANVAS_W;
        uint32_t *d0 = dst + (size_t)(y * 3u) * G2V_OUT_W;
        uint32_t *d1 = d0 + G2V_OUT_W;
        uint32_t *d2 = d1 + G2V_OUT_W;
        for (uint32_t x = 0; x < ODJI_CANVAS_W; x++) {
            uint32_t p = srow[x] | 0xFF000000u;
            uint32_t dx = x * 3u;
            d0[dx] = p; d0[dx + 1u] = p; d0[dx + 2u] = p;
            d1[dx] = p; d1[dx + 1u] = p; d1[dx + 2u] = p;
            d2[dx] = p; d2[dx + 1u] = p; d2[dx + 2u] = p;
        }
    }
}

#ifndef ODJI_G2_VIDEO0_TEST

/* Opaque duss_frame_buffer (>= 0x88 B; allocate 0x100 B for safety) */
typedef struct {
    uint8_t raw[0x100];
} g2_frame_buf_t;

typedef int   (*fn_fb_mem_init)(void);
typedef uint32_t (*fn_fb_pixfmt_by_name)(const char *name);
typedef void *(*fn_fb_mem_alloc_with_info)(int ion, uint32_t w, uint32_t h,
                                           uint32_t fmt, int a, int b,
                                           uint32_t flags, void *frame_out);
typedef int   (*fn_fb_mem_free)(void *mem_handle);
typedef int   (*fn_aquire_plane)(void *inst, int type, int *plane_id);
typedef int   (*fn_release_plane)(void *inst, int plane_id);
typedef void *(*fn_dh_get_handle)(void);
typedef int   (*fn_dh_push_direct)(int plane_id, void *frame_buf);

static volatile int g_run = 0;
static pthread_t g_worker;
static odji_canvas_shm_t g_snap;

static void g2v_log(const char *fmt, ...)
{
    FILE *f = fopen(G2V_LOG_PATH, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(f, "[g2-video0] ");
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

static int g2v_file_exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static int g2v_is_ui(void)
{
    FILE *f = fopen("/proc/self/comm", "r");
    if (!f) return 0;
    char comm[64] = {0};
    if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
    fclose(f);
    return strstr(comm, "dji_glasses") != NULL;
}

static void *g2v_resolve(void *lib, const char *sym)
{
    void *p = dlsym(RTLD_DEFAULT, sym);
    if (!p && lib) p = dlsym(lib, sym);
    return p;
}

static void *g2v_worker_main(void *arg)
{
    (void)arg;
    sleep(3); /* allow dji_glasses + display-hook to settle */

    fn_dh_get_handle  dh_get_handle  = (fn_dh_get_handle)dlsym(RTLD_DEFAULT, "odji_display_hook_get_handle");
    fn_dh_push_direct dh_push_direct = (fn_dh_push_direct)dlsym(RTLD_DEFAULT, "odji_display_hook_push_direct");
    if (!dh_get_handle || !dh_push_direct) {
        g2v_log("missing display-hook helpers (get_handle=%p push_direct=%p)",
                (void *)dh_get_handle, (void *)dh_push_direct);
        return NULL;
    }

    /* Wait up to 30 s for EW to push its first GRAP0 frame so we capture inst */
    void *inst = NULL;
    for (int i = 0; i < 300 && g_run; i++) {
        inst = dh_get_handle();
        if (inst) break;
        usleep(100000);
    }
    if (!inst) {
        g2v_log("timeout waiting for display_handle from display-hook");
        return NULL;
    }

    void *lib_fb  = dlopen("libduml_fb.so", RTLD_LAZY | RTLD_GLOBAL);
    void *lib_hal = dlopen("libduml_hal.so", RTLD_LAZY | RTLD_GLOBAL);

    fn_fb_mem_init            p_fb_init    = (fn_fb_mem_init)g2v_resolve(lib_fb, "fb_mem_init");
    fn_fb_pixfmt_by_name      p_pixfmt     = (fn_fb_pixfmt_by_name)g2v_resolve(lib_fb, "fb_pixfmt_get_id_by_name");
    fn_fb_mem_alloc_with_info p_fb_alloc   = (fn_fb_mem_alloc_with_info)g2v_resolve(lib_fb, "fb_mem_alloc_with_info");
    fn_fb_mem_free            p_fb_free    = (fn_fb_mem_free)g2v_resolve(lib_fb, "fb_mem_free");
    fn_aquire_plane           p_aquire     = (fn_aquire_plane)g2v_resolve(lib_hal, "duss_hal_display_aquire_plane");
    fn_release_plane          p_release    = (fn_release_plane)g2v_resolve(lib_hal, "duss_hal_display_release_plane");

    if (!p_fb_init || !p_fb_alloc || !p_aquire) {
        g2v_log("missing HAL/FB symbols: fb_init=%p fb_alloc=%p aquire=%p",
                (void *)p_fb_init, (void *)p_fb_alloc, (void *)p_aquire);
        return NULL;
    }

    int init_rc = p_fb_init();
    uint32_t fmt = p_pixfmt ? p_pixfmt("DUSS_PIXFMT_ARGB8_I32") : G2V_FMT_ARGB8_I32;
    if (fmt == 0u) fmt = G2V_FMT_ARGB8_I32;

    g2_frame_buf_t fb[2];
    memset(fb, 0, sizeof fb);
    uint32_t *va[2] = { NULL, NULL };
    va[0] = (uint32_t *)p_fb_alloc(0, G2V_OUT_W, G2V_OUT_H, fmt, 1, 1, 0, &fb[0]);
    va[1] = (uint32_t *)p_fb_alloc(0, G2V_OUT_W, G2V_OUT_H, fmt, 1, 1, 0, &fb[1]);
    g2v_log("fb_mem_init=%d fmt=%u va0=%p va1=%p", init_rc, fmt, (void *)va[0], (void *)va[1]);
    if (!va[0] || !va[1]) {
        g2v_log("ION frame alloc failed; aborting Route C");
        return NULL;
    }

    int plane = G2V_PLANE_VIDEO0;
    int arc = p_aquire(inst, 6 /* explicit id */, &plane);
    if (arc != 0) {
        plane = G2V_PLANE_VIDEO0;
        arc = p_aquire(inst, 1 /* VIDEO class */, &plane);
    }
    g2v_log("aquire_plane(VIDEO0) rc=%d plane_id=%d inst=%p", arc, plane, inst);
    if (arc != 0) {
        g2v_log("VIDEO0 unavailable (rc=%d); leaving Route A active", arc);
        goto cleanup_mem;
    }

    /* Map sdr-canvas.shm */
    volatile const odji_canvas_shm_t *shm = NULL;
    uint32_t last_seq = 0;
    int flip = 0;
    uint32_t pushed = 0;

    while (g_run) {
        if (g2v_file_exists(G2V_DISABLE_FLAG)) {
            usleep(50000);
            continue;
        }
        if (!shm) {
            int sfd = open(G2V_SHM_PATH, O_RDONLY);
            if (sfd >= 0) {
                void *m = mmap(NULL, sizeof(odji_canvas_shm_t), PROT_READ, MAP_SHARED, sfd, 0);
                close(sfd);
                if (m != MAP_FAILED) {
                    shm = (volatile const odji_canvas_shm_t *)m;
                    g2v_log("mapped %s -> streaming to VIDEO0 plane %d", G2V_SHM_PATH, plane);
                }
            }
            if (!shm) { usleep(100000); continue; }
        }

        if (odji_canvas_shm_read(shm, &g_snap, 3) == 0 &&
            g_snap.hdr.magic == ODJI_CANVAS_MAGIC &&
            g_snap.hdr.w == ODJI_CANVAS_W &&
            g_snap.hdr.h == ODJI_CANVAS_H &&
            (g_snap.hdr.mode == 1u || g_snap.hdr.mode == 2u) &&
            g_snap.hdr.seq != last_seq) {
            last_seq = g_snap.hdr.seq;
            g2v_scale_3x_argb(va[flip], g_snap.pixels);
            int prc = dh_push_direct(plane, &fb[flip]);
            flip ^= 1;
            pushed++;
            if (pushed == 1u || pushed == 10u || (pushed % 300u) == 0u) {
                g2v_log("pushed=%u last_rc=%d seq=%u", pushed, prc, last_seq);
            }
        }
        usleep(8000); /* 125 Hz poll -> <8 ms presentation latency */
    }

    if (shm) munmap((void *)(uintptr_t)shm, sizeof(odji_canvas_shm_t));
    if (p_release) p_release(inst, plane);

cleanup_mem:
    if (p_fb_free) {
        void *h0 = NULL, *h1 = NULL;
        memcpy(&h0, fb[0].raw + 0x20, sizeof h0);
        memcpy(&h1, fb[1].raw + 0x20, sizeof h1);
        if (h0) p_fb_free(h0);
        if (h1) p_fb_free(h1);
    }
    return NULL;
}

static int g2v_init(void)
{
    if (!g2v_is_ui()) return 0;
    g_run = 1;
    if (pthread_create(&g_worker, NULL, g2v_worker_main, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    return 0;
}

static void g2v_exit(void)
{
    if (g_run) {
        g_run = 0;
        pthread_join(g_worker, NULL);
    }
}

static const odji_mod_t g_mod = {
    .name          = "g2-video0",
    .version       = "0.1.0",
    .api_version   = ODJI_MOD_API_VERSION,
    .init          = g2v_init,
    .exit          = g2v_exit,
    .register_menu = NULL,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void)
{
    return &g_mod;
}

#endif /* ODJI_G2_VIDEO0_TEST */
