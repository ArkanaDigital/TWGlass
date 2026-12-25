/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film on the whole screen, in a process of its own: DJI's decoder cannot be let go of, only left behind. */
#ifndef MUSIC_FILM_H
#define MUSIC_FILM_H

#include <stdint.h>

/* Shows it from `at` (us) on until it ends or is left. `turn` as in screen.h: another screen it asks for ends the film
 * and is returned, else -1. `why`: what went wrong, "" when nothing did. */
int film_show(const char *path, int64_t at, int (*turn)(void), char why[128]);
const char *film_shown(void);       /* its name while there is one, else NULL */

/* that process: `music film <link> <from us> <path>`; link: the descriptor of the memory it shares with the player */
int film_main(int link, int64_t at, const char *path);

/* films.c: the list of them, a screen as in screen.h */
void films_in(const char *const *folders, int n);
int films_screen(int (*turn)(void));
#endif
