// SPDX-License-Identifier: AGPL-3.0-or-later
/* MP4 (ISO 14496-12, -14, -15) and Matroska (RFC 9559). A film is somebody else's file: every size and offset in it is
 * checked before it is used. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "film_file.h"
#include "film_link.h"
#include "tg_music_contract.h"
#include "tgc.h"

/* What a file may take of the goggles' memory, and of their time. */
#define INDEX_MAX (24u << 20)       /* bytes of its index; three hours take about 6 MB */
#define PACKET_MAX (4u << 20)
#define SETS_MAX (64u << 10)        /* the pictures' own settings */
#define HEAD_MAX 256                /* what all packets of a track begin with */
#define BOXES_MAX 100000            /* before the index; one that is written in pieces has thousands */
#define ELEMENTS_MAX 1000           /* before the first pictures; there are about ten */
#define UNPACKED_MAX (64u << 10)
#define SECOND 1000000

typedef struct { const uint8_t *p; uint32_t n; } table;

/* where a track of an MP4 is being read. Its tables are coded as runs, so this only goes forward. */
typedef struct {
    uint32_t i, chunk, in_chunk, stsc, stts, stts_left, ctts, ctts_left, stss;
    uint64_t at;
    int64_t dts;
} cursor;

typedef struct {
    film_track t;
    uint8_t *sets;                  /* video: its parameter sets, each after a start code */
    size_t sets_n;
    int nal;                        /* video: how many bytes tell a unit's length */
    /* MP4 */
    uint32_t scale, samples, fixed; /* fixed: the size of all of them, 0: stsz has each */
    double shift;                   /* in units of 1/scale: what the edit list takes off */
    table stts, ctts, stsc, stsz, stco, stss;
    int wide;                       /* stco has 64 bits */
    cursor c;
    /* Matroska */
    uint64_t number;
    uint8_t *head;                  /* what was left out at the start of every packet */
    size_t head_n;
    int packed;                     /* by zlib */
    int64_t delay;                  /* what the sound's coder put before the sound */
    int64_t each;                   /* how long a picture is seen */
} track;

struct film_file {
    int fd, mkv, n, hear;
    uint64_t size;
    int64_t length;
    film_track shown[FILM_TRACKS];
    track t[FILM_TRACKS];
    uint8_t *index, *buf, *out;     /* an MP4's index; a packet as it lies in the file, and as it is handed on */
    size_t buf_n, out_n;
    /* Matroska */
    uint64_t at;                    /* the next element */
    int64_t tick, cluster;          /* nanoseconds; in ticks */
    int64_t from;                   /* after a jump: pictures before the key picture at this time are left out */
    struct { int64_t us; uint64_t at; } *cue;
    int cues;
    const uint8_t *lace;            /* the rest of a block with several packets */
    uint32_t lace_size[256];
    int lace_i, laces, lace_track;
};

/* ---- bytes ------------------------------------------------------------------------------------------ */

static uint32_t b16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t b32(const uint8_t *p) { return b16(p) << 16 | b16(p + 2); }
static uint64_t b64(const uint8_t *p) { return (uint64_t)b32(p) << 32 | b32(p + 4); }

static film_pieces *far;
static _Atomic int patience;

void film_from(film_pieces *p, int ms) { far = p; film_patience(ms); }
void film_patience(int ms) { atomic_store(&patience, ms); }

int film_waits(void) {
    const int64_t since = far ? atomic_load(&far->waits) : 0;
    return since ? (int)(tgc_mono_ms() - since) + 1 : 0;
}

/* as pread */
static ssize_t read_piece(film_pieces *p, void *to, size_t n, uint64_t at) {
    const int64_t want = (int64_t)(at / PIECE), last = atomic_load(&p->near[0]);
    const size_t from = at % PIECE;
    if (n > PIECE - from) n = PIECE - from;
    if (want < last - 1 || want > last + PIECES_AHEAD) atomic_store(&p->near[1], last);
    atomic_store(&p->near[0], want);
    for (int64_t since = 0;; usleep(3000)) {
        atomic_fetch_add(&p->turns, 1);
        for (int i = 0; i < PIECES; i++) {
            if (atomic_load(&p->piece[i].is) != want) continue;
            memcpy(to, p->piece[i].data + from, n);
            atomic_thread_fence(memory_order_acquire);
            if (atomic_load(&p->piece[i].is) != want) break;        /* another one took its place meanwhile */
            atomic_store(&p->waits, 0);
            return (ssize_t)n;
        }
        const int64_t now = tgc_mono_ms();
        if (!since) atomic_store(&p->waits, since = now);
        if (!atomic_load(&p->gone) && now - since < atomic_load(&patience)) continue;
        errno = EIO;
        return -1;
    }
}

static int read_at(film_file *f, uint64_t at, void *to, size_t n) {
    if (at > f->size || n > f->size - at) return -1;
    for (size_t got = 0; got < n;) {
        const ssize_t r = f->fd < 0 ? read_piece(far, (uint8_t *)to + got, n - got, at + got)
                                    : pread(f->fd, (uint8_t *)to + got, n - got, (off_t)(at + got));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static uint8_t *room(uint8_t **buf, size_t *have, size_t n) {
    if (n > *have) {
        uint8_t *b = realloc(*buf, n);
        if (!b) return NULL;
        *buf = b;
        *have = n;
    }
    return *buf;
}

static uint8_t *load(film_file *f, uint64_t at, uint64_t n) {
    uint8_t *b = n && n <= INDEX_MAX ? malloc((size_t)n) : NULL;
    if (b && read_at(f, at, b, (size_t)n) < 0) { free(b); b = NULL; }
    return b;
}

static void copy_text(char *out, size_t cap, table in) {
    const size_t n = in.n < cap ? in.n : cap - 1;
    if (n) memcpy(out, in.p, n);
    out[n] = 0;
}

static uint8_t *copy(table in, size_t *n) {
    uint8_t *b = in.n ? malloc(in.n) : NULL;
    if (b) memcpy(b, in.p, in.n);
    *n = b ? in.n : 0;
    return b;
}

/* v / scale seconds in microseconds; whatever a file says, nothing lies more than 30 years away */
static int64_t scaled(double v, double scale) {
    const double s = v / scale;
    return s > 1e9 ? (int64_t)1e15 : s > -1e9 ? llround(s * SECOND) : (int64_t)-1e15;
}

/* ---- video: avcC and hvcC, and packets after them ------------------------------------------------------ */

static const uint8_t START[4] = { 0, 0, 0, 1 };

static void add_set(track *t, const uint8_t *p, size_t n) {
    if (!n || t->sets_n + n > SETS_MAX) return;
    uint8_t *b = realloc(t->sets, t->sets_n + 4 + n);
    if (!b) return;
    memcpy(b + t->sets_n, START, 4);
    memcpy(b + t->sets_n + 4, p, n);
    t->sets = b;
    t->sets_n += 4 + n;
}

static void video_config(track *t, table in) {
    const int h265 = t->t.codec == CODEC_H265;
    if (in.n < (h265 ? 23 : 7)) { t->t.codec = CODEC_OTHER; return; }
    const uint8_t *q = in.p + (h265 ? 23 : 5), *const end = in.p + in.n;
    t->nal = (in.p[h265 ? 21 : 4] & 3) + 1;
    for (int kinds = h265 ? in.p[22] : 2, k = 0; k < kinds; k++) {
        if (end - q < (h265 ? 3 : 1)) return;
        unsigned sets = h265 ? b16(q + 1) : k ? *q : *q & 31;
        for (q += h265 ? 3 : 1; sets--; q += 2 + b16(q)) {
            if (end - q < 2 || (size_t)(end - q - 2) < b16(q)) return;
            add_set(t, q + 2, b16(q));
        }
    }
}

/* As the decoder takes it: units after start codes instead of their lengths, and a key picture with its sets. */
static int video_packet(film_file *f, const track *t, const uint8_t *p, size_t n, film_packet *k) {
    const size_t sets = k->key ? t->sets_n : 0, len = (size_t)t->nal;
    uint8_t *o = room(&f->out, &f->out_n, sets + n + 4 * (n / (len + 1) + 1));
    if (!o) return 0;
    if (sets) memcpy(o, t->sets, sets);
    size_t w = sets;
    while (n > len) {
        size_t unit = 0;
        for (size_t i = 0; i < len; i++) unit = unit << 8 | *p++;
        n -= len;
        if (unit > n) break;
        if (unit) {
            memcpy(o + w, START, 4);
            memcpy(o + w + 4, p, unit);
            w += 4 + unit;
        }
        p += unit;
        n -= unit;
    }
    k->data = o;
    k->size = w;
    return w > sets;
}

/* ---- MP4 --------------------------------------------------------------------------------------------------- */

/* the content of the first box of this type; empty when there is none */
static table box(table in, const char *type) {
    while (in.n >= 8) {
        uint64_t size = b32(in.p);
        uint32_t head = 8;
        if (size == 1 && in.n >= 16) { size = b64(in.p + 8); head = 16; }
        if (!size) size = in.n;
        if (size < head || size > in.n) break;
        if (!memcmp(in.p + 4, type, 4)) return (table){ in.p + head, (uint32_t)size - head };
        in = (table){ in.p + size, in.n - (uint32_t)size };
    }
    return (table){ NULL, 0 };
}

/* a box that is a table: its entries of `size` bytes, after version, flags and their number */
static table entries(table in, const char *type, uint32_t size) {
    const table b = box(in, type);
    if (b.n < 8) return (table){ NULL, 0 };
    const uint32_t n = b32(b.p + 4), fit = (b.n - 8) / size;
    return (table){ b.p + 8, n < fit ? n : fit };
}

static table past(table b, uint32_t n) { return b.n > n ? (table){ b.p + n, b.n - n } : (table){ NULL, 0 }; }

/* the content of a descriptor, as an "esds" box has them */
static table descriptor(table in, int tag) {
    const uint8_t *p = in.p, *const end = p + in.n;
    while (end - p >= 2) {
        const int is = *p++;
        uint32_t n = 0;
        for (int i = 0; i < 4 && p < end; i++) {
            n = n << 7 | (*p & 127);
            if (!(*p++ & 128)) break;
        }
        if (n > (size_t)(end - p)) n = (uint32_t)(end - p);
        if (is == tag) return (table){ p, n };
        p += n;
    }
    return (table){ NULL, 0 };
}

/* e: a sample entry after its size and type */
static void mp4_sound(track *t, table e) {
    if (e.n < 28) return;
    const uint32_t version = b16(e.p + 8);              /* QuickTime's have more before the boxes */
    const table in = past(e, version == 1 ? 44 : version == 2 ? 64 : 28);
    table esds = box(in, "esds");
    if (!esds.p) esds = box(box(in, "wave"), "esds");
    const table es = descriptor(past(esds, 4), 3);
    const int flags = es.n > 2 ? es.p[2] : 0;
    const table dec = descriptor(past(es, 3 + (flags & 0x80 ? 2 : 0) + (flags & 0x20 ? 2 : 0)), 4);
    const int kind = dec.n ? dec.p[0] : 0;
    if (!strcmp(t->t.format, ".mp3") || kind == 0x69 || kind == 0x6b) t->t.codec = CODEC_MP3;
    else if (!strcmp(t->t.format, "mp4a") && (kind == 0x40 || (kind >= 0x66 && kind <= 0x68)) &&
             (t->t.config = copy(descriptor(past(dec, 13), 5), &t->t.config_n))) t->t.codec = CODEC_AAC;
}

static void mp4_video(track *t, table e, table tkhd) {
    if (e.n < 78) return;
    const int h264 = !strcmp(t->t.format, "avc1") || !strcmp(t->t.format, "avc3");
    const int h265 = !strcmp(t->t.format, "hvc1") || !strcmp(t->t.format, "hev1");
    t->t.w = (int)b16(e.p + 24);
    t->t.h = (int)b16(e.p + 26);
    if (tkhd.n >= 84 && b16(tkhd.p + tkhd.n - 8) && b16(tkhd.p + tkhd.n - 4)) {
        t->t.w = (int)b16(tkhd.p + tkhd.n - 8);
        t->t.h = (int)b16(tkhd.p + tkhd.n - 4);
        /* from its matrix, how far down x and y lead. Whether they lead left or right as well does not matter: a picture
         * that is stored mirrored is shown so, but upright. */
        const uint8_t *m = tkhd.p + tkhd.n - 44;
        const int32_t x = (int32_t)b32(m + 4), y = (int32_t)b32(m + 16);
        t->t.turn = x > 0 ? 1 : x < 0 ? 3 : y < 0 ? 2 : 0;
        if (t->t.turn & 1) { const int w = t->t.w; t->t.w = t->t.h; t->t.h = w; }
    }
    if (!h264 && !h265) return;
    t->t.codec = h265 ? CODEC_H265 : CODEC_H264;
    video_config(t, box(past(e, 78), h265 ? "hvcC" : "avcC"));
}

/* what the edit list does at the start: a wait before the track, and how much of it is left out */
static double mp4_shift(table trak, uint32_t movie, uint32_t scale) {
    const table elst = box(box(trak, "edts"), "elst");
    const int v1 = elst.n && elst.p[0] == 1;
    const uint32_t size = v1 ? 20 : 12;
    double wait = 0;
    for (uint32_t i = 0; elst.n >= 8 && i < b32(elst.p + 4) && i < (elst.n - 8) / size; i++) {
        const uint8_t *e = elst.p + 8 + i * size;
        const int64_t from = v1 ? (int64_t)b64(e + 8) : (int32_t)b32(e + 4);
        if (from >= 0) return (double)from - wait;
        if (movie) wait += (double)(v1 ? b64(e) : b32(e)) * scale / movie;
    }
    return -wait;
}

/* one sample on in a table of runs: how many samples, and what they have in common */
static void run_step(table runs, uint32_t *run, uint32_t *left) {
    if (*left > 1) { --*left; return; }
    while (*run < runs.n && ++*run < runs.n && !(*left = b32(runs.p + 8 * (size_t)*run))) { }
}

static uint64_t chunk_at(const track *t, uint32_t chunk) {
    return t->wide ? b64(t->stco.p + 8 * (size_t)chunk) : b32(t->stco.p + 4 * (size_t)chunk);
}

static void rewind_track(track *t) {
    memset(&t->c, 0, sizeof t->c);
    if (!t->samples) return;
    t->c.at = chunk_at(t, 0);
    if (!(t->c.stts_left = b32(t->stts.p))) run_step(t->stts, &t->c.stts, &t->c.stts_left);
    if (t->ctts.n && !(t->c.ctts_left = b32(t->ctts.p))) run_step(t->ctts, &t->c.ctts, &t->c.ctts_left);
}

static uint32_t sample_size(const track *t) { return t->fixed ? t->fixed : b32(t->stsz.p + 4 * (size_t)t->c.i); }

/* below zero where a recorder has set its clock back */
static int32_t sample_lasts(const track *t) {
    return t->c.stts < t->stts.n ? (int32_t)b32(t->stts.p + 8 * (size_t)t->c.stts + 4) : 0;
}

static int64_t sample_us(const track *t, int shown) {
    const double late = shown && t->c.ctts < t->ctts.n ? (int32_t)b32(t->ctts.p + 8 * (size_t)t->c.ctts + 4) : 0;
    return scaled((double)t->c.dts + late - t->shift, t->scale);
}

static int sample_key(const track *t) {
    return !t->stss.n || (t->c.stss < t->stss.n && b32(t->stss.p + 4 * (size_t)t->c.stss) == t->c.i + 1);
}

static void sample_step(track *t) {
    cursor *c = &t->c;
    if (t->stss.n && sample_key(t)) c->stss++;
    c->at += sample_size(t);
    c->dts += sample_lasts(t);
    run_step(t->stts, &c->stts, &c->stts_left);
    if (t->ctts.n) run_step(t->ctts, &c->ctts, &c->ctts_left);
    c->i++;
    if (++c->in_chunk < b32(t->stsc.p + 12 * (size_t)c->stsc + 4)) return;
    c->in_chunk = 0;
    if (++c->chunk >= t->stco.n) { c->i = t->samples; return; }
    while (c->stsc + 1 < t->stsc.n && b32(t->stsc.p + 12 * ((size_t)c->stsc + 1)) <= c->chunk + 1) c->stsc++;
    c->at = chunk_at(t, c->chunk);
}

static void mp4_track(film_file *f, table trak, uint32_t movie) {
    const table mdia = box(trak, "mdia"), mdhd = box(mdia, "mdhd"), hdlr = box(mdia, "hdlr"), stbl = box(box(mdia, "minf"), "stbl");
    const table stsd = box(stbl, "stsd"), stsz = box(stbl, "stsz");
    const int v1 = mdhd.n && mdhd.p[0] == 1;
    if (f->n == FILM_TRACKS || mdhd.n < (v1 ? 36 : 24) || hdlr.n < 12 || stsd.n < 24 || stsz.n < 12) return;
    const uint32_t entry = b32(stsd.p + 8), scale = b32(mdhd.p + (v1 ? 20 : 12)), lang = b16(mdhd.p + (v1 ? 32 : 20));
    if (entry < 16 || entry > stsd.n - 8 || !scale) return;
    const table e = { stsd.p + 16, entry - 8 };
    track *t = &f->t[f->n++];
    copy_text(t->t.format, 5, (table){ stsd.p + 12, 4 });
    t->scale = scale;
    for (int i = 0; i < 3; i++) t->t.language[i] = (char)(0x60 + (lang >> (10 - 5 * i) & 31));
    if (!memcmp(hdlr.p + 8, "vide", 4)) {
        t->t.kind = TRACK_VIDEO;
        mp4_video(t, e, box(trak, "tkhd"));
    } else if (!memcmp(hdlr.p + 8, "soun", 4)) {
        t->t.kind = TRACK_SOUND;
        mp4_sound(t, e);
    } else if (!memcmp(hdlr.p + 8, "sbtl", 4) || !memcmp(hdlr.p + 8, "subt", 4) ||
               (!memcmp(hdlr.p + 8, "text", 4) && !strcmp(t->t.format, "tx3g"))) {      /* others of that name have chapters */
        t->t.kind = TRACK_TEXT;
        if (!strcmp(t->t.format, "tx3g")) t->t.codec = CODEC_TX3G;
    }
    t->shift = mp4_shift(trak, movie, scale);
    t->stts = entries(stbl, "stts", 8);
    t->ctts = entries(stbl, "ctts", 8);
    t->stsc = entries(stbl, "stsc", 12);
    t->stss = entries(stbl, "stss", 4);
    t->stco = entries(stbl, "stco", 4);
    if (!t->stco.n) { t->stco = entries(stbl, "co64", 8); t->wide = 1; }
    t->fixed = b32(stsz.p + 4);
    t->stsz = (table){ stsz.p + 12, (stsz.n - 12) / 4 };
    const uint32_t most = t->fixed ? INDEX_MAX : t->stsz.n;
    t->samples = b32(stsz.p + 8) < most ? b32(stsz.p + 8) : most;
    if (!t->stts.n || !t->stsc.n || !t->stco.n) t->samples = 0;
    rewind_track(t);
}

/* the next sample of any track in use, in the order they are decoded in */
static int mp4_next(film_file *f, film_packet *k) {
    for (;;) {
        track *t = NULL;
        int64_t first = 0;
        for (int i = 0; i < f->n; i++) {
            track *u = &f->t[i];
            if (u->c.i >= u->samples || !u->t.codec || (u->t.kind == TRACK_SOUND && i != f->hear)) continue;
            const int64_t us = sample_us(u, 0);
            if (!t || us < first) { t = u; first = us; }
        }
        if (!t) return 0;
        const uint32_t n = sample_size(t);
        const uint64_t at = t->c.at;
        k->track = (int)(t - f->t);
        k->key = sample_key(t);
        k->us = sample_us(t, 1);
        k->lasts = scaled(sample_lasts(t), t->scale);
        sample_step(t);
        if (!n || n > PACKET_MAX) continue;
        if (at > f->size || n > f->size - at) { t->c.i = t->samples; continue; }        /* the file is cut off before it */
        if (!room(&f->buf, &f->buf_n, n) || read_at(f, at, f->buf, n) < 0) return -1;
        k->data = f->buf;
        k->size = n;
        if (t->t.kind != TRACK_VIDEO || video_packet(f, t, f->buf, n, k)) return 1;
    }
}

static const char *mp4_open(film_file *f, int peek) {
    uint8_t h[16];
    uint64_t at = 0, moov = 0, n = 0;
    for (int boxes = 0; !n && boxes < BOXES_MAX && f->size - at >= 8 && read_at(f, at, h, 8) == 0; boxes++) {
        uint64_t size = b32(h);
        unsigned head = 8;
        if (size == 1) {
            if (read_at(f, at + 8, h + 8, 8) < 0) break;
            size = b64(h + 8);
            head = 16;
        }
        if (!size || size > f->size - at) size = f->size - at;
        if (size < head) break;
        if (!memcmp(h + 4, "moov", 4)) { moov = at + head; n = size - head; }
        at += size;
    }
    if (peek && n > 128) n = 128;                       /* its length comes first in it */
    if (!(f->index = load(f, moov, n))) return "This file is not complete. Copy it to the card again.";
    const table in = { f->index, (uint32_t)n }, mvhd = box(in, "mvhd");
    const int v1 = mvhd.n && mvhd.p[0] == 1;
    if (mvhd.n < (v1 ? 32 : 20)) return "This file is damaged.";
    const uint32_t scale = b32(mvhd.p + (v1 ? 20 : 12));
    if (scale) f->length = scaled((double)(v1 ? b64(mvhd.p + 24) : b32(mvhd.p + 16)), scale);
    if (peek) return NULL;
    for (table left = in, trak; (trak = box(left, "trak")).p;) {
        mp4_track(f, trak, scale);
        left = (table){ trak.p + trak.n, (uint32_t)(in.p + in.n - trak.p - trak.n) };
    }
    /* the index has the first piece at most */
    return box(in, "mvex").p ? "This MP4 is stored in pieces. Save it as a normal MP4 first." : NULL;
}

/* ---- Matroska ---------------------------------------------------------------------------------------------- */

enum { SEGMENT = 0x18538067, SEEK_HEAD = 0x114D9B74, INFO = 0x1549A966, TRACKS = 0x1654AE6B, CLUSTER = 0x1F43B675,
       CUES = 0x1C53BB6B, TIMESTAMP = 0xE7, SIMPLE_BLOCK = 0xA3, BLOCK_GROUP = 0xA0, BLOCK = 0xA1 };
#define UNKNOWN UINT64_MAX

/* A number that begins with its own length: as many bytes as zero bits before the first one, plus one. Returns how
 * many, 0 when it is not here. `keep`: with that first bit, as IDs are written. */
static int vint(const uint8_t *p, size_t n, int most, int keep, uint64_t *v) {
    int len = 1;
    if (!n || !*p) return 0;
    while (!(*p & 0x80 >> (len - 1))) len++;
    if (len > most || (size_t)len > n) return 0;
    const int mask = 0x7f >> (len - 1);
    int ones = (*p & mask) == mask;
    *v = keep ? *p : *p & mask;
    for (int i = 1; i < len; i++) {
        *v = *v << 8 | p[i];
        ones &= p[i] == 0xff;
    }
    if (!keep && ones) *v = UNKNOWN;
    return len;
}

/* an element's name and size; returns how many bytes they take */
static int header(const uint8_t *p, size_t n, uint32_t *id, uint64_t *size) {
    uint64_t v = 0;
    const int a = vint(p, n, 4, 1, &v), b = a ? vint(p + a, n - (size_t)a, 8, 0, size) : 0;
    *id = (uint32_t)v;
    return b ? a + b : 0;
}

static int header_at(film_file *f, uint64_t at, uint32_t *id, uint64_t *size) {
    uint8_t b[12];
    const uint64_t left = at < f->size ? f->size - at : 0;
    const size_t n = left < sizeof b ? (size_t)left : sizeof b;
    return n && read_at(f, at, b, n) == 0 ? header(b, n, id, size) : 0;
}

/* the next element inside one that is in memory */
static int child(table *in, uint32_t *id, table *data) {
    uint64_t size;
    const int head = header(in->p, in->n, id, &size);
    if (!head) return 0;
    const uint32_t left = in->n - (uint32_t)head, n = size < left ? (uint32_t)size : left;
    *data = (table){ in->p + head, n };
    *in = (table){ in->p + head + n, left - n };
    return 1;
}

static uint64_t number(table b) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < b.n && i < 8; i++) v = v << 8 | b.p[i];
    return v;
}

static double real(table b) {
    const union { uint32_t i; float f; } s = { b.n == 4 ? b32(b.p) : 0 };
    const union { uint64_t i; double f; } d = { b.n == 8 ? b64(b.p) : 0 };
    return b.n == 4 ? (double)s.f : d.f;
}

static int64_t ticks(const film_file *f, double t) { return scaled(t * (double)f->tick, 1e9); }

static void mkv_info(film_file *f, table in) {
    uint32_t id;
    table d;
    double length = 0;
    while (child(&in, &id, &d)) {
        if (id == 0x2AD7B1 && number(d) - 1 < SECOND * 1000u) f->tick = (int64_t)number(d);
        if (id == 0x4489) length = real(d);
    }
    if (length > 0) f->length = ticks(f, length);
}

/* how a track's packets are packed: without what they all begin with, or by zlib */
static void mkv_packing(track *t, table in) {
    uint32_t id, way, what;
    table one, d, e;
    while (child(&in, &id, &one)) while (id == 0x6240 && child(&one, &way, &d)) {
        uint64_t how = 0;
        table head = { NULL, 0 };
        if (way == 0x5035) t->t.codec = CODEC_OTHER;    /* encrypted */
        if (way != 0x5034) continue;
        while (child(&d, &what, &e)) {
            if (what == 0x4254) how = number(e);
            if (what == 0x4255) head = e;
        }
        if (how == 3 && !t->head && head.n <= HEAD_MAX) t->head = copy(head, &t->head_n);
        else if (how == 0 && t->t.kind == TRACK_TEXT) t->packed = 1;
        else t->t.codec = CODEC_OTHER;
    }
}

static void mkv_track(film_file *f, table in) {
    static const struct { const char *id; int kind, codec; } codecs[] = {
        { "V_MPEG4/ISO/AVC", TRACK_VIDEO, CODEC_H264 }, { "V_MPEGH/ISO/HEVC", TRACK_VIDEO, CODEC_H265 },
        { "A_AAC", TRACK_SOUND, CODEC_AAC }, { "A_MPEG/L3", TRACK_SOUND, CODEC_MP3 },
        { "S_TEXT/UTF8", TRACK_TEXT, CODEC_PLAIN }, { "S_TEXT/ASCII", TRACK_TEXT, CODEC_PLAIN },
        { "S_TEXT/WEBVTT", TRACK_TEXT, CODEC_PLAIN }, { "S_TEXT/ASS", TRACK_TEXT, CODEC_ASS },
        { "S_TEXT/SSA", TRACK_TEXT, CODEC_ASS }, { "S_ASS", TRACK_TEXT, CODEC_ASS }, { "S_SSA", TRACK_TEXT, CODEC_ASS },
    };
    if (f->n == FILM_TRACKS) return;
    track *t = &f->t[f->n++];
    strcpy(t->t.language, "eng");                       /* which it is when the file does not say */
    uint32_t id;
    table d, e, private = { NULL, 0 }, packing = private;
    int newer = 0, shape = 0;
    while (child(&in, &id, &d)) switch (id) {
        case 0xD7: t->number = number(d); break;
        case 0x83: t->t.kind = number(d) == 1 ? TRACK_VIDEO : number(d) == 2 ? TRACK_SOUND : number(d) == 17 ? TRACK_TEXT : TRACK_OTHER; break;
        case 0x86: copy_text(t->t.format, sizeof t->t.format, d); break;
        case 0x63A2: private = d; break;
        case 0x6D80: packing = d; break;
        case 0x536E: copy_text(t->t.name, sizeof t->t.name, d); break;
        case 0x56AA: t->delay = scaled((double)number(d), 1e9); break;
        case 0x23E383: t->each = scaled((double)number(d), 1e9); break;
        case 0x22B59C: if (!newer) copy_text(t->t.language, sizeof t->t.language, d); break;
        case 0x22B59D:                                  /* "id", "pt-BR" */
            newer = 1;
            copy_text(t->t.language, sizeof t->t.language, d);
            t->t.language[strcspn(t->t.language, "-")] = 0;
            break;
        case 0xE0:
            while (child(&d, &id, &e)) {
                const int v = number(e) <= 32768 ? (int)number(e) : 0, shown = id == 0x54B0 || id == 0x54BA;
                if (v && (id == 0x54B0 || (id == 0xB0 && !shape))) t->t.w = v;
                if (v && (id == 0x54BA || (id == 0xBA && !shape))) t->t.h = v;
                shape |= shown;
            }
            break;
        default: break;
    }
    for (size_t i = 0; i < sizeof codecs / sizeof codecs[0]; i++)
        if (!strcmp(t->t.format, codecs[i].id) && t->t.kind == codecs[i].kind) t->t.codec = codecs[i].codec;
    if (t->t.kind != TRACK_VIDEO) t->each = 0;
    if (t->t.kind == TRACK_VIDEO && t->t.codec) video_config(t, private);
    if (t->t.codec == CODEC_AAC && !(t->t.config = copy(private, &t->t.config_n))) t->t.codec = CODEC_OTHER;
    mkv_packing(t, packing);
}

/* the one that is played; before it there may be a cover */
static int first_video(const film_file *f) {
    int i = 0;
    while (i < f->n && (f->t[i].t.kind != TRACK_VIDEO || !f->t[i].t.codec)) i++;
    return i;
}

static void mkv_cues(film_file *f, table in, uint64_t base) {
    const int v = first_video(f);
    uint32_t id;
    table d, e, g, all = in;
    size_t n = 0;
    while (child(&all, &id, &d)) n += id == 0xBB;
    if (!n || f->cue || v == f->n || !(f->cue = calloc(n, sizeof *f->cue))) return;
    while (child(&in, &id, &d)) {
        uint64_t time = 0, at = 0;
        int ours = 0;
        if (id != 0xBB) continue;
        while (child(&d, &id, &e)) {
            if (id == 0xB3) time = number(e);
            if (id != 0xB7 || ours) continue;
            while (child(&e, &id, &g)) {
                if (id == 0xF7) ours = number(g) == f->t[v].number;
                if (id == 0xF1) at = number(g);
            }
        }
        const int64_t us = ticks(f, (double)time);
        if (!ours || at >= f->size - base || (f->cues && us <= f->cue[f->cues - 1].us)) continue;
        f->cue[f->cues].us = us;
        f->cue[f->cues++].at = base + at;
    }
}

/* where a list says the parts are: the cues lie behind the film mostly, all of them may once the file has been edited */
enum { PLACES = 4 };
static void mkv_places(film_file *f, table in, uint64_t base, uint64_t place[PLACES]) {
    static const uint32_t parts[PLACES] = { SEEK_HEAD, INFO, TRACKS, CUES };
    uint32_t id;
    table d, e;
    while (child(&in, &id, &d)) {
        uint64_t what = 0, at = UNKNOWN;
        while (child(&d, &id, &e)) {
            if (id == 0x53AB) what = number(e);
            if (id == 0x53AC) at = number(e);
        }
        for (int i = 0; i < PLACES; i++) if (what == parts[i] && at < f->size - base) place[i] = base + at;
    }
}

static const char *mkv_open(film_file *f, int peek) {
    uint32_t id;
    uint64_t size, at = 0, place[PLACES] = { 0 };
    int head = header_at(f, 0, &id, &size);
    f->mkv = 1;
    f->tick = 1000000;
    if (head && size < f->size) at = (uint64_t)head + size;
    head = header_at(f, at, &id, &size);
    if (!head || id != SEGMENT) return "This file is damaged.";
    const uint64_t base = at + (uint64_t)head;
    at = base;
    for (int late = -1, all = 0; late < PLACES && all < ELEMENTS_MAX; all++) {      /* up to the film itself, then what lies behind it */
        head = header_at(f, at, &id, &size);
        const uint64_t data = at + (uint64_t)head;
        const int end = !head || id == CLUSTER || data > f->size || size > f->size - data;
        if (head && id == CLUSTER && late < 0) f->at = at;
        if (!end && (id == INFO || id == TRACKS || id == CUES || id == SEEK_HEAD)) {
            const uint32_t what = id;
            uint8_t *b = load(f, data, size);
            table in = { b, b ? (uint32_t)size : 0 }, d;
            if (!b && size && (what == INFO || what == TRACKS)) return "This file is damaged.";
            if (what == INFO) mkv_info(f, in);
            if (what == SEEK_HEAD) mkv_places(f, in, base, place);
            if (what == CUES) mkv_cues(f, in, base);
            while (what == TRACKS && child(&in, &id, &d)) if (id == 0xAE) mkv_track(f, d);
            free(b);
            if (peek && what == INFO) return NULL;
        }
        at = data + size;
        if (!end && late < 0) continue;
        const int have[PLACES] = { 0, f->length != 0, f->n, f->cues };
        for (late++; late < PLACES && (!place[late] || have[late]); late++) { }
        if (late < PLACES) at = place[late];
    }
    return f->at ? NULL : "This file is not complete. Copy it to the card again.";
}

/* zlib's one-call function, from the system's own library: some older files have their subtitles packed */
static size_t unpack(uint8_t *to, size_t cap, table in) {
    static int (*fn)(uint8_t *, unsigned long *, const uint8_t *, unsigned long);
    static int looked;
    if (!looked++) {
        void *z = dlopen("libz.so", RTLD_NOW);
        if (!z) z = dlopen("libz.so.1", RTLD_NOW);
        if (!z) z = dlopen("libz.dylib", RTLD_NOW);
        if (z) *(void **)&fn = dlsym(z, "uncompress");
    }
    unsigned long got = cap;
    return fn && fn(to, &got, in.p, in.n) == 0 ? got : 0;
}

/* one packet of this track; 0 when there is nothing in it */
static int mkv_packet(film_file *f, const track *t, table in, film_packet *k) {
    uint8_t *whole = NULL;
    if (t->head_n) {
        if (!(whole = malloc(t->head_n + in.n))) return 0;
        memcpy(whole, t->head, t->head_n);
        memcpy(whole + t->head_n, in.p, in.n);
        in = (table){ whole, (uint32_t)t->head_n + in.n };
    }
    int ok = 1;
    k->data = in.p;
    k->size = in.n;
    if (t->t.kind == TRACK_VIDEO) ok = video_packet(f, t, in.p, in.n, k);
    else if (whole || t->packed) {
        ok = room(&f->out, &f->out_n, in.n > UNPACKED_MAX ? in.n : UNPACKED_MAX) != NULL;
        if (ok) k->size = t->packed ? unpack(f->out, UNPACKED_MAX, in) : in.n;
        if (ok && !t->packed) memcpy(f->out, in.p, in.n);
        k->data = f->out;
    }
    free(whole);
    return ok && k->size;
}

/* the sizes of the packets in a block, `in` after its flags; how many, 0 when they do not add up */
static int laces(film_file *f, int how, table *in) {
    if (!in->n) return 0;
    const uint32_t count = *in->p + 1u;
    *in = (table){ in->p + 1, in->n - 1 };
    if (how == 2) {
        for (uint32_t i = 0; i < count; i++) f->lace_size[i] = in->n / count;
        return in->n % count ? 0 : (int)count;
    }
    uint64_t sum = 0;
    for (uint32_t i = 0; i + 1 < count; i++) {
        int64_t size = 0;
        uint8_t b = 255;
        uint64_t v = 0;
        const int len = how == 3 ? vint(in->p, in->n, 8, 0, &v) : 0;
        if (how == 3) {                                 /* the first as it is, then the differences, around zero */
            if (!len || v == UNKNOWN) return 0;
            size = i ? (int64_t)f->lace_size[i - 1] + (int64_t)v - ((INT64_C(1) << (7 * len - 1)) - 1) : (int64_t)v;
            *in = (table){ in->p + len, in->n - (uint32_t)len };
        }
        for (; how == 1 && b == 255; *in = (table){ in->p + 1, in->n - 1 }) {
            if (!in->n) return 0;
            size += b = *in->p;
        }
        if (size < 0 || (sum += (uint64_t)size) > in->n) return 0;
        f->lace_size[i] = (uint32_t)size;
    }
    if (sum > in->n) return 0;
    f->lace_size[count - 1] = in->n - (uint32_t)sum;
    return (int)count;
}

static int mkv_next(film_file *f, film_packet *k) {
    for (;;) {
        if (f->lace_i < f->laces) {
            const table in = { f->lace, f->lace_size[f->lace_i] };
            if (f->lace_i++) k->us = FILM_GOES_ON;
            f->lace += in.n;
            k->track = f->lace_track;
            k->key = 1;
            k->lasts = 0;
            if (mkv_packet(f, &f->t[f->lace_track], in, k)) return 1;
            continue;
        }
        uint32_t id;
        uint64_t n;
        if (f->at >= f->size) return 0;
        const int head = header_at(f, f->at, &id, &n);
        if (!head) return film_waits() ? -1 : read_at(f, f->at, &n, 1);         /* gone, or no Matroska from here on */
        const uint64_t data = f->at + (uint64_t)head;
        f->at = data;
        if (id == SEGMENT || id == CLUSTER) continue;   /* what is in them comes next */
        if (data > f->size || n > f->size - data) return 0;     /* cut off here */
        f->at += n;
        if (id == TIMESTAMP && n <= 8) {
            uint8_t b[8];
            if (read_at(f, data, b, (size_t)n) < 0) return -1;
            f->cluster = (int64_t)(number((table){ b, (uint32_t)n }) & INT64_MAX);
        }
        if ((id != SIMPLE_BLOCK && id != BLOCK_GROUP) || !n || n > PACKET_MAX) continue;
        if (!room(&f->buf, &f->buf_n, (size_t)n) || read_at(f, data, f->buf, (size_t)n) < 0) return -1;
        table b = { f->buf, (uint32_t)n }, in = b, d;
        double lasts = 0;
        int key = 1, i = 0;
        if (id == BLOCK_GROUP) {
            uint32_t part;
            for (b.n = 0; child(&in, &part, &d);) {
                if (part == BLOCK) b = d;
                if (part == 0x9B) lasts = (double)number(d);
                if (part == 0xFB) key = 0;              /* it refers to another */
            }
        }
        uint64_t which = 0;
        const int len = vint(b.p, b.n, 8, 0, &which);
        if (!len || b.n < (uint32_t)len + 3) continue;
        const uint8_t *p = b.p + len;
        while (i < f->n && f->t[i].number != which) i++;
        if (i == f->n || !f->t[i].t.codec || (f->t[i].t.kind == TRACK_SOUND && i != f->hear)) continue;
        if (id == SIMPLE_BLOCK) key = p[2] >> 7;
        k->us = ticks(f, (double)f->cluster + (int16_t)b16(p)) - f->t[i].delay;
        if (f->t[i].t.kind == TRACK_VIDEO && f->from != FILM_GOES_ON) {
            if (!key || k->us < f->from) continue;
            f->from = FILM_GOES_ON;
        }
        k->track = f->lace_track = i;
        k->key = key;
        k->lasts = lasts > 0 ? ticks(f, lasts) : f->t[i].each;
        in = (table){ p + 3, b.n - (uint32_t)len - 3 };
        if (p[2] & 6) {
            f->laces = laces(f, p[2] >> 1 & 3, &in);
            f->lace_i = 0;
            f->lace = in.p;
        } else if (mkv_packet(f, &f->t[i], in, k)) return 1;
    }
}

/* ---- both ---------------------------------------------------------------------------------------------------- */

static film_file *open_file(const char *path, int peek, const char **why) {
    static const char *const first[] = { "ftyp", "moov", "mdat", "wide", "free", "skip" };
    film_file *f = calloc(1, sizeof *f);
    struct stat st;
    uint8_t h[12];
    const int near = !far || strncmp(path, TG_MUSIC_PHONE "/", sizeof TG_MUSIC_PHONE);
    const char *const nothing = near ? "This file cannot be read. Is the card or drive in?" : "Your phone did not send the film. Choose it there once more.";
    *why = nothing;
    if (!f) return NULL;
    f->hear = -1;
    f->from = FILM_GOES_ON;
    f->fd = near ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (!near) f->size = far->size;
    else if (f->fd >= 0 && fstat(f->fd, &st) == 0) f->size = (uint64_t)st.st_size;
    if (f->size && read_at(f, 0, h, f->size < sizeof h ? (size_t)f->size : sizeof h) == 0) {
        *why = "This is no MP4 or MKV film.";
        if (f->size > sizeof h && b32(h) == 0x1A45DFA3) *why = mkv_open(f, peek);
        for (size_t i = 0; f->size > sizeof h && i < sizeof first / sizeof first[0]; i++)
            if (!memcmp(h + 4, first[i], 4)) *why = mp4_open(f, peek);
    }
    if (!near && film_waits()) *why = nothing;          /* whatever it looks like without the rest */
    if (!*why) return f;
    film_close(f);
    return NULL;
}

film_file *film_open(const char *path, const char **why) {
    film_file *f = open_file(path, 0, why);
    for (int i = f ? f->n - 1 : -1; i >= 0; i--) {
        if (!strcmp(f->t[i].t.language, "und")) f->t[i].t.language[0] = 0;
        f->shown[i] = f->t[i].t;
        if (f->t[i].t.kind == TRACK_SOUND && f->t[i].t.codec) f->hear = i;
    }
    return f;
}

int64_t film_peek(const char *path) {
    const char *why;
    film_file *f = open_file(path, 1, &why);
    const int64_t us = f ? f->length : 0;
    if (f) film_close(f);
    return us;
}

void film_close(film_file *f) {
    if (f->fd >= 0) close(f->fd);
    for (int i = 0; i < f->n; i++) {
        free(f->t[i].t.config);
        free(f->t[i].sets);
        free(f->t[i].head);
    }
    free(f->index);
    free(f->buf);
    free(f->out);
    free(f->cue);
    free(f);
}

int film_tracks(const film_file *f, const film_track **t) {
    *t = f->shown;
    return f->n;
}

int64_t film_length(const film_file *f) { return f->length; }
void film_hear(film_file *f, int track) { f->hear = track; }
int film_next(film_file *f, film_packet *p) { return f->mkv ? mkv_next(f, p) : mp4_next(f, p); }

int64_t film_seek(film_file *f, int64_t us, int on) {
    if (f->mkv) {
        int i = 0;
        if (!f->cues) return -1;
        while (i + 1 < f->cues && (on ? f->cue[i].us < us : f->cue[i + 1].us <= us)) i++;
        f->at = f->cue[i].at;
        f->laces = f->lace_i = 0;
        return f->from = f->cue[i].us;
    }
    const int v = first_video(f);
    track *t = &f->t[v];
    cursor best = { 0 };
    int64_t at = -1;
    if (v == f->n) return -1;
    /* a run through the index: some milliseconds for two hours */
    for (rewind_track(t); t->c.i < t->samples; sample_step(t)) {
        if (!sample_key(t)) continue;
        const int64_t is = sample_us(t, 1);
        if (at >= 0 && !on && is > us) break;
        best = t->c;
        at = is > 0 ? is : 0;
        if (on && is >= us) break;
    }
    t->c = best;
    for (int i = 0; i < f->n; i++) {
        track *u = &f->t[i];
        if (i == v || !u->t.codec) continue;
        rewind_track(u);
        cursor last = u->c;                             /* the one that lasts into it */
        for (; u->c.i < u->samples && sample_us(u, 1) <= at; sample_step(u)) last = u->c;
        u->c = last;
    }
    return at;
}

void film_shape(film_file *f, float *bar, int n) {
    double sum[256] = { 0 }, most = 0;
    const int v = first_video(f);
    const double part = f->length > 0 ? (double)n / (double)f->length : 0;
    if (n > 256) return;
    for (int i = 0; i + 1 < f->cues; i++) {
        const double from = (double)f->cue[i].us * part, to = (double)f->cue[i + 1].us * part;
        const double rate = f->cue[i + 1].at > f->cue[i].at ? (double)(f->cue[i + 1].at - f->cue[i].at) / (to - from) : 0;
        for (int k = from > 0 ? (int)fmin(from, n) : 0; k < n && k < to; k++) sum[k] += rate * (fmin(to, k + 1) - fmax(from, k));
    }
    if (!f->mkv && v < f->n) {
        track *t = &f->t[v];
        const cursor was = t->c;
        for (rewind_track(t); t->c.i < t->samples; sample_step(t)) {
            const double k = (double)sample_us(t, 1) * part;
            if (k >= 0 && k < n) sum[(int)k] += sample_size(t);
        }
        t->c = was;
    }
    for (int i = 0; i < n; i++) most = fmax(most, sum[i]);
    for (int i = 0; i < n; i++) bar[i] = most > 0 ? (float)sqrt(sum[i] / most) : 0;
}
