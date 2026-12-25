/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MUSIC_PLAYER_H
#define MUSIC_PLAYER_H

#include <stddef.h>
#include <stdint.h>

#include "film_link.h"
#include "song.h"

enum { PLAYER_NOWHERE, PLAYER_USB, PLAYER_BT };

typedef struct {
    int playing;                    /* wanted: with output still PLAYER_NOWHERE it waits for headphones being connected */
    int output;
    int song, songs;                /* its place in the list by name, and how many there are */
    char title[SONG_TEXT], artist[SONG_TEXT];
    char why[96];                   /* why it stopped by itself, "" when it did not */
    double position, length;        /* seconds */
    int volume;                     /* 0..100: the headset's own when it has one, else ours */
} player_view;

/* A thread plays; all of these return at once. */
void player_start(const char *const *folders, int n, int volume);
void player_stop(void);             /* waits for the thread */
void player_look(player_view *v);
void player_play(int on);
void player_skip(int by);           /* 1 the next song; -1 this one from its start, or in its first seconds the one before */
void player_pick(int song);         /* plays that one of the list */
void player_volume(int percent);
void player_film(film_link *l);     /* a film's sound; the songs pause. NULL: it has ended, and nothing of it is used any more */
int player_scan(int shuffle);       /* reads the folders again; how many songs */
void player_name(int song, char *out, size_t n);
/* the last n sound frames that reached the ear, both sides together; silence when nothing plays. Returns their rate. */
int player_heard(int16_t *out, int n);
#endif
