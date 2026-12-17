// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <string.h>
#include "../g2/screen.h"

static const char *scenario;
static int is(const char *name) { return !strcmp(scenario, name); }

#define PROP_VALUE_MAX 92
static int __system_property_get(const char *name, char *out) {
    const char *value;
    if (!strcmp(name, "ro.product.device"))
        value = is("wrong") ? "e3t_zv300" : is("unknown") ? G2_MODEL "0" : is("fallback") ? "" : "e3t_" G2_MODEL;
    else if (!strcmp(name, "ro.product.name")) value = "E3T " G2_MODEL;
    else {
        assert(!strcmp(name, "ro.build.version.incremental"));
        value = is("build") ? G2_BUILD "0" : G2_BUILD;
    }
    strcpy(out, value);
    return (int)strlen(value);
}

#include "../n3/panel.c"

static int opened, acquired, started, allocated, black;
static uint8_t images[3][ALLOC];
static cycle_t cycle;
static fm_cvbs_demod_t field;
static volatile sig_atomic_t stopped;
static void on_stop(int sig) { stopped = sig; }

void *__real_dlopen(const char *, int);
void *__wrap_dlopen(const char *path, int flags) {
    assert(!is("wrong") && !is("unknown") && !is("build") && !is("idle"));
    assert(!strcmp(path, "libduml_hal.so"));
    return __real_dlopen(NULL, flags);
}

int duss_hal_attach_ion_mem, duss_hal_detach_ion_mem, duss_hal_attach_disp, duss_hal_detach_disp;
int duss_hal_initialize(device_t *d) {
    assert(!strcmp(d[0].name, N3_ION) && !strcmp(d[1].name, N3_DISPLAY) && !d[2].name);
    return 0;
}
int duss_hal_device_open(const char *name, void *opts, void **out) {
    assert(opts && opened < 2);
    *out = (void *)name;
    opened++;
    return 0;
}
int duss_hal_device_start(void *id, void *opts) {
    assert(id == ion && opts);
    started = 1;
    return 0;
}
int duss_hal_device_stop(void *id, void *opts) {
    assert(id == ion && opts && started && !acquired);
    started = 0;
    return 0;
}
int duss_hal_device_close(void *id) {
    assert(id && opened && !acquired && !display);
    opened--;
    return 0;
}
int duss_hal_display_open(void *id, void **out, uint32_t mode) {
    *out = id;
    return mode != 0;
}
int duss_hal_display_close(void *id, void **out) {
    assert(id == *out && !acquired);
    *out = NULL;
    return 0;
}
int duss_hal_display_aquire_plane(void *id, uint32_t mode, int8_t *p) {
    assert(id == display && mode == 6 && *p == N3_PLANE && !acquired);
    if (is("busy")) return -1;
    if (is("other")) ++*p;
    acquired = *p;
    return 0;
}
int duss_hal_display_release_plane(void *id, int8_t p) {
    assert(id == display && acquired && p == acquired);
    acquired = 0;
    return is("release");
}
int duss_hal_display_plane_blending_set(void *id, int8_t p, blend_t *b) {
    assert(id && acquired == N3_PLANE && p == acquired && b->enable && b->alpha == 255);
    return 0;
}
int duss_hal_display_register_frame_cycle_callback(void *id, int8_t p, cycle_t cb, void *data) {
    assert(id && p == acquired && cb && !data);
    cycle = cb;
    return 0;
}
int duss_hal_mem_alloc(void *id, void **out, size_t n, uint32_t attr, uint32_t a, uint32_t b) {
    assert(id == ion && n == ALLOC && attr == 128 && !a && !b && allocated < 3);
    *out = images[allocated++];
    return 0;
}
int duss_hal_mem_map(void *mem, void **out) { *out = mem; return 0; }
int duss_hal_mem_sync(void *mem, uint32_t dir) {
    assert(mem && dir == 1);
    return is("sync");
}
int duss_hal_display_push_frame(void *id, int8_t p, void *desc) {
    const frame_t *f = desc;
    const uint8_t *y = f->mem, *uv = y + Y_SIZE;
    assert(id && p == acquired && f->format == 2 && f->planes == 2 && f->uv_offset == Y_SIZE);
    assert(y[LEFT-1] == 16 && y[LEFT+ACTIVE] == 16 && uv[0] == 128);
    assert(y[LEFT] == (black ? 16 : 235));
    assert(y[(N3_HEIGHT-1)*STRIDE+LEFT] == (black ? 16 : 180));
    assert(uv[LEFT] == (black ? 128 : 51) && uv[LEFT+1] == (black ? 128 : 191));
    if (is("push")) return -1;
    if (!is("stall")) cycle(id, p, desc, NULL);
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    scenario = argv[1];
    signal(SIGTERM, on_stop);
    assert(!screen_show(NULL) && !opened);
    int rc = 0;
    if (!is("idle")) {
        field.out_h = 240;
        memset(field.out_y, 235, sizeof field.out_y);
        field.out_y[239][0] = field.out_y[287][0] = 180;
        memset(field.out_c[0], 50, sizeof field.out_c[0]);
        memset(field.out_c[1], 190, sizeof field.out_c[1]);
        field.out_c[0][1][0]++;
        field.out_c[1][1][0]++;
        rc = screen_show(&field);
        if (!rc) {
            raise(SIGTERM);
            assert(stopped == SIGTERM);
            if (is("stall")) {
                assert(!screen_show(&field) && !screen_show(&field));
                rc = screen_show(NULL);
                assert(rc == 4 && images[0][LEFT] == 235);
            } else {
                black = 1;
                assert(!screen_show(NULL) && !screen_show(NULL));
                field.out_h = 288;
                black = 0;
                assert(!screen_show(&field));
                black = 1;
                if (is("disconnect")) rc = 3;
            }
        }
    }
    rc = screen_close(rc);
    assert(!opened && !acquired && !started);
    unsigned expected = is("stall") ? 3 :
        is("live") || is("fallback") || is("disconnect") || is("release") ? 4 : 0;
    assert(submitted == expected && atomic_load(&returned) == (is("stall") ? 0 : expected));
    return rc;
}
