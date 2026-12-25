/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What is remembered of the films: where each was left, and how the last one was watched. */
#ifndef MUSIC_FILM_NOTES_H
#define MUSIC_FILM_NOTES_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int picture;                    /* FILM_WHOLE.. */
    int late;                       /* ms the sound comes later than assumed */
    char subtitles[48];             /* the last ones chosen, as they are called; "Off"; "": never chosen */
} film_habits;

void film_name(const char *path, char *out, size_t n);      /* for the screen: without folder, ending, and dots for blanks */
void film_format(const char *is, char out[24]);             /* a track's format as people know it */
int64_t film_left(const char *path, int *last);             /* us, 0: at its start; last: no other was seen since */
void film_habits_get(film_habits *h);
void film_leave(const char *path, int64_t at, const film_habits *h);
#endif
