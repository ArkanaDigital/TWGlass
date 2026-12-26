/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MUSIC_SONG_H
#define MUSIC_SONG_H

#include <stddef.h>
#include <stdint.h>

#include "tg_music_contract.h"

#define SONG_TEXT 96
#define SONG_BLOCK 1152

#define SONG_ENDINGS ".mp3 "
#define FILM_ENDINGS ".mp4 .m4v .mov .mkv "

typedef struct { char *path[TG_MUSIC_SONGS_MAX]; int n; } songs_t;

/* every file below the folders with one of these endings, by name; returns how many */
int songs_scan(songs_t *s, const char *const *folders, int n, const char *endings);
void songs_free(songs_t *s);
/* the file's name without folder and extension */
void song_name(const char *path, char *out, size_t n);

typedef struct song song_t;
song_t *song_open(const char *path, int rate);              /* NULL: unreadable, or no MP3 */
/* any other sound the same way: `more` puts up to SONG_BLOCK frames of stereo into pcm and says how many, 0 for now none */
song_t *song_from(int (*more)(void *user, int16_t *pcm, int *hz), void *user, int rate);
void song_close(song_t *s);
void song_rate(song_t *s, int rate);                        /* another output: goes on where it is */
int song_read(song_t *s, int16_t *stereo, int frames);      /* frames; fewer at the end, or when the file is gone */
const char *song_title(const song_t *s);
const char *song_artist(const song_t *s);                   /* "" when the tag has none */
double song_length(const song_t *s);                        /* seconds */
double song_position(const song_t *s);
#endif
