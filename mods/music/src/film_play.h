/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film from its file to the eye. A thread reads and decodes; the pictures and the subtitles go by the sound as it is
 * heard (film_link.h). One film in a process; all of these are for the thread that draws. */
#ifndef MUSIC_FILM_PLAY_H
#define MUSIC_FILM_PLAY_H

#include "film_file.h"
#include "film_link.h"
#include "film_picture.h"
#include "subtitles.h"

#define PLAY_BARS 160

typedef struct {
    int64_t at, length;             /* us; length 0: not told */
    const film_picture *picture;    /* the one for the screen, NULL: none yet */
    int fresh;                      /* another than at the last turn, to be seen at `due` */
    int64_t due;                    /* tgc_mono_ms; 0: at once */
    int rest;                       /* ms until there is something to do again */
    int searching;                  /* the picture a jump leads to is not there yet */
    int over;                       /* it has come to its end */
    const char *trouble;            /* it cannot go on: a sentence for the screen */
} play_view;

/* From `at` on, as the link's state says. -1, and why. The toolkit's screen has to be open. */
int play_open(const char *path, int64_t at, film_link *link, const char **why);
void play_turn(play_view *v);
int play_tracks(const film_track **t);
int play_sound(void);               /* the track that is heard; -1: it has none the goggles can decode */
const float *play_bars(void);       /* PLAY_BARS of film_shape */
void play_size(int *w, int *h, int *shape_w, int *shape_h);     /* of its pictures, and how they are to be seen */

int play_fixed(void);               /* it has no index: no jumps */
void play_jump(int64_t us);         /* and on from there */
void play_scan(int64_t us, int way);    /* the first key picture after (1) or before (-1) that time, and no sound */
void play_delay(int ms);            /* how much later than assumed the sound is heard */

/* those of a track, or of a file; -1 and NULL: none. -1: nothing in it. */
int play_subtitles(int track, const char *file);
void play_text(char out[SUBTITLE_TEXT]);
int play_foreign(void);             /* the goggles' font has too few of their letters */
#endif
