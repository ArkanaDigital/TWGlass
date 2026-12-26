// SPDX-License-Identifier: AGPL-3.0-or-later
/* player_driver <folder> <volume> <step>...   The player on headphones that take sound twenty times faster.
 * Steps: scan=<shuffle>, gone, back (the folder), play, pause, next, previous, pick=<n>, volume=<n>, usb=<0|1>,
 * bt=<phase>, own=<the headset's volume>, hear=<seconds of sound>, rest=<ms>, look, see=<text> (look, once it holds the
 * text), peak (of what the last hear= heard), heard (peak, for the picture)
 * A film: film=<0|1>, state=<n>, put=<ms of sound at 48 kHz, of strength 10000>, jump, taken (part, ms taken, its state),
 * louder=<steps>, link (what the film's side is told: volume, charge, skips, name) */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/bt.h"
#include "../src/music.h"
#include "../src/player.h"
#include "../src/usb.h"

static atomic_int usb, phase = BT_OFF, own = -1, peak;
static atomic_long taken;           /* sound frames */

static int top(const int16_t *pcm, int n) {
    int most = 0;
    for (int i = 0; i < n; i++) most = abs(pcm[i]) > most ? abs(pcm[i]) : most;
    return most;
}

static int take(const int16_t *pcm, int n) {
    const int most = top(pcm, 2 * n);
    if (most > peak) peak = most;
    taken += n;
    usleep(1000);
    return 0;
}

int usb_open(void) { return usb ? 0 : -1; }
void usb_close(void) {}
int usb_write(const int16_t *pcm, int n) { return usb ? take(pcm, n) : -1; }
void bt_look(bt_view *v) { *v = (bt_view){ .phase = phase, .volume = own }; }
void bt_volume(int percent) { if (own >= 0) own = percent; }
int bt_rate(void) { return 44100; }
int bt_write(const int16_t *pcm, int n) { return phase == BT_CONNECTED ? take(pcm, n) : -1; }
void say(const char *fmt, ...) { (void)fmt; }

static film_link film;

static void put(long frames) {
    int64_t k = film.wrote;
    for (long i = 0; i < frames; i++, k++) film.ring[k % FILM_RING][0] = film.ring[k % FILM_RING][1] = 10000;
    film.wrote = k;
}

static void hear(long frames) {
    const long until = taken + frames;
    for (int ms = 0; taken < until && ms < 5000; ms++) usleep(1000);
}

static const char *look(void) {
    static char line[512];
    static const char *const on[] = { [PLAYER_NOWHERE] = "-", [PLAYER_USB] = "usb", [PLAYER_BT] = "bt" };
    player_view v;
    player_look(&v);
    snprintf(line, sizeof line, "%s %s %d/%d %s|%s at %.0f of %.0f, volume %d%s%s", v.playing ? "plays" : "quiet",
             on[v.output], v.song, v.songs, v.title, v.artist, v.position, v.length, v.volume, v.why[0] ? ": " : "", v.why);
    return line;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const char *folder = argv[1];
    char aside[512];
    snprintf(aside, sizeof aside, "%s.gone", folder);
    player_start(&folder, 1, atoi(argv[2]));
    for (int i = 3; i < argc; i++) {
        const char *s = argv[i], *eq = strchr(s, '='), *x = eq ? eq + 1 : "";
        const int k = (int)(eq ? eq - s : (long)strlen(s));
#define STEP(name) (k == sizeof name - 1 && !memcmp(s, name, sizeof name - 1))
        if (STEP("scan")) printf("%d songs\n", player_scan(atoi(x)));
        else if (STEP("gone")) rename(folder, aside);
        else if (STEP("back")) rename(aside, folder);
        else if (STEP("play")) player_play(1);
        else if (STEP("pause")) player_play(0);
        else if (STEP("next")) player_skip(1);
        else if (STEP("previous")) player_skip(-1);
        else if (STEP("pick")) player_pick(atoi(x));
        else if (STEP("volume")) player_volume(atoi(x));
        else if (STEP("usb")) usb = atoi(x);
        else if (STEP("bt")) phase = atoi(x);
        else if (STEP("own")) own = atoi(x);
        else if (STEP("hear")) {
            hear(2 * 1024);         /* the blocks on their way and the change of volume are over */
            peak = 0;
            hear((long)(atof(x) * 44100));
        }
        else if (STEP("rest")) usleep((useconds_t)atoi(x) * 1000);
        else if (STEP("look")) puts(look());
        else if (STEP("see")) {
            for (int ms = 0; !strstr(look(), x) && ms < 5000; ms++) usleep(1000);
            puts(look());
        }
        else if (STEP("peak")) printf("%d\n", peak);
        else if (STEP("heard")) {
            int16_t pcm[512];
            const int rate = player_heard(pcm, 512);
            printf("%d at %d\n", top(pcm, 512), rate);
        }
        else if (STEP("film")) player_film(atoi(x) ? &film : NULL);
        else if (STEP("state")) film.state = atoi(x);
        else if (STEP("put")) { film.rate = 48000; put(atol(x) * 48); }
        else if (STEP("louder")) film.louder += atoi(x);
        else if (STEP("link")) printf("%d %d %d %s\n", film.volume, film.charge, film.skips, film.name);
        else if (STEP("jump")) { film.start = film.wrote; film.part++; }
        else if (STEP("taken")) {
            film_stamp t = { 0 };
            for (int ms = 0; !film_get_stamp(&film, &t) && ms < 1000; ms++) usleep(1000);
            printf("%u %lld %d %d\n", t.part, (long long)t.read / 48, t.behind, film.state);
        }
        else return 2;
    }
    player_stop();
    return 0;
}
