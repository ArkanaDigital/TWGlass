// SPDX-License-Identifier: AGPL-3.0-or-later
// VIDEO0 ABI adapted from OpenN3Display n3_analog_disp.c (MIT).
// Copyright (c) 2026 OpenN3Display Contributors. See host/web/static/OpenN3Display-MIT.txt.
#include "panel.h"
#include "../view/fm_cvbs_demod.h"
#include <dlfcn.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

enum {
    STRIDE = (N3_WIDTH + 255) & ~255, Y_SIZE = STRIDE * N3_HEIGHT,
    ACTIVE = N3_HEIGHT * 4 / 3, LEFT = (N3_WIDTH - ACTIVE) / 2,
    ALLOC = STRIDE * ((N3_HEIGHT + 15) & ~15) * 3 / 2 + 4096
};
_Static_assert(ACTIVE <= N3_WIDTH && !(LEFT & 1) && !(N3_HEIGHT & 1), "NV12 alignment");

typedef struct { const char *name; void *attach, *detach, *priv; } device_t;
typedef struct {
    uint8_t enable, global, pre, pad;
    uint32_t alpha, order, pos;
    int32_t x, y;
} blend_t;
typedef struct {
    uint8_t reserved[0x20];
    void *mem;
    uint32_t format, pad[3], width, height, stride, pad2[2], y_rows, y_bytes;
    uint32_t pad3[2], uv_stride, uv_offset, pad4, uv_rows, uv_bytes, pad5[16], planes;
    uint8_t tail[0x330 - 0xb4];
} frame_t;
_Static_assert(sizeof(blend_t) == 24 && sizeof(frame_t) == 0x330 &&
               offsetof(frame_t, uv_offset) == 0x60 && offsetof(frame_t, planes) == 0xb0, "N3 display ABI");

typedef int (*cycle_t)(void *, int8_t, void *, void *);
static struct {
    int (*initialize)(device_t *);
    int (*device_open)(const char *, void *, void **);
    int (*device_start)(void *, void *);
    int (*device_stop)(void *, void *);
    int (*device_close)(void *);
    int (*mem_alloc)(void *, void **, size_t, uint32_t, uint32_t, uint32_t);
    int (*mem_map)(void *, void **);
    int (*mem_sync)(void *, uint32_t);
    int (*display_open)(void *, void **, uint32_t);
    int (*display_close)(void *, void **);
    int (*display_aquire_plane)(void *, uint32_t, int8_t *);
    int (*display_release_plane)(void *, int8_t);
    int (*display_plane_blending_set)(void *, int8_t, blend_t *);
    int (*display_register_frame_cycle_callback)(void *, int8_t, cycle_t, void *);
    int (*display_push_frame)(void *, int8_t, void *);
} hal;

typedef struct { frame_t frame; void *pixels; atomic_bool queued; } buffer_t;
static buffer_t buffers[3];
static void *ion, *dev, *display;
static int8_t plane = -1;
static int ion_started;
static atomic_uint returned;
static unsigned submitted;
static const char *failure;
#ifndef G2_SCREEN
static uint64_t deadline;
static volatile sig_atomic_t stop;

static void cancel(int sig) { (void)sig; stop = 1; }

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif

static int recycle(void *inst, int8_t id, void *frame, void *user) {
    (void)inst; (void)user;
    if (id == N3_PLANE)
        for (unsigned i = 0; i < 3; ++i)
            if (frame == &buffers[i].frame && atomic_exchange(&buffers[i].queued, 0))
                atomic_fetch_add(&returned, 1);
    return 0;
}

static const char *open_panel(void) {
#ifdef G2_SCREEN
    char value[PROP_VALUE_MAX];
    if (!__system_property_get("ro.product.device", value) &&
        !__system_property_get("ro.product.name", value)) return "MODEL";
    const char *id = !strncasecmp(value, "e3t", 3) && value[3] && strchr(" _-", value[3])
                   ? value + 4 : value;
    if (strcasecmp(id, G2_MODEL) || !__system_property_get("ro.build.version.incremental", value) ||
        strcmp(value, G2_BUILD)) return "MODEL";
#elif defined(__ANDROID__)
    char value[PROP_VALUE_MAX];
    if (!__system_property_get("ro.product.device", value) ||
        (strcmp(value, "e3t_zv300") && strcmp(value, "zv300")) ||
        !__system_property_get("ro.build.version.incremental", value) || strcmp(value, N3_BUILD)) return "MODEL";
#endif
    void *lib = dlopen("libduml_hal.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return "LIB";
#define LOAD(fn) if (!(hal.fn = dlsym(lib, "duss_hal_" #fn))) return "API_" #fn
    LOAD(initialize);
    LOAD(device_open);
    LOAD(device_start);
    LOAD(device_stop);
    LOAD(device_close);
    LOAD(mem_alloc);
    LOAD(mem_map);
    LOAD(mem_sync);
    LOAD(display_open);
    LOAD(display_close);
    LOAD(display_aquire_plane);
    LOAD(display_release_plane);
    LOAD(display_plane_blending_set);
    LOAD(display_register_frame_cycle_callback);
    LOAD(display_push_frame);
#undef LOAD
    static device_t devices[3];
    devices[0] = (device_t){ N3_ION, dlsym(lib, "duss_hal_attach_ion_mem"), dlsym(lib, "duss_hal_detach_ion_mem"), NULL };
    devices[1] = (device_t){ N3_DISPLAY, dlsym(lib, "duss_hal_attach_disp"), dlsym(lib, "duss_hal_detach_disp"), NULL };
    if (!devices[0].attach || !devices[0].detach || !devices[1].attach || !devices[1].detach) return "API";
    if (hal.initialize(devices)) return "INIT";
    uint32_t zero = 0;
    if (hal.device_open(N3_ION, &zero, &ion) || !ion || hal.device_start(ion, &zero)) return "ION";
    ion_started = 1;
    if (hal.device_open(N3_DISPLAY, &zero, &dev) || !dev || hal.display_open(dev, &display, 0) || !display)
        return "DISPLAY";
    int8_t requested = N3_PLANE;
    if (hal.display_aquire_plane(display, 6, &requested)) return "BUSY";
    plane = requested;
    if (plane != N3_PLANE) return "PLANE";
    blend_t blend = { .enable = 1, .global = 1, .alpha = 255 };
    if (hal.display_plane_blending_set(display, plane, &blend)) return "BLEND";
    if (hal.display_register_frame_cycle_callback(display, plane, recycle, NULL)) return "CYCLE";
    return NULL;
}

// Pixel-centre mapping as in analog-n3's nearest mode. Stretch each field to
// 4:3, keep chroma pairs together and only expand each distinct row once.
static void scale(uint8_t *dst, const uint8_t *src, unsigned rows) {
    for (unsigned step = 1; step <= 2; ++step) {
        unsigned h = N3_HEIGHT / step, prev = h;
        for (unsigned y = 0; y < h; ++y) {
            unsigned sy = (2*y + 1) * (rows / step) / (2*h);
            uint8_t *out = dst + y*STRIDE + LEFT;
            if (sy == prev) {
                memcpy(out, out - STRIDE, ACTIVE);
                continue;
            }
            const uint8_t *in = src + sy*CVBS_OUT_W;
            for (unsigned x = 0; x < ACTIVE; x += step) {
                unsigned sx = ((2*x + step) * CVBS_OUT_W / (2*ACTIVE*step)) * step;
                out[x] = in[sx];
                if (step == 2) out[x+1] = in[sx+1];
            }
            prev = sy;
        }
        dst += STRIDE*h;
        src += CVBS_OUT_W*(rows/step);
    }
}

static const char *submit(buffer_t *b, const uint8_t *src, unsigned rows) {
    frame_t *f = &b->frame;
    if (!b->pixels) {
        *f = (frame_t){ .format = 2, .width = N3_WIDTH, .height = N3_HEIGHT,
                        .stride = STRIDE, .y_rows = N3_HEIGHT, .y_bytes = Y_SIZE,
                        .uv_stride = STRIDE, .uv_offset = Y_SIZE, .uv_rows = N3_HEIGHT / 2,
                        .uv_bytes = Y_SIZE / 2, .planes = 2 };
        if (hal.mem_alloc(ion, &f->mem, ALLOC, 0x80, 0, 0) || !f->mem ||
            hal.mem_map(f->mem, &b->pixels) || !b->pixels) return "MEMORY";
        memset(b->pixels, 16, Y_SIZE);
        memset((uint8_t *)b->pixels + Y_SIZE, 128, Y_SIZE / 2);
    }
    if (src) {
        scale(b->pixels, src, rows);
        if (hal.mem_sync(f->mem, 1)) return "SYNC";
    }
    atomic_store(&b->queued, 1);
    if (hal.display_push_frame(display, plane, f)) return "PUSH";
    ++submitted;
    return NULL;
}

static int present_frame(const uint8_t *nv12, unsigned rows, int live) {
    buffer_t *b = &buffers[submitted % 3];
    if (atomic_load(&b->queued)) { failure = "STALLED"; return 1; }
    failure = submit(b, live || !b->pixels ? nv12 : NULL, rows);
    return failure != NULL;
}

int panel_present(const uint8_t *nv12, unsigned rows, int live) {
    if (failure) return 1;
    if (rows != 240 && rows != 288) { failure = "NO_SIGNAL"; return 1; }
    if (!display) {
#ifndef G2_SCREEN
        signal(SIGTERM, cancel);
        signal(SIGINT, cancel);
        signal(SIGHUP, cancel);
        deadline = now_ms() + N3_BENCH_MS;
#endif
        failure = open_panel();
        if (failure) return 1;
    }
#ifdef G2_SCREEN
    // The G2 receiver owns cancellation and signal-loss timing.
    (void)live;
    return present_frame(nv12, rows, 1);
#else
    // Replay an immutable recording at preview cadence. Never repeat a live field.
    while (!stop && now_ms() < deadline) {
        int rc = present_frame(nv12, rows, live);
        if (live || rc) return rc;
        usleep(N3_CAPTURE_MS * 1000);
    }
    return live;
#endif
}

int panel_finish(int status, int live) {
#ifdef G2_SCREEN
    (void)live;
#else
    if (!submitted && !failure) failure = "INPUT";
    if (live && status && !failure && !stop && now_ms() < deadline) failure = "ENDED";
#endif
    uint32_t zero = 0;
    const char *error = NULL;
    if (plane >= 0 && hal.display_release_plane(display, plane)) error = "release";
    if (display && hal.display_close(dev, &display) && !error) error = "display";
    if (dev && hal.device_close(dev) && !error) error = "device";
    if (ion_started && hal.device_stop(ion, &zero) && !error) error = "stop";
    if (ion && hal.device_close(ion) && !error) error = "ion";
#ifdef G2_SCREEN
    // The G2 USB stream carries only binary fields, including on shutdown.
    return failure || error ? 4 : status;
#else
    printf("PANEL %s frames=%u cycles=%u cleanup=%s\n", failure ? failure : "OK", submitted,
           atomic_load(&returned), error ? error : "ok");
    return failure || error ? 4 : 0;
#endif
}
