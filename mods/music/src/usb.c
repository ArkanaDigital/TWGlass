// SPDX-License-Identifier: AGPL-3.0-or-later
/* Headphones in the USB-C socket, through DJI's audio service. Calls and layouts as DJI's own test_audio_client of
 * 01.00.1600 uses them: one shared buffer, handed over full once per period. */
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "music.h"
#include "tgc.h"
#include "usb.h"

typedef struct { uint32_t rate, bits, channels, layout, position, option, volume, flags, buffer, values[2]; } stream;
typedef struct { uint32_t id, size; void *data; } buffer;
typedef struct { void *data; uint32_t size, used; uint64_t rest[18]; } frame;
_Static_assert(sizeof(stream) == 44 && sizeof(buffer) == 16 && sizeof(frame) == 160, "libaudioclient.so's layouts");

#define AUDIO(X) \
    X(open_dev, (const char *, const void *, int *)) \
    X(close_dev, (int)) \
    X(open_stream, (int, stream *, buffer *)) \
    X(close_stream, (int, buffer *)) \
    X(write_frame, (int, frame *))
#define DECLARE(name, args) static int (*p_##name) args;
AUDIO(DECLARE)

static struct { int open, dev; buffer b; frame f; uint32_t fill; int64_t clock, sent; } u;

static int load(void) {
    static void *so;
    if (so) return 0;
    if (!(so = dlopen("libaudioclient.so", RTLD_NOW))) return -1;
#define LOAD(name, args) if (!(p_##name = (int (*) args)dlsym(so, "audio_client_player_" #name))) { so = NULL; return -1; }
    AUDIO(LOAD)
    return 0;
}

int usb_open(void) {
    const char *test = getenv("TG_MUSIC_DEVICE");               /* on the bench: another of DJI's outputs */
    stream s = { .rate = USB_RATE, .bits = 16, .channels = 2, .position = 2, .volume = 100 };
    if (u.open) return 0;
    if (load() < 0 || p_open_dev(test ? test : "usb_out", NULL, &u.dev) < 0) return -1;
    memset(&u.f, 0, sizeof u.f);
    if (p_open_stream(u.dev, &s, &u.b) < 0 || !u.b.data || !u.b.size) {
        say("usb: the headphones do not take %d Hz stereo", USB_RATE);
        p_close_dev(u.dev);
        return -1;
    }
    u.f.data = u.b.data;
    u.f.size = u.b.size;
    u.fill = 0;
    u.clock = 0;
    u.open = 1;
    return 0;
}

void usb_close(void) {
    if (!u.open) return;
    p_close_stream(u.dev, &u.b);
    p_close_dev(u.dev);
    u.open = 0;
}

int usb_write(const int16_t *stereo, int frames) {
    const uint8_t *from = (const uint8_t *)stereo;
    for (uint32_t left = 4 * (uint32_t)frames; left;) {
        const uint32_t k = left < u.f.size - u.fill ? left : u.f.size - u.fill;
        memcpy((uint8_t *)u.f.data + u.fill, from, k);
        from += k;
        left -= k;
        u.fill += k;
        if (u.fill < u.f.size) break;
        /* two buffers ahead: whether the service itself waits for the headphones is not known */
        const int64_t now = tgc_mono_ms();
        int64_t due = u.clock + (u.sent - 2 * (int64_t)u.f.size) * 1000 / (4 * USB_RATE);
        if (!u.clock || now - due > 500) {
            u.clock = due = now;
            u.sent = 0;
        }
        if (due > now) usleep((useconds_t)(due - now) * 1000);
        u.f.used = u.f.size;
        u.sent += u.f.size;
        if (p_write_frame(u.dev, &u.f) < 0) return -1;          /* gives the next buffer in u.f */
        u.fill = 0;
    }
    return 0;
}
