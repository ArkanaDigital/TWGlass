// SPDX-License-Identifier: AGPL-3.0-or-later
/* The songs on the card, and the one being played: MP3 in, 16-bit stereo at the output's rate out. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mp3dec.h"
#include "plain.h"
#include "song.h"
#include "tg_music_contract.h"

/* the decoder looks this far ahead to tell a frame from a chance match (minimp3's advice) */
#define AHEAD 16384
#define BLOCK (4 * AHEAD)
#define FOLDERS_DEEP 4
/* the rate conversion: a sinc of TAPS input frames at PHASES places between two of them */
#define TAPS 16
#define PHASES 512

struct song {
    int (*more)(void *user, int16_t *pcm, int *hz);     /* no file but this */
    void *user;
    char path[512], title[SONG_TEXT], artist[SONG_TEXT];
    off_t pos, end;                 /* the next byte to read, the file's size */
    uint8_t buf[BLOCK];
    size_t at, have;
    ma_dr_mp3dec dec;
    int16_t pcm[MA_DR_MP3_MAX_SAMPLES_PER_FRAME];
    int pcm_at, pcm_n, hz, rate, tap_hz, tap_rate;
    float tap[PHASES][TAPS], hist[2][TAPS];
    double t;                       /* where between the middle two frames of hist the next output frame lies */
    double length, played;
};

/* ---- the list -------------------------------------------------------------------------------- */

/* "2 - b" before "10 - a", whatever the case */
static int natural(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            char *ea, *eb;
            const unsigned long long x = strtoull(a, &ea, 10), y = strtoull(b, &eb, 10);
            if (x != y) return x < y ? -1 : 1;
            a = ea - 1;
            b = eb - 1;
            continue;
        }
        const int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d) return d;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int by_name(const void *a, const void *b) { return natural(*(char *const *)a, *(char *const *)b); }

static void scan(songs_t *s, const char *dir, int deep, const char *endings) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; s->n < TG_MUSIC_SONGS_MAX && (e = readdir(d));) {
        /* "._name.mp3" is what macOS leaves beside a file on a card, not a song */
        if (e->d_name[0] == '.') continue;
        char p[512], ending[8] = "";
        struct stat st;
        if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p || stat(p, &st) < 0) continue;
        const char *dot = strrchr(e->d_name, '.');
        if (dot && strlen(dot) < sizeof ending - 1) snprintf(ending, sizeof ending, "%s ", dot);
        if (S_ISDIR(st.st_mode)) {
            if (deep) scan(s, p, deep - 1, endings);
        } else if (S_ISREG(st.st_mode) && ending[0] && strcasestr(endings, ending)) {
            if ((s->path[s->n] = strdup(p))) s->n++;
        }
    }
    closedir(d);
}

void songs_free(songs_t *s) {
    while (s->n) free(s->path[--s->n]);
}

int songs_scan(songs_t *s, const char *const *folders, int n, const char *endings) {
    songs_free(s);
    for (int i = 0; i < n; i++) scan(s, folders[i], FOLDERS_DEEP, endings);
    qsort(s->path, (size_t)s->n, sizeof *s->path, by_name);
    return s->n;
}

void song_name(const char *path, char *out, size_t n) {
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path, *dot = strrchr(name, '.');
    plain_utf8(out, n, name, dot ? (size_t)(dot - name) : strlen(name));
    if (!out[0]) snprintf(out, n, "No Latin name");
}

/* ---- the tag --------------------------------------------------------------------------------- */

/* A text frame. With a letter the font has no likeness for it stays empty, and the file's name is shown. */
static void tag_text(const uint8_t *b, size_t n, char *out, size_t cap) {
    if (b[0] == 3) {                /* UTF-8; 0 is Latin-1, 1 and 2 are UTF-16 */
        if (plain_utf8(out, cap, (const char *)b + 1, n - 1)) out[0] = 0;
        return;
    }
    const size_t wide = b[0] == 1 || b[0] == 2;
    size_t i = 1, k = 0;
    int big = b[0] == 2, lost = 0;
    if (wide && n >= 3 && ((b[1] == 0xff && b[2] == 0xfe) || (b[1] == 0xfe && b[2] == 0xff))) {
        big = b[1] == 0xfe;
        i = 3;
    }
    for (; i + wide < n; i += 1 + wide) {
        const unsigned c = !wide ? b[i] : big ? (unsigned)b[i] << 8 | b[i + 1] : (unsigned)b[i + 1] << 8 | b[i];
        if (!c) break;
        lost += plain_put(out, &k, cap, c);
    }
    plain_end(out, lost ? 0 : k);
}

static uint32_t be(const uint8_t *b, int n, int shift) {
    uint32_t v = 0;
    while (n--) v = v << shift | *b++;
    return v;
}

/* ID3v2: title and artist, and where the sound begins. Frame by frame, so a large cover is stepped over unread. */
static off_t tag_read(int fd, song_t *s) {
    uint8_t h[10], text[512];
    if (pread(fd, h, 10, 0) != 10 || memcmp(h, "ID3", 3)) return 0;
    const int old = h[3] == 2, v4 = h[3] == 4, idn = old ? 3 : 4, head = old ? 6 : 10;
    const off_t end = 10 + (off_t)be(h + 6, 4, 7);
    off_t p = 10;
    if (!old && h[5] & 0x40 && pread(fd, h, 4, 10) == 4)        /* an extended header first */
        p += v4 ? (off_t)be(h, 4, 7) : 4 + (off_t)be(h, 4, 8);
    while (p + head < end && pread(fd, text, (size_t)head, p) == head && text[0]) {
        const off_t size = old ? be(text + 3, 3, 8) : be(text + 4, 4, v4 ? 7 : 8);
        char *to = !memcmp(text, old ? "TT2" : "TIT2", (size_t)idn) ? s->title
                 : !memcmp(text, old ? "TP1" : "TPE1", (size_t)idn) ? s->artist : NULL;
        p += head;
        if (to) {
            const ssize_t got = pread(fd, text, size < (off_t)sizeof text ? (size_t)size : sizeof text, p);
            if (got > 1) tag_text(text, (size_t)got, to, SONG_TEXT);
        }
        p += size;
    }
    return end;
}

/* ---- decoding -------------------------------------------------------------------------------- */

/* The file is opened for each block only: DJI unmounts the card to format it or to share it over USB. */
static int fill(song_t *s) {
    if (s->have - s->at >= AHEAD || s->pos >= s->end) return 0;
    memmove(s->buf, s->buf + s->at, s->have - s->at);
    s->have -= s->at;
    s->at = 0;
    const int fd = open(s->path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = pread(fd, s->buf + s->have, sizeof s->buf - s->have, s->pos);
    close(fd);
    if (n < 0) return -1;
    if (n == 0) s->end = s->pos;
    s->pos += n;
    s->have += (size_t)n;
    return 0;
}

/* the next decoded frame into s->pcm; 0 at the end, or when the file is gone */
static int decode(song_t *s) {
    if (s->more) {
        s->pcm_at = 0;
        return (s->pcm_n = s->more(s->user, s->pcm, &s->hz)) > 0;
    }
    for (;;) {
        if (fill(s) < 0) return 0;
        ma_dr_mp3dec_frame_info info;
        const uint8_t *frame = s->buf + s->at;
        const int n = ma_dr_mp3dec_decode_frame(&s->dec, frame, (int)(s->have - s->at), s->pcm, &info);
        if (!info.frame_bytes) {
            if (s->pos >= s->end) return 0;
            s->at = s->have;        /* a block without a single frame: not sound */
            continue;
        }
        s->at += (size_t)info.frame_bytes;
        if (!n) continue;
        if (!s->length) {           /* a first frame of "Xing" or "Info" counts the frames; else the bit rate tells */
            for (int i = 4; i < 40 && i + 12 <= info.frame_bytes; i++)
                if ((!memcmp(frame + i, "Xing", 4) || !memcmp(frame + i, "Info", 4)) && frame[i + 7] & 1)
                    s->length = (double)be(frame + i + 8, 4, 8) * n / info.hz;
            if (!s->length && info.bitrate_kbps)
                s->length = (double)(s->end - s->pos + (off_t)(s->have - s->at) + info.frame_bytes) * 8 / (info.bitrate_kbps * 1000.0);
        }
        s->hz = info.hz;
        s->pcm_n = n;
        s->pcm_at = 0;
        if (info.channels == 1)
            for (int i = n - 1; i >= 0; i--) s->pcm[2 * i] = s->pcm[2 * i + 1] = s->pcm[i];
        return 1;
    }
}

song_t *song_open(const char *path, int rate) {
    song_t *s = calloc(1, sizeof *s);
    struct stat st;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (!s || fd < 0 || fstat(fd, &st) < 0 || snprintf(s->path, sizeof s->path, "%s", path) >= (int)sizeof s->path) {
        if (fd >= 0) close(fd);
        free(s);
        return NULL;
    }
    s->end = st.st_size;
    s->pos = tag_read(fd, s);
    close(fd);
    if (!s->title[0]) {
        song_name(path, s->title, sizeof s->title);
        s->artist[0] = 0;
    }
    s->rate = rate;
    ma_dr_mp3dec_init(&s->dec);
    if (!decode(s)) { free(s); return NULL; }
    return s;
}

song_t *song_from(int (*more)(void *user, int16_t *pcm, int *hz), void *user, int rate) {
    song_t *s = calloc(1, sizeof *s);
    if (s) {
        s->more = more;
        s->user = user;
        s->hz = s->rate = rate;
    }
    return s;
}

void song_close(song_t *s) { free(s); }
void song_rate(song_t *s, int rate) { s->rate = rate; }
const char *song_title(const song_t *s) { return s->title; }
const char *song_artist(const song_t *s) { return s->artist; }
double song_length(const song_t *s) { return s->length > s->played ? s->length : s->played; }
double song_position(const song_t *s) { return s->played; }

/* A Hann-windowed sinc, cut at the lower of the two rates. At equal rates t stays 0 and the frames pass unchanged. */
static void taps(song_t *s) {
    if (s->tap_hz == s->hz && s->tap_rate == s->rate) return;
    s->tap_hz = s->hz;
    s->tap_rate = s->rate;
    const double cut = s->rate < s->hz ? (double)s->rate / s->hz : 1;
    for (int p = 0; p < PHASES; p++)
        for (int i = 0; i < TAPS; i++) {
            const double x = i - (TAPS / 2 - 1) - (double)p / PHASES;
            s->tap[p][i] = (float)((x != 0 ? sin(M_PI * x * cut) / (M_PI * x) : cut) * (0.5 + 0.5 * cos(2 * M_PI * x / TAPS)));
        }
}

static int16_t clip(float v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v)); }

int song_read(song_t *s, int16_t *out, int frames) {
    int k = 0;
    while (k < frames) {
        taps(s);
        for (; s->t < 1 && k < frames; k++) {
            const float *w = s->tap[(int)(s->t * PHASES)];
            float l = 0, r = 0;
            for (int i = 0; i < TAPS; i++) { l += w[i] * s->hist[0][i]; r += w[i] * s->hist[1][i]; }
            out[2 * k] = clip(l);
            out[2 * k + 1] = clip(r);
            s->t += (double)s->hz / s->rate;
        }
        if (s->t < 1) break;
        if (s->pcm_at == s->pcm_n && !decode(s)) break;
        for (int c = 0; c < 2; c++) {
            memmove(s->hist[c], s->hist[c] + 1, sizeof s->hist[c] - sizeof s->hist[c][0]);
            s->hist[c][TAPS - 1] = s->pcm[2 * s->pcm_at + c];
        }
        s->pcm_at++;
        s->t -= 1;
    }
    s->played += (double)k / s->rate;
    return k;
}
