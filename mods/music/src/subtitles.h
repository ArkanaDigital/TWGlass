/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film's subtitles: from a file beside it, or from inside it as its packets come by. */
#ifndef MUSIC_SUBTITLES_H
#define MUSIC_SUBTITLES_H

#include <stddef.h>
#include <stdint.h>

#include "film_file.h"

#define SUBTITLE_TEXT 320
#define SUBTITLE_FILES 12

typedef struct subtitles subtitles;
typedef struct { char path[512], name[40]; } subtitle_file;

/* the .srt and .vtt files that belong to a film: those that begin with its name, or all when it is the only film there */
int subtitles_beside(const char *film, subtitle_file *list, int most);
subtitles *subtitles_read(const char *path);        /* NULL: nothing in it; path NULL: an empty one, to add to */
void subtitles_add(subtitles *s, int codec, const film_packet *p);
const char *subtitles_at(subtitles *s, int64_t us); /* lines ended by \n; "" when nobody speaks */
int subtitles_foreign(const subtitles *s);          /* most of its letters are none the goggles' font has */
void subtitles_free(subtitles *s);

const char *language_name(const char *code);        /* "ind", "id" -> "Indonesian"; the code itself when unknown */
#endif
