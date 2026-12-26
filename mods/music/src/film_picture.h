/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A decoded picture brought to the panel's size, some rows at a time. */
#ifndef MUSIC_FILM_PICTURE_H
#define MUSIC_FILM_PICTURE_H

#include <stdint.h>

#define PANEL_W 1920
#define PANEL_H 1080

/* NV12, at least 32 each way; to be seen after so many quarter turns to the right */
typedef struct { const uint8_t *luma, *chroma; int w, h, stride, turn; } film_picture;

enum { FILM_WHOLE, FILM_WIDE, FILM_STRETCHED };         /* with black around it; cut off at two sides; out of shape */

/* How pictures of w x h once they are turned, meant to be seen as shape_w : shape_h, are to lie on the panel. */
void film_picture_fit(int w, int h, int shape_w, int shape_h, int how);
/* n rows of the panel from row `from` on, both even; a picture is asked for from its top to its bottom. NULL: black. */
void film_picture_rows(const film_picture *p, int from, int n, uint8_t *luma, uint8_t *chroma, int stride);
#endif
