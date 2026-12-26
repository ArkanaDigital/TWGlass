// SPDX-License-Identifier: AGPL-3.0-or-later
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "film_decoder.h"
#include "music.h"
#ifdef TG_MUSIC_N3
#include "tg_music_contract.h"
#endif

/* ---- parameter sets: H.264 7.3.2.1.1 and H.265 7.3.2.2, as far as the size -------------------------------- */

typedef struct { const uint8_t *p; size_t n, bit; int zeros; } bits;     /* bit: of the bytes without the 3s put between */

static unsigned one_bit(bits *b) {
    if (!(b->bit & 7) && b->n >= 1 && b->zeros >= 2 && *b->p == 3) { b->p++; b->n--; b->zeros = 0; }
    if (!b->n) return 0;
    const unsigned v = *b->p >> (7 - (b->bit++ & 7)) & 1;
    if (!(b->bit & 7)) { b->zeros = *b->p ? 0 : b->zeros + 1; b->p++; b->n--; }
    return v;
}

static unsigned take_bits(bits *b, int n) {
    unsigned v = 0;
    while (n--) v = v << 1 | one_bit(b);
    return v;
}

static unsigned ue(bits *b) {
    int zeros = 0;
    while (zeros < 31 && b->n && !one_bit(b)) zeros++;
    return (1u << zeros) - 1 + take_bits(b, zeros);
}

static int se(bits *b) { const unsigned v = ue(b); return v & 1 ? (int)((v + 1) / 2) : -(int)(v / 2); }

typedef struct { unsigned w, h, chroma, depth; } shape;

static shape h264_shape(bits b) {
    static const uint8_t high[] = { 100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135 };
    shape s = { .chroma = 1, .depth = 8 };
    const unsigned profile = take_bits(&b, 8);
    take_bits(&b, 16);
    ue(&b);
    if (memchr(high, (int)profile, sizeof high)) {
        if ((s.chroma = ue(&b)) == 3) one_bit(&b);
        s.depth = 8 + ue(&b);
        ue(&b);
        one_bit(&b);
        const int lists = one_bit(&b) ? s.chroma == 3 ? 12 : 8 : 0;
        for (int i = 0; i < lists; i++) {
            if (!one_bit(&b)) continue;
            for (int k = 0, last = 8; k < (i < 6 ? 16 : 64) && last; k++) last = (last + se(&b) + 256) & 255;
        }
    }
    ue(&b);
    const unsigned order = ue(&b);
    if (!order) ue(&b);
    if (order == 1) {
        one_bit(&b);
        se(&b);
        se(&b);
        for (unsigned n = ue(&b); n && b.n; n--) se(&b);
    }
    ue(&b);
    one_bit(&b);
    s.w = 16 * (ue(&b) + 1);
    s.h = 16 * (ue(&b) + 1);
    const unsigned fields = !one_bit(&b);
    if (fields) { s.h *= 2; one_bit(&b); }
    one_bit(&b);
    if (one_bit(&b)) {
        unsigned off = 2 * ue(&b);
        s.w -= off + 2 * ue(&b);
        off = 2 * (1 + fields) * ue(&b);
        s.h -= off + 2 * (1 + fields) * ue(&b);
    }
    return s;
}

static shape h265_shape(bits b) {
    shape s;
    take_bits(&b, 4);
    const int layers = (int)take_bits(&b, 3);
    one_bit(&b);
    for (int i = 0; i < 96; i++) one_bit(&b);
    const unsigned has = take_bits(&b, layers ? 16 : 0);
    for (int i = 0; i < layers; i++) {
        for (int k = has >> (15 - 2 * i) & 1 ? 88 : 0; k; k--) one_bit(&b);
        take_bits(&b, has >> (14 - 2 * i) & 1 ? 8 : 0);
    }
    ue(&b);
    if ((s.chroma = ue(&b)) == 3) one_bit(&b);
    s.w = ue(&b);
    s.h = ue(&b);
    if (one_bit(&b)) {
        unsigned off = 2 * ue(&b);
        s.w -= off + 2 * ue(&b);
        off = 2 * ue(&b);
        s.h -= off + 2 * ue(&b);
    }
    s.depth = 8 + ue(&b);
    return s;
}

int film_size(int codec, const uint8_t *p, size_t n, int *w, int *h, const char **why) {
    const int h265 = codec == CODEC_H265;
    for (size_t i = 0; i + 6 < n; i++) {
        if (p[i] || p[i + 1] || p[i + 2] != 1) continue;
        const int unit = h265 ? p[i + 3] >> 1 & 63 : p[i + 3] & 31;
        if (h265 ? unit < 32 : unit && unit < 6) return 0;      /* the picture itself: they come before it */
        if (unit != (h265 ? 33 : 7)) continue;
        const size_t at = i + (h265 ? 5 : 4);
        const bits b = { p + at, n - at, 0, 0 };
        const shape s = h265 ? h265_shape(b) : h264_shape(b);
        if (s.chroma != 1 || s.depth > (h265 ? 10 : 8)) {
            *why = h265 ? "The goggles cannot decode this kind of H.265. Convert the film to H.264." :
                   s.chroma == 1 ? "The goggles cannot decode 10-bit H.264. Convert the film to 8 bits." :
                   "The goggles cannot decode this kind of H.264. Convert it to the usual one (4:2:0).";
            return -1;
        }
        if (s.w < 32 || s.h < 16 || s.w > 4096 || s.h > 2304 || s.w & 1 || s.h & 1) {
            *why = "The goggles cannot decode pictures of this size.";
            return -1;
        }
        *w = (int)s.w;
        *h = (int)s.h;
        return 1;
    }
    return 0;
}

/* ---- the decoder ---------------------------------------------------------------------------------------------- */

static struct {
    int codec, w, h, turn;          /* of the film */
    int out_w, out_h;               /* of the pictures */
} d;

void decoder_size(int *w, int *h) { *w = d.turn & 1 ? d.out_h : d.out_w; *h = d.turn & 1 ? d.out_w : d.out_h; }

static int size_up(int codec, const uint8_t *first, size_t n, int turn, const char **why) {
    d.codec = codec;
    d.turn = turn;
    *why = "This film does not say how its pictures are coded.";
    if (film_size(codec, first, n, &d.w, &d.h, why) <= 0) return -1;
    const double f = fmin(1, fmin((double)PANEL_W / (turn & 1 ? d.h : d.w), (double)PANEL_H / (turn & 1 ? d.w : d.h)));
    d.out_w = 2 * (int)(d.w * f / 2 + .5);
    d.out_h = 2 * (int)(d.h * f / 2 + .5);
    *why = "The goggles cannot decode pictures of this size.";
    return d.out_w < 32 || d.out_h < 32 ? -1 : 0;       /* film_picture.c takes 32 at a time */
}

#ifndef TG_HOST
/* Through DJI's libraries: names, layouts and the order of the calls as in mods/pcdisplay/bridge/hwdec.c, which has them
 * from DJI's test_vdec. What only films need was tried on 01.00.1600 (docs/safety.md). */

#define U32(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))
#define U64(p, o) (*(uint64_t *)((uint8_t *)(p) + (o)))
#define PTR(p, o) (*(void **)((uint8_t *)(p) + (o)))
enum { STREAM_DESC = 0x1c8, FRAME_DESC = 0x330, MEM = 0x20, STREAM_W = 0x30, STREAM_H = 0x34, STREAM_LEN = 0x40, STREAM_TAG = 0x1c0,
       FORMAT = 0x28, TAG = 0x30, W = 0x38, H = 0x3c, STRIDE = 0x40, LUMA_H = 0x4c, LUMA_N = 0x50, CHROMA_STRIDE = 0x5c,
       CHROMA_AT = 0x60, CHROMA_H = 0x68, CHROMA_N = 0x6c, PLANES = 0xb0 };

#define STREAMS 4
#define STREAM_SIZE (4u << 20)
/* The decoder needs as many as a film refers back to and one more, up to 17, or gives none at all; the others are those
 * on their way to the screen. It takes no more than 20. */
#define FRAMES 20
#define FRAMES_LEAST 8
/* What duss_hal_mem_sync is to do before the processor reads a picture. 9 takes the last one out of its cache, 2 writes the
 * cache back, as for a device (N3 01.00.0900, libduml_hal.so).
 * shortcut: Goggles 3 keep the 2 that films were tested with there, 9 after a look at their library. */
#ifdef TG_MUSIC_N3
#define FOR_READING 9
#else
#define FOR_READING 2
#endif

typedef struct { const char *name; void *attach, *detach, *rest; } device;
static struct {
    int (*initialize)(device *);
    int (*device_open)(const char *, void *, void **);
    int (*device_start)(void *, void *);
    int (*mem_alloc)(void *, void **, uint32_t size, uint32_t align, uint32_t, uint32_t cached);
    int (*mem_map)(void *, void **);
    int (*mem_sync)(void *, uint32_t);
    int (*decstrm)(void *, void **);
} hal;

static struct {
    void *vdec, *ion, *stream[STREAMS], *stream_at[STREAMS], *frame[FRAMES], *frame_at[FRAMES];
    int frames, failed;
    pthread_mutex_t mu;             /* over what follows */
    int busy[STREAMS], ready;
    void *out[FRAMES];
} v = { .mu = PTHREAD_MUTEX_INITIALIZER };

/* from the library's threads; nothing may be given back from in here */
static int on_empty(void *user, void *desc) {
    (void)user;
    pthread_mutex_lock(&v.mu);
    for (int i = 0; i < STREAMS; i++) if (v.stream[i] == desc) v.busy[i] = 0;
    pthread_mutex_unlock(&v.mu);
    return 0;
}

static int on_start(void *user, void *desc) { (void)user; (void)desc; return 0; }

static int on_picture(void *user, void *desc) {
    (void)user;
    pthread_mutex_lock(&v.mu);
    if (v.ready < FRAMES) v.out[v.ready++] = desc;
    pthread_mutex_unlock(&v.mu);
    return 0;
}

static int on_error(void *user, void *desc, uint32_t what) {
    static int told;
    (void)user; (void)desc;
    if (told++ < 3) say("film: the decoder reports %u", what);
    return 0;
}

static int load(void) {
    void *h = dlopen("libduml_hal.so", RTLD_NOW | RTLD_GLOBAL), *c = dlopen("libduml_vcodec.so", RTLD_NOW | RTLD_GLOBAL);
    static device list[3];
    if (!h || !c) return -1;
#define L(from, name, symbol) if (!(*(void **)&hal.name = dlsym(from, symbol))) return -1
    L(h, initialize, "duss_hal_initialize");
    L(h, device_open, "duss_hal_device_open");
    L(h, device_start, "duss_hal_device_start");
    L(h, mem_alloc, "duss_hal_mem_alloc");
    L(h, mem_map, "duss_hal_mem_map");
    L(h, mem_sync, "duss_hal_mem_sync");
    L(c, decstrm, "duss_hal_vdec_decstrm");
#undef L
    /* the toolkit has named the memory and the display already: a second list is added to the first */
    list[0] = (device){ "/dev/vdec0", dlsym(c, "duss_hal_attach_vdec"), dlsym(c, "duss_hal_detach_vdec"), NULL };
#ifdef TG_MUSIC_N3
    /* N3 needs its ion memory device in the list under the name its node has (the G3 toolkit
     * has it registered already there). */
    list[1] = (device){ N3_ION, dlsym(h, "duss_hal_attach_ion_mem"), dlsym(h, "duss_hal_detach_ion_mem"), NULL };
    if (!list[1].attach || !list[1].detach) return -1;
#endif
    return list[0].attach && list[0].detach && !hal.initialize(list) ? 0 : -1;
}

static int make_stream(int i) {
    void *s = calloc(1, STREAM_DESC);
    if (!s || hal.mem_alloc(v.ion, &PTR(s, MEM), STREAM_SIZE, 0x80, 0, 0)) return -1;
    U32(s, STREAM_W) = (uint32_t)d.w;
    U32(s, STREAM_H) = (uint32_t)d.h;
    v.stream[i] = s;
    hal.mem_map(PTR(s, MEM), &v.stream_at[i]);
    return v.stream_at[i] ? 0 : -1;
}

static int make_frame(int i) {
    const uint32_t stride = (uint32_t)(d.out_w + 255) / 256 * 256, luma = stride * (uint32_t)d.out_h;
    const uint32_t size = stride * ((uint32_t)(d.out_h + 15) / 16 * 16) * 3 / 2;
    void *f = calloc(1, FRAME_DESC);
    if (!f || hal.mem_alloc(v.ion, &PTR(f, MEM), (size + 8191) / 4096 * 4096, 0x80, 0, 0x10)) { free(f); return -1; }
    U32(f, FORMAT) = 2;             /* NV12 */
    U32(f, W) = (uint32_t)d.out_w;
    U32(f, H) = U32(f, LUMA_H) = (uint32_t)d.out_h;
    U32(f, STRIDE) = U32(f, CHROMA_STRIDE) = stride;
    U32(f, CHROMA_AT) = luma;
    U32(f, CHROMA_H) = (uint32_t)d.out_h / 2;
    U32(f, PLANES) = 2;
    v.frame[i] = f;
    hal.mem_map(PTR(f, MEM), &v.frame_at[i]);
    return v.frame_at[i] ? 0 : -1;
}

static int step(const char *what, int result) {
    if (result) say("film: %s: %d", what, result);
    return result;
}

int decoder_open(int codec, const uint8_t *first, size_t n, int turn, const char **why) {
    uint32_t zero = 0;
    if (size_up(codec, first, n, turn, why) < 0) return -1;
    /* the smallest that came back; of 160x120 and 64x36 nothing ever does */
    if (codec == CODEC_H265 ? d.w < 176 || d.h < 144 : d.w < 48 || d.h < 48) return -1;
    *why = "The goggles' decoder is not free.";
    if (step("the decoder's libraries", load())) return -1;
#ifdef TG_MUSIC_N3
    hal.device_open(N3_ION, &zero, &v.ion);
#else
    hal.device_open("/dev/ion0", &zero, &v.ion);        /* refused, as the toolkit has it open, but the handle comes */
#endif
    if (step("its memory", v.ion ? 0 : -1)) return -1;
    uint8_t open[0x50] = { 0 }, start[0x30] = { 0 };
    U32(open, 0) = codec == CODEC_H265;
    U32(open, 4) = 1;
    PTR(open, 8) = (void *)on_empty;
    PTR(open, 16) = (void *)on_start;
    PTR(open, 24) = (void *)on_picture;
    PTR(open, 32) = (void *)on_error;
    if (step("the decoder", hal.device_open("/dev/vdec0", open, &v.vdec))) return -1;
    *why = "The goggles have too little memory left for this film.";
    for (int i = 0; i < STREAMS; i++) if (make_stream(i) < 0) return -1;
    while (v.frames < FRAMES && make_frame(v.frames) == 0) v.frames++;
    if (v.frames < FRAMES_LEAST) return -1;
    if (v.frames < FRAMES) say("film: memory for %d pictures only", v.frames);
    static struct { void **frame, **stream; uint32_t frames, streams; } pool;
    pool.frame = v.frame;
    pool.stream = v.stream;
    pool.frames = (uint32_t)v.frames;
    pool.streams = STREAMS;
    PTR(start, 0x10) = &pool;
    if (d.out_w != d.w || d.out_h != d.h) { U32(start, 0x18) = (uint32_t)d.out_w; U32(start, 0x1c) = (uint32_t)d.out_h; }
    U32(start, 0x20) = 256;         /* a row's bytes are a multiple of it */
    *why = "The goggles' decoder does not take this film.";
    if (step("the decoder's start", hal.device_start(v.vdec, start))) return -1;
    for (int i = 0; i < v.frames; i++) decoder_give(&(film_frame){ .frame = v.frame[i] });
    return 0;
}

int decoder_feed(const uint8_t *p, size_t n, int64_t tag) {
    int i = 0, w = d.w, h = d.h;
    const char *why;
    if (v.failed) return -1;
    /* another size than its memory was made for, or a packet beyond all measure: left out */
    if (n > STREAM_SIZE || film_size(d.codec, p, n, &w, &h, &why) < 0 || w != d.w || h != d.h) return 1;
    pthread_mutex_lock(&v.mu);
    while (i < STREAMS && v.busy[i]) i++;
    if (i < STREAMS) v.busy[i] = 1;
    pthread_mutex_unlock(&v.mu);
    if (i == STREAMS) return 0;
    memcpy(v.stream_at[i], p, n);
    U32(v.stream[i], STREAM_LEN) = (uint32_t)n;
    U64(v.stream[i], STREAM_TAG) = (uint64_t)tag;
    void *request[2] = { NULL, v.stream[i] };
    if (!hal.decstrm(v.vdec, request)) return 1;
    say("film: the decoder takes no more");
    v.failed = 1;
    return -1;
}

int decoder_take(film_frame *f) {
    for (;;) {
        void *desc = NULL;
        int i = 0;
        pthread_mutex_lock(&v.mu);
        if (v.ready) {
            desc = v.out[0];
            memmove(v.out, v.out + 1, sizeof v.out[0] * (size_t)--v.ready);
        }
        pthread_mutex_unlock(&v.mu);
        if (!desc) return 0;
        while (i < v.frames && v.frame[i] != desc) i++;
        *f = (film_frame){ .tag = (int64_t)U64(desc, TAG), .frame = desc };
        if (i == v.frames || !U32(desc, LUMA_N) || !U32(desc, CHROMA_N)) { decoder_give(f); continue; }      /* handed back empty */
        const uint8_t *at = v.frame_at[i];
        hal.mem_sync(PTR(desc, MEM), FOR_READING);
        f->p = (film_picture){ at, at + U32(desc, CHROMA_AT), (int)U32(desc, W), (int)U32(desc, H), (int)U32(desc, STRIDE), d.turn };
        return 1;
    }
}

void decoder_give(const film_frame *f) {
    void *request[2] = { f->frame, NULL };
    if (hal.decstrm(v.vdec, request)) say("film: the decoder does not take a picture back");
}

#else
/* On another machine: pictures of one shade that tells which packet they came from, or those in $TG_FILM_PICTURES (NV12,
 * one after the other, $TG_FILM_RATE of them a second). In the order they are seen, and late, as the decoder's come. */
#include <stdio.h>

enum { KEEPS = 3, SHADES = 200 };
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int64_t held[12];
static int holds, gone;

int decoder_open(int codec, const uint8_t *first, size_t n, int turn, const char **why) { return size_up(codec, first, n, turn, why); }

int decoder_feed(const uint8_t *p, size_t n, int64_t tag) {
    (void)p; (void)n;
    pthread_mutex_lock(&mu);
    const int full = holds == 12;
    int i = full ? 0 : holds++;
    /* one of another part of the film begins anew: it comes behind all that is there */
    for (; i && held[i - 1] >> 48 == tag >> 48 && held[i - 1] > tag; i--) held[i] = held[i - 1];
    if (!full) held[i] = tag;
    pthread_mutex_unlock(&mu);
    return !full;
}

int decoder_take(film_frame *f) {
    static uint8_t *memory[8];
    static int next;
    static FILE *film;
    const char *path = getenv("TG_FILM_PICTURES");
    const size_t luma = (size_t)d.out_w * (size_t)d.out_h;
    pthread_mutex_lock(&mu);
    const int none = holds <= KEEPS || gone == 6;
    f->tag = held[0];
    if (!none) memmove(held, held + 1, sizeof held[0] * (size_t)--holds);
    pthread_mutex_unlock(&mu);
    if (none) return 0;
    uint8_t *m = memory[next] ? memory[next] : (memory[next] = malloc(luma * 3 / 2));
    next = (next + 1) % 8;
    const int64_t us = (f->tag & 0xffffffffffffll) - (1ll << 47);
    memset(m, (int)(20 + us / 1000 / 40 % SHADES), luma);
    memset(m + luma, 128, luma / 2);
    if (path && (film || (film = fopen(path, "rb")))) {
        fseeko(film, (off_t)llround((double)us * atof(getenv("TG_FILM_RATE")) / 1e6) * (off_t)(luma * 3 / 2), SEEK_SET);
        if (!fread(m, luma * 3 / 2, 1, film)) memset(m, 16, luma);
    }
    f->p = (film_picture){ m, m + luma, d.out_w, d.out_h, d.out_w, d.turn };
    f->frame = m;
    gone++;
    return 1;
}

void decoder_give(const film_frame *f) { (void)f; gone--; }
#endif
