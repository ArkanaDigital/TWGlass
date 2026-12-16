// SPDX-License-Identifier: AGPL-3.0-or-later
// The decoder must treat VIDEO0 as optional, even with a valid field.
#include <assert.h>
#include <stdlib.h>
#include "../n3/panel.c"

static int acquired, opened, mapped, started;
static uint8_t image[ALLOC];
static int scenario(const char *name) { return !strcmp(getenv("N3_PANEL_TEST"), name); }

void *__real_dlopen(const char *, int);
void *__wrap_dlopen(const char *path, int flags) {
    assert(!strcmp(path, "libduml_hal.so") && !scenario("silent"));
    return __real_dlopen(NULL, flags);
}

int duss_hal_attach_ion_mem, duss_hal_detach_ion_mem, duss_hal_attach_disp, duss_hal_detach_disp;
int duss_hal_initialize(device_t *d) { return !d[0].name || !d[1].name; }
int duss_hal_device_open(const char *name, void *opts, void **out) {
    (void)opts;
    *out = (void *)name;
    opened++;
    return 0;
}
int duss_hal_device_start(void *id, void *opts) { (void)opts; started = 1; return id != ion; }
int duss_hal_device_stop(void *id, void *opts) {
    assert(id == ion && started && !acquired && opts);
    started = 0;
    return 0;
}
int duss_hal_device_close(void *id) {
    assert(!acquired && !display && opened && id);
    if (id == ion) assert(!started);
    return --opened == 0 && scenario("close");
}
int duss_hal_display_open(void *id, void **out, uint32_t mode) { *out = id; return mode != 0; }
int duss_hal_display_close(void *id, void **out) {
    assert(!acquired && id == *out);
    *out = NULL;
    return 0;
}
int duss_hal_display_aquire_plane(void *id, uint32_t mode, int8_t *p) {
    assert(id && mode == 6 && *p == N3_PLANE && !acquired);
    if (scenario("busy")) return -1;
    if (scenario("other")) ++*p;
    acquired = *p;
    return 0;
}
int duss_hal_display_release_plane(void *id, int8_t p) {
    assert(id == display && acquired && p == acquired);
    acquired = 0;
    return 0;
}
int duss_hal_display_plane_blending_set(void *id, int8_t p, blend_t *b) {
    assert(id && p == N3_PLANE && b->enable && b->alpha == 255);
    return 0;
}
int duss_hal_display_register_frame_cycle_callback(void *id, int8_t p, cycle_t cb, void *data) {
    assert(id && p == acquired && cb && !data);
    return 0;
}
int duss_hal_mem_alloc(void *id, void **out, size_t n, uint32_t attr, uint32_t a, uint32_t b) {
    assert(id && n >= Y_SIZE*3/2 && attr == 128 && !a && !b);
    *out = image;
    return scenario("oom");
}
int duss_hal_mem_map(void *mem, void **out) { *out = mem; mapped++; return 0; }
int duss_hal_mem_sync(void *mem, uint32_t dir) { return mem != image || dir != 1; }
int duss_hal_display_push_frame(void *id, int8_t p, void *desc) {
    const frame_t *f = desc;
    assert(id && p == acquired && mapped && f->format == 2 && f->planes == 2);
    assert(f->width == N3_WIDTH && f->height == N3_HEIGHT && f->stride == STRIDE);
    assert(f->uv_offset == Y_SIZE && f->uv_bytes == Y_SIZE / 2 && f->mem == image);
    const uint8_t *mid = image + Y_SIZE / 2;
    assert(mid[LEFT-1] == 16 && mid[LEFT+ACTIVE] == 16);
    assert(mid[LEFT+ACTIVE/4] >= 180 && mid[LEFT+ACTIVE*3/4] <= 70);
    assert(image[Y_SIZE] == 128 && image[Y_SIZE*3/2-1] == 128);
    return scenario("push");
}
