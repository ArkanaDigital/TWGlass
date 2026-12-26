// SPDX-License-Identifier: AGPL-3.0-or-later
/* phone_driver direct <file>    every packet of a film, then those after two jumps
 * phone_driver <port> <page>    the same of every film that is chosen on the page, read through it. Then a clock runs in
 *                               the film's place until it is left; what the page's buttons have asked for is told. A
 *                               film whose name begins with "Whole" ends when the clock has run through it. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/film_file.h"
#include "../src/film_link.h"
#include "../src/music.h"
#include "../src/phone.h"
#include "../src/subtitles.h"

void say(const char *fmt, ...) { (void)fmt; }

static const char *packets(const char *path, film_link *l) {
    const char *why;
    film_packet p;
    int n = 0, r = 0;
    uint32_t h = 2166136261u;
    film_file *f = film_open(path, &why);
    if (!f) return why;
    const int64_t length = film_length(f);
    if (l) atomic_store(&l->length, length);
    for (int turn = 0; turn < 3 && r >= 0; turn++) {
        if (turn) film_seek(f, turn == 1 ? length / 2 : length / 4, 0);
        for (int k = 0; (!turn || k < 40) && (r = film_next(f, &p)) > 0; k++, n++) for (size_t i = 0; i < p.size; i++) h = (h ^ p.data[i]) * 16777619u;
    }
    printf("%lld us, %d packets, %08x, %d\n", (long long)length, n, h, r);
    film_close(f);
    return r < 0 ? "broken off" : "";
}

int main(int argc, char **argv) {
    static subtitle_file beside[SUBTITLE_FILES];
    const size_t size = sizeof(film_link) + sizeof(film_pieces);
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!strcmp(argv[1], "direct")) { puts(packets(argv[2], NULL)); return 0; }
    film_link *l = malloc(size);
    if (!l || phone_on(atoi(argv[1]), argv[2]) < 0) { perror("phone_on"); return 1; }
    puts("ready");
    for (;;) {
        phone_view v;
        phone_look(&v);
        if (!v.film) { usleep(5000); continue; }
        if (strstr(v.path, "/Too Large")) { phone_ended("The goggles have too little memory left for this film."); continue; }
        memset(l, 0, size);
        atomic_store(&l->state, FILM_PLAYING);
        atomic_store(&l->volume, 40);
        phone_shows(l, v.path);
        film_from((film_pieces *)(l + 1), 1500);
        printf("film %s\n", v.path);
        for (int i = 0, n = subtitles_beside(v.path, beside, SUBTITLE_FILES); i < n; i++) printf("beside %s: %s\n", beside[i].path, beside[i].name);
        const char *why = packets(v.path, l);
        const int64_t length = atomic_load(&l->length);
        for (int64_t at = 0; !*why && !atomic_load(&l->leave); usleep(5000)) {
            const int64_t to = atomic_exchange(&l->jump, 0);
            if (to) { at = to - 1; printf("to %lld\n", (long long)at); }
            if (atomic_load(&l->state) == FILM_PLAYING) at += 5000;
            atomic_store(&l->at, at < length ? at : length);
            if (at >= length && strstr(v.path, "/Whole")) { atomic_store(&l->through, 1); break; }
        }
        printf("%s: %s, skips %d, louder %d %s\n", atomic_load(&l->through) ? "over" : "left", atomic_load(&l->state) == FILM_PLAYING ? "playing" : "paused", atomic_load(&l->skips),
               atomic_load(&l->louder), why);
        usleep(100000);                     /* a film's own process does not end at once either */
        phone_ended(why);
    }
}
