/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film's sound, packet by packet: AAC through the goggles' own decoder library, MP3 through the songs' one. */
#ifndef MUSIC_FILM_SOUND_H
#define MUSIC_FILM_SOUND_H

#include "film_file.h"

int film_sound_open(const film_track *t);           /* one at a time; -1: the goggles have no decoder for it */
/* the sound of one packet: 16-bit stereo, until the next call. How many frames, 0 for a damaged one. */
int film_sound_decode(const uint8_t *p, size_t n, const int16_t **pcm, int *rate);
void film_sound_jump(void);                         /* the next packet does not follow the last one */
void film_sound_close(void);
#endif
