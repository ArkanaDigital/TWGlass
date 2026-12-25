/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film's packets made into pictures by the goggles' own H.264 and H.265 decoder. */
#ifndef MUSIC_FILM_DECODER_H
#define MUSIC_FILM_DECODER_H

#include "film_file.h"
#include "film_picture.h"

typedef struct { film_picture p; int64_t tag; void *frame; } film_frame;

/* For the film whose first video packet this is; its pictures come no larger than the panel, once they are turned as the
 * film's track says. -1, and why: a sentence for the screen. Only once in a process: the library cannot let go of the
 * decoder, the process has to end. */
int decoder_open(int codec, const uint8_t *first, size_t n, int turn, const char **why);
void decoder_size(int *w, int *h);                              /* of its pictures, turned */
int decoder_feed(const uint8_t *p, size_t n, int64_t tag);      /* 1; 0: no room just now; -1: it takes no more */
/* The next picture in the order they are seen, with the tag of its packet; 0: none yet. The last few come only after the
 * packets behind them. A few may be held at a time: the decoder needs the others. */
int decoder_take(film_frame *f);
void decoder_give(const film_frame *f);

/* The size of the pictures in a packet with its parameter sets; 0: it has none, -1, and why: not for this decoder. */
int film_size(int codec, const uint8_t *p, size_t n, int *w, int *h, const char **why);
#endif
