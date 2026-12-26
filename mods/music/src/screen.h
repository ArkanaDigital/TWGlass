/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MUSIC_SCREEN_H
#define MUSIC_SCREEN_H

enum { SCREEN_NONE, SCREEN_PLAYER, SCREEN_PAIR, SCREEN_SONGS, SCREEN_FILMS, SCREEN_PHONE };
enum { PLACE_BOTTOM, PLACE_LEFT, PLACE_RIGHT };     /* mod.json's options of "position", in order */

/* Shows a screen until it is left and returns the one that follows. `turn` runs with every frame; what it returns
 * other than -1 is shown instead. */
int screen_show(int which, int place, int (*turn)(void));
#endif
