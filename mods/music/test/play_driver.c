// SPDX-License-Identifier: AGPL-3.0-or-later
/* play_driver <film> <from ms> <step>...   A film through the real player, on headphones that take sound at its own pace
 * and a decoder that hands back the times it was given.
 * Steps: run=<ms> (what came on the screen: how many pictures, the first and the last, the worst they were off, how many
 * did not follow the one before, and the longest that one stood), look, play, pause, jump=<ms>, scan=<ms>, back=<ms> (scans on and back), found (until
 * a jump has led somewhere), upto=<ms> (until the film is there), rest=<ms> (nobody looks), bt=<0|1>, delay=<ms>, sub=<track>, file=<path>, text, ahead (how much sound is
 * read, how often the decoder got the key picture again to give out what it holds), rate (the sound's), lasts (how long
 * the last loud part of it was), loses=<ms> (the decoder never gives that picture out), silent (nor any from now on).
 * $TG_FILM_SLOW: microseconds the card takes for each packet. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "../src/film_decoder.h"
#include "../src/film_file.h"

static int slow_next(film_file *f, film_packet *p) {
    const char *us = getenv("TG_FILM_SLOW");
    if (us) usleep((useconds_t)atoi(us));
    return film_next(f, p);
}

static int64_t time_of(int64_t tag);
static _Atomic int64_t loses = -1;
static atomic_int silent;
static int faulty_feed(const uint8_t *p, size_t n, int64_t tag) { return silent ? 0 : time_of(tag) == loses ? 1 : decoder_feed(p, n, tag); }
#define film_next slow_next
#define decoder_feed faulty_feed
#define PATIENCE 1500
#include "../src/film_play.c"
#include "../src/player.h"
#include "headphones.h"

static film_link film;
static play_view view;

static void run(int ms) {
    const int64_t from = tgc_mono_ms();
    int64_t clicked = click;
    int64_t first = -1, last = -1, worst = 0, shown = 0, stood = 0;
    int n = 0, odd = 0;
    while (tgc_mono_ms() < from + ms && !view.over && !view.trouble) {
        const int64_t before = tgc_mono_ms(), at = view.at;
        play_turn(&view);
        if (view.fresh) {
            const int64_t is = time_of(c.shown.tag);
            const int64_t off = view.due ? llabs(is - view.at) / 1000 : 0;
            if (n++ && is <= last) odd++;
            if (first < 0) first = is;
            last = is;
            if (off > worst) worst = off;
            if (shown && before - shown > stood) stood = before - shown;
            shown = before;
        }
        if (view.at < at && !view.searching) odd++;
        if (click != clicked && before >= click) {
            clicked = click;
            printf("a click is heard at %lld\n", (long long)(view.at / 1000 + click - before));
        }
        usleep((useconds_t)view.rest * 1000);
    }
    printf("%d pictures, %lld to %lld, off by %lld, %d odd, stood %lld\n", n, (long long)first / 1000, (long long)last / 1000, (long long)worst, odd,
           (long long)stood);
}

int main(int argc, char **argv) {
    const char *why = "", *folder = "/nowhere";
    if (argc < 3) return 2;
    if (play_open(argv[1], atoll(argv[2]) * 1000, &film, &why) < 0) { puts(why); return 0; }
    player_start(&folder, 1, 50);
    player_film(&film);
    for (int i = 3; i < argc; i++) {
        const char *k = argv[i], *eq = strchr(k, '='), *x = eq ? eq + 1 : "";
        const int len = (int)(eq ? eq - k : (long)strlen(k));
#define STEP(name) (len == sizeof name - 1 && !memcmp(k, name, sizeof name - 1))
        if (STEP("run")) run(atoi(x));
        else if (STEP("play")) film.state = FILM_PLAYING;
        else if (STEP("pause")) film.state = FILM_PAUSED;
        else if (STEP("jump")) play_jump(atoll(x) * 1000);
        else if (STEP("scan")) play_scan(atoll(x) * 1000, 1);
        else if (STEP("back")) play_scan(atoll(x) * 1000, -1);
        else if (STEP("bt")) phase = atoi(x) ? BT_CONNECTED : BT_OFF;
        else if (STEP("delay")) play_delay(atoi(x));
        else if (STEP("sub")) play_subtitles(atoi(x), NULL);
        else if (STEP("ahead")) printf("%zu MB, %d again\n", w.sound.bytes >> 20, w.pushes);
        else if (STEP("rate")) printf("%d Hz\n", film.rate);
        else if (STEP("lasts")) printf("%lld ms\n", (long long)(loud - click));
        else if (STEP("loses")) loses = atoll(x) * 1000;
        else if (STEP("silent")) silent = 1;
        else if (STEP("file")) printf("%d\n", play_subtitles(-1, x));
        else if (STEP("found")) for (int k = 0; k < 2000 && (!k || view.searching); k++) { play_turn(&view); usleep(1000); }
        else if (STEP("upto")) for (int k = 0; k < 9000 && view.at < atoll(x) * 1000; k++) { play_turn(&view); usleep(1000); }
        else if (STEP("rest")) usleep((useconds_t)atoi(x) * 1000);
        else if (STEP("text")) {
            char t[SUBTITLE_TEXT];
            play_text(t);
            for (char *p = t; *p; p++) if (*p == '\n') *p = '|';
            puts(t);
        } else if (STEP("look")) {
            play_turn(&view);
            printf("at %lld of %lld, picture %lld%s%s%s\n", (long long)view.at / 1000, (long long)view.length / 1000,
                   c.has_shown ? (long long)time_of(c.shown.tag) / 1000 : -1, view.searching ? ", searching" : "", view.over ? ", over" : "",
                   view.trouble ? view.trouble : "");
        } else return 2;
    }
    player_film(NULL);
    player_stop();
    fflush(stdout);
    _exit(0);
}
