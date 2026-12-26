/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What the mod's screens are made of: text, the stick, glass and cards. */
#ifndef MUSIC_PARTS_H
#define MUSIC_PARTS_H

#include <stdint.h>

#include "shapes.h"

#define FRAME_MS 33
#define HELD_MS 90                  /* between two steps of a held key: its repeats come every 33 ms */
#define VOLUME_STEP 5

/* the quick bars' glass, the console's sheet and rows, and the colours both use */
#define C_GLASS 0xe6090e16u
#define C_GLASS_EDGE 0x40ffffffu
#define C_SHEET 0xd0091426u
#define C_SHEET_EDGE 0xff40516au
#define C_ROW 0xff132944u
#define C_GOLD 0xffefc381u
#define C_CHOSEN 0xffffc45eu
#define C_TEXT 0xfff6f3ecu
#define C_SOFT 0xffb0bac9u
#define C_QUIET 0xff66768du
#define C_KNOB 0xff1c2939u
#define C_TRACK 0xff34445au
#define C_INK 0xff131720u
#define C_AMBER 0xffffb020u
#define C_GREEN 0xff3ec46du
#define C_RED 0xffff6b6bu

typedef struct { int x, y, w, h; } box;

int text(tg_ui *ui, int font, int x, int y, const char *s, int room, uint32_t argb);    /* cut to `room` with an ellipsis; its width */
void text_right(tg_ui *ui, int font, int x, int y, const char *s, uint32_t argb);
/* in up to `lines` lines, between words, the last one cut; `centre`: about the middle. Returns how many it took. */
int wrapped(tg_ui *ui, int font, box b, const char *s, int lines, int centre, uint32_t argb);
void clock_text(char out[16], double s);
const char *first_sentence(const char *why, char *head, size_t n);      /* what has happened; returns the rest: what to do now */

/* what is played as a line of dots, gold as far as it has been; each pulled out to a bar by its value, 0..1 */
int dots_n(int x0, int x1);
void dots(tg_ui *ui, int x0, int x1, int cy, int half, const float *high, float played);

/* The goggles' own stick: signs that tell what its parts do, the volume around it (0: none), in its middle what a press
 * does, or the volume while it changes. The part pressed last glows. */
typedef struct { int up, down, left, right, middle, volume, number; } dial;
typedef struct { int k; int64_t at; } press;
void stick(tg_ui *ui, int cx, int cy, float r, const dial *d, press p, int64_t now);

void glass(tg_ui *ui, box b, uint32_t fill, uint32_t edge, int radius, int line);
void pebble(tg_ui *ui, box b);      /* a bar that grows out of the stick at its left end */
/* where the headphones are named, with their sign, and their charge (0: not told) at the end of the line; when `right`
 * all of it together there. Returns where it begins. */
int output_name(tg_ui *ui, int x, int end, int y, const char *name, int charge, int right);

/* What stands still is drawn once and kept: every frame puts it back and draws the moving parts over it. */
int keep_room(box b);               /* -1: no memory */
void keep(tg_ui *ui, box b);
void put_back(tg_ui *ui, box b, int from, int to);      /* its rows from..to */

tg_ui *open_at(box b);              /* a popup, and room to keep it */
int frame_key(tg_ui *ui, int64_t *next);                /* shows the frame; the next key, until the frame is over */

/* the card the lists are on, where the console opens */
static const box CARD = { 886, 90, 906, 872 };
#define ROW_X (CARD.x + 6)
#define ROW_W (CARD.w - 12)
#define IN 40                       /* its margin */
/* `ok`: what OK does; another key and what it does; `place`: "3 of 12". NULL: none */
void card(tg_ui *ui, const char *title, const char *ok, const char *key, const char *does, const char *place);
void row(tg_ui *ui, int y, int h, int chosen);
int scrolled(int first, int chosen, int shown);         /* the first row shown of a longer list, the chosen one among them */

/* on that card, above: the goggles, and the sign of what they look for (`there`: it has been found) */
#define STAGE_Y (CARD.y + 178)
#define BROKEN_MS 1800
void pair_of(tg_ui *ui, int other, int cy, int there);
/* What goes between the two, at height cy. phase: BT_*; `since` ms into it; `broken`: since the last try went wrong. */
void between(tg_ui *ui, int phase, float cy, int64_t now, int64_t since, int64_t broken);
#endif
