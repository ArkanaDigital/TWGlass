// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * tw-screensrc — turn the N3 media server's liveview capture on (stream_source_type=1).
 *
 * The N3 leaves stream_source_type at 0 after boot, so app_liveview_pipe.json has no
 * display source and zv900_app_liveview_chn sends no frames even though a receiver can
 * subscribe. The stock DJI app changes this through IMediaBinderService.setParameter;
 * this small helper does the same from dji_services (the boot hook or tg screencast --n3).
 *
 * DJI's library is C++ (libc++), so the two value types are laid out as libc++ does and
 * the three exported methods are called through dlopen/dlsym; nothing of DJI's is built in.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* libc++ std::string (little endian, 24 bytes): short strings store size << 1 in byte 0
 * and the characters from byte 1; all keys used here fit in 22 bytes. */
typedef struct { char b[24]; } lstr_t;

/* dji::MbDataItem as MediaDataItem's copy constructor reads it. */
typedef struct {
    lstr_t key;
    uint32_t type;       /* 0 = int32, 1 = bool, 3 = uint64 */
    int32_t ival;
    uint8_t bval;
    uint8_t pad[7];
    uint64_t uval;
    lstr_t sval;
} mb_item_t;

static int lstr_set(lstr_t *s, const char *v) {
    size_t n = strlen(v);
    if (n > 22) return -1;
    memset(s, 0, sizeof *s);
    s->b[0] = (char)(n << 1);
    memcpy(s->b + 1, v, n);
    return 0;
}

int main(int argc, char **argv) {
    int value = argc > 1 ? atoi(argv[1]) : 1;
    void *h = dlopen("libmediabinder.so", RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        fprintf(stderr, "tw-screensrc: cannot load libmediabinder.so: %s\n", dlerror());
        return 1;
    }
    void (*ctor)(void *, lstr_t *) = NULL;
    int (*connect_fn)(void *) = NULL;
    int (*set_param)(void *, const mb_item_t *) = NULL;
    void (*dtor)(void *) = NULL;
    *(void **)&ctor = dlsym(h, "_ZN3dji17MediaBinderClientC1ERNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE");
    *(void **)&dtor = dlsym(h, "_ZN3dji17MediaBinderClientD1Ev");
    *(void **)&connect_fn = dlsym(h, "_ZN3dji17MediaBinderClient7connectEv");
    *(void **)&set_param = dlsym(h, "_ZN3dji17MediaBinderClient12setParameterERKNS_10MbDataItemE");
    if (!ctor || !dtor || !connect_fn || !set_param) {
        fprintf(stderr, "tw-screensrc: libmediabinder is missing the MediaBinderClient methods\n");
        dlclose(h);
        return 1;
    }
    uint64_t client[64];
    memset(client, 0, sizeof client);
    lstr_t name;
    if (lstr_set(&name, "tw-screensrc") < 0) { dlclose(h); return 1; }
    ctor(client, &name);
    int rc = -1;
    for (int i = 0; i < 20; i++) {
        rc = connect_fn(client);
        if (rc == 0) break;
        usleep(250000);
    }
    if (rc != 0) {
        fprintf(stderr, "tw-screensrc: cannot connect to the media service (%d)\n", rc);
        dtor(client);
        dlclose(h);
        return 1;
    }
    mb_item_t item;
    memset(&item, 0, sizeof item);
    if (lstr_set(&item.key, "stream_source_type") < 0) { dtor(client); dlclose(h); return 1; }
    item.type = 0;
    item.ival = value;
    int r = set_param(client, &item);
    fprintf(stderr, "tw-screensrc: stream_source_type=%d (%s)\n", value, r == 0 ? "ok" : "failed");
    if (r == 0) {
        int fd = open("/data/local/tmp/odji/lv.source", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            char c = value ? '1' : '0';
            (void)!write(fd, &c, 1);
            close(fd);
        }
    }
    dtor(client);
    dlclose(h);
    return r == 0 ? 0 : 1;
}
