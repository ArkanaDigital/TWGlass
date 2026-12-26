// SPDX-License-Identifier: AGPL-3.0-or-later
/* packets <file>            what is in it, and every packet: track, key, time, how long, size, a sum over its bytes
 * size <file>               its pictures' size as their own settings have it, or why they cannot be shown
 * raw <file> <track> <out>  the packets of one track, one after the other
 * sound <file> <out>        its sound as 16-bit stereo; its rate and length
 * seek <file> <ms> <on>     where a jump lands, and the first packet of each track from there
 * shape <file> <bars>       its data rate
 * peek <file>...            lengths alone
 * text <file> <ms>...       its subtitles at these times: of an .srt, or of a film's first text track
 * beside <film>             the subtitle files that belong to it
 * fit <w> <h> <shape w> <shape h> <how> <turn>   a picture that grows lighter evenly, laid on the panel from the way it is
 *                           stored: where it lies there and whether it is true to that, but for its outermost lines
 * harm <file> <seed> <n>    n times a copy with some bytes changed or cut off: nothing may break */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/film_decoder.h"
#include "../src/film_file.h"
#include "../src/film_picture.h"
#include "../src/film_sound.h"
#include "../src/subtitles.h"

static uint32_t sum(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

static void show(const film_packet *p) {
    printf("%d %d %lld %lld %zu %08x\n", p->track, p->key, p->us == FILM_GOES_ON ? -1LL : (long long)p->us, (long long)p->lasts, p->size,
           sum(p->data, p->size));
}

static int harm(const char *path, unsigned seed, int times) {
    FILE *f = fopen(path, "rb");
    if (!f) return 1;
    static uint8_t was[1 << 20], is[1 << 20];
    const size_t n = fread(was, 1, sizeof was, f);
    char copy[] = "/tmp/film-harm-XXXXXX";
    fclose(f);
    if (mkstemp(copy) < 0) return 1;
    srand(seed);
    for (int i = 0; i < times; i++) {
        memcpy(is, was, n);
        size_t left = rand() % 8 ? n : (size_t)rand() % n;
        for (int k = rand() % 12; k >= 0; k--) {
            /* mostly where the index is: at the start or the end */
            const size_t at = rand() % 3 ? (size_t)rand() % (n < 6000 ? n : 6000) : (size_t)rand() % n;
            is[rand() % 2 ? at : n - 1 - at] = rand() % 3 ? (uint8_t)rand() : rand() % 2 ? 0xff : 0;
        }
        if (!(f = fopen(copy, "wb"))) return 1;
        fwrite(is, 1, left, f);
        fclose(f);
        const char *why;
        film_file *film = film_open(copy, &why);
        if (!film) { if (!why || !*why) return 1; continue; }
        film_packet p;
        float bar[64];
        uint32_t all = 0;
        film_shape(film, bar, 64);
        for (int turn = 0; turn < 3; turn++) {
            for (int k = 0; k < 5000 && film_next(film, &p) > 0; k++) all += sum(p.data, p.size);
            film_seek(film, rand() % 2000000, turn & 1);
        }
        film_close(film);
        if (all == 1) puts("");
    }
    remove(copy);
    puts("whole");
    return 0;
}

static double lighter(double x, double y) { return 24 + 110 * x + 90 * y; }     /* 0..1 across and down */

static int fit(int w, int h, double shape, int how, int turn) {
    const int lies = turn & 1, stored_w = lies ? h : w, stored_h = lies ? w : h, stride = (stored_w + 255) & ~255;
    const double panel = (double)PANEL_W / PANEL_H, wide = how == FILM_WIDE && shape > panel ? panel / shape : 1,
                 high = how == FILM_WIDE && shape < panel ? shape / panel : 1;      /* the part of it that is seen */
    static uint8_t out[PANEL_H * 3 / 2][PANEL_W];
    uint8_t *in = malloc((size_t)stride * (size_t)stored_h * 3 / 2);
    double off = 0;
    int left = PANEL_W, right = 0, top = PANEL_H, foot = 0;
    for (int c = 0; c < 2; c++)
        for (int y = 0; y < stored_h >> c; y++)
            for (int x = 0; x < stored_w; x++) {
                const double u = ((x >> c) + .5) / (stored_w >> c), v = (y + .5) / (stored_h >> c);
                const double to_right[4] = { u, 1 - v, 1 - u, v }, down[4] = { v, u, 1 - v, 1 - u };
                in[(c * stored_h + y) * stride + x] = (uint8_t)(lighter(to_right[turn], down[turn]) + .5);
            }
    const film_picture p = { in, in + (size_t)stride * (size_t)stored_h, stored_w, stored_h, stride, turn };
    for (int y = 0; y < PANEL_H; y += 8) film_picture_rows(&p, y, 8, out[y], out[PANEL_H + y / 2], PANEL_W);
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++) {
            if (out[y][x] == 16) continue;
            if (x < left) left = x;
            if (x >= right) right = x + 1;
            if (y < top) top = y;
            foot = y + 1;
        }
    const int beside = 2 * PANEL_W / w + 2, above = 2 * PANEL_H / h + 2;            /* there its last pixel goes on */
    for (int c = 0; c < 2; c++)
        for (int y = (top >> c) + above; y < (foot >> c) - above; y++)
            for (int x = left + 2 * beside; x < right - 2 * beside; x++) {
                const double u = ((x >> c) - (left >> c) + .5) / ((right - left) >> c), v = (y - (top >> c) + .5) / ((foot - top) >> c);
                off = fmax(off, fabs(out[c * PANEL_H + y][x] - lighter(.5 + (u - .5) * wide, .5 + (v - .5) * high)));
            }
    printf("%d %d %d %d %s\n", left, top, right - left, foot - top, off < 1.6 ? "true" : "off");
    free(in);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "harm")) return harm(argv[2], (unsigned)atoi(argv[3]), atoi(argv[4]));
    if (!strcmp(argv[1], "peek")) {
        for (int i = 2; i < argc; i++) printf("%lld\n", (long long)film_peek(argv[i]));
        return 0;
    }
    if (!strcmp(argv[1], "fit")) {
        film_picture_fit(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), atoi(argv[5]), atoi(argv[6]));
        return fit(atoi(argv[2]), atoi(argv[3]), atof(argv[4]) / atof(argv[5]), atoi(argv[6]), atoi(argv[7]));
    }
    if (!strcmp(argv[1], "beside")) {
        subtitle_file list[SUBTITLE_FILES];
        const int n = subtitles_beside(argv[2], list, SUBTITLE_FILES);
        for (int i = 0; i < n; i++) printf("%s|%s\n", list[i].name, strrchr(list[i].path, '/') + 1);
        return 0;
    }
    const char *why;
    film_file *f = film_open(argv[2], &why);
    const film_track *t;
    film_packet p;
    int r;
    if (!strcmp(argv[1], "text")) {
        subtitles *s = subtitles_read(f ? NULL : argv[2]);
        if (!s) { puts("none"); return 0; }
        for (int first = f ? film_tracks(f, &t) : 0; f && film_next(f, &p) > 0;)
            if (t[p.track].kind == TRACK_TEXT && p.track <= first) subtitles_add(s, t[first = p.track].codec, &p);
        if (subtitles_foreign(s)) puts("foreign");
        for (int i = 3; i < argc; i++) printf("%s|\n", subtitles_at(s, atoll(argv[i]) * 1000));
        subtitles_free(s);
        if (f) film_close(f);
        return 0;
    }
    if (!f) { puts(why); return 0; }
    const int n = film_tracks(f, &t);
    if (!strcmp(argv[1], "packets")) {
        printf("%lld us\n", (long long)film_length(f));
        for (int i = 0; i < n; i++)
            printf("track %d kind %d codec %d %s '%s' '%s' %dx%d config %zu\n", i, t[i].kind, t[i].codec, t[i].format, t[i].language, t[i].name,
                   t[i].w, t[i].h, t[i].config_n);
        while ((r = film_next(f, &p)) > 0) show(&p);
        printf("end %d\n", r);
    } else if (!strcmp(argv[1], "raw")) {
        FILE *out = fopen(argv[4], "wb");
        while (film_next(f, &p) > 0) if (p.track == atoi(argv[3])) fwrite(p.data, 1, p.size, out);
        fclose(out);
    } else if (!strcmp(argv[1], "size")) {
        const char *none = "no settings";
        int w = 0, h = 0, got = 0, more;
        while ((more = film_next(f, &p)) > 0 && t[p.track].kind != TRACK_VIDEO) { }
        if (more > 0) got = film_size(t[p.track].codec, p.data, p.size, &w, &h, &none);
        if (got > 0) printf("%dx%d of %dx%d turned %d\n", w, h, t[p.track].w, t[p.track].h, t[p.track].turn);
        else puts(none);
    } else if (!strcmp(argv[1], "sound")) {
        FILE *out = fopen(argv[3], "wb");
        int64_t frames = 0, first = 0;
        int rate = 0, heard = 0;
        for (heard = 0; heard < n && (t[heard].kind != TRACK_SOUND || !t[heard].codec); heard++) { }
        if (heard == n || film_sound_open(&t[heard]) < 0) puts("silent");
        else while (film_next(f, &p) > 0) {
            const int16_t *pcm;
            if (p.track != heard) continue;
            const int k = film_sound_decode(p.data, p.size, &pcm, &rate);
            if (!frames) first = p.us;
            fwrite(pcm, 4, (size_t)k, out);
            frames += k;
        }
        printf("%d Hz, %lld frames from %lld us\n", rate, (long long)frames, (long long)first);
        film_sound_close();
        fclose(out);
    } else if (!strcmp(argv[1], "seek")) {
        int seen = 0;
        printf("%lld\n", (long long)film_seek(f, atoll(argv[3]) * 1000, atoi(argv[4])));
        while (film_next(f, &p) > 0) if (!(seen & 1 << p.track)) { seen |= 1 << p.track; show(&p); }
    } else if (!strcmp(argv[1], "shape")) {
        float bar[256];
        film_shape(f, bar, atoi(argv[3]));
        for (int i = 0; i < atoi(argv[3]); i++) printf("%.2f ", (double)bar[i]);
        puts("");
    }
    film_close(f);
    return 0;
}
