// SPDX-License-Identifier: AGPL-3.0-or-later
/* The films on the card: what one is, where it was left, and OK shows it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drive.h"
#include "film.h"
#include "film_file.h"
#include "film_notes.h"
#include "parts.h"
#include "screen.h"
#include "song.h"
#include "tgc.h"

#define SECOND 1000000
#define FILMS_Y (CARD.y + 208)
#define FILM_H 74
#define FILMS 8
#define REST_MS 250                 /* the chosen one is looked into once the stick rests */

static const char *const *folder;
static int folders;
static songs_t list;
static int drives;                  /* drive_look() when it was read */
static struct { int64_t length, left; int told; } known[TG_MUSIC_SONGS_MAX];

/* the chosen film, looked into */
static struct {
    int film, dead;                 /* -1: none yet; dead: it cannot be shown */
    float bars[128];
    char why[128];
} near;

void films_in(const char *const *where, int n) { folder = where; folders = n; }

static void measured(int film, int64_t length) {
    known[film].length = length;
    if (length && known[film].left >= length) known[film].left = 0;     /* noted of another one with its name */
}

/* Reads the folders again; the one to be chosen: a drive that has just come brings its own. */
static int films_read(int chosen) {
    songs_t found = { .n = 0 };
    char *was = chosen >= 0 && chosen < list.n ? strdup(list.path[chosen]) : NULL;
    const int now = drive_look(), changed = now != drives;
    int same = -1, last = -1, first = -1;
    drives = now;
    songs_scan(&found, folder, folders, FILM_ENDINGS);
    songs_free(&list);
    list = found;
    memset(known, 0, sizeof known);
    near.film = -1;
    for (int i = 0; i < list.n; i++) {
        int seen = 0;
        known[i].left = film_left(list.path[i], &seen);
        if (seen && last < 0) last = i;
        if (was && !strcmp(was, list.path[i])) same = i;
        if (first < 0 && drive_has(list.path[i])) first = i;
    }
    free(was);
    if (changed && first >= 0) return last >= 0 && drive_has(list.path[last]) ? last : first;
    return same >= 0 ? same : last >= 0 ? last : 0;
}

static void look_into(int film, int n) {
    const film_track *t;
    const char *why = "";
    char sound[24] = "";
    int seen = 0, heard = 0;
    memset(&near, 0, sizeof near);
    near.film = film;
    film_file *f = film_open(list.path[film], &why);
    for (int i = 0, tracks = f ? film_tracks(f, &t) : 0; i < tracks; i++) {
        seen |= t[i].kind == TRACK_VIDEO && t[i].codec;
        heard |= t[i].kind == TRACK_SOUND && t[i].codec;
        if (t[i].kind == TRACK_SOUND && !sound[0]) film_format(t[i].format, sound);
    }
    near.dead = !seen;
    if (!f) snprintf(near.why, sizeof near.why, "%s", why);
    else if (!seen) snprintf(near.why, sizeof near.why, "The goggles can only decode H.264 and H.265 films. Convert this one.");
    else if (!heard && sound[0]) snprintf(near.why, sizeof near.why, "No sound: the goggles cannot decode %s, only AAC and MP3.", sound);
    if (!f) return;
    film_shape(f, near.bars, n);
    measured(film, film_length(f));
    film_close(f);
}

/* `failed`: why the chosen one ended by itself */
static void films_still(tg_ui *ui, int chosen, int first, const char *failed) {
    const int x = CARD.x + IN, w = CARD.w - 2 * IN, seen = near.film == chosen;
    const int64_t left = list.n ? known[chosen].left : 0, length = list.n ? known[chosen].length : 0;
    char place[24] = "", name[SONG_TEXT], at[16], end[16];
    if (list.n) snprintf(place, sizeof place, "%d of %d", chosen + 1, list.n);
    card(ui, "Movies", !list.n || (seen && near.dead) ? NULL : left ? "Continue" : "Play", left ? "›" : NULL, "From the start", place);
    if (!list.n) {
        wrapped(ui, TG_FONT_STRONG, (box){ x, CARD.y + 330, w, 0 }, "No movies yet", 1, 1, C_TEXT);
        if (drive_why()[0]) wrapped(ui, TG_FONT_SMALL, (box){ x, CARD.y + 388, w, 0 }, drive_why(), 2, 1, C_AMBER);
        else wrapped(ui, TG_FONT_SMALL, (box){ x, CARD.y + 388, w, 0 }, "Copy MP4 or MKV files to the SD card's Movies folder, or plug in a USB drive with them.", 2, 1, C_SOFT);
        return;
    }
    film_name(list.path[chosen], name, sizeof name);
    text(ui, TG_FONT_STRONG, x, CARD.y + 70, name, w, C_TEXT);
    clock_text(at, (double)left / SECOND);
    clock_text(end, (double)length / SECOND);
    const char *why = failed[0] ? failed : seen && near.why[0] ? near.why : drive_why();
    if (why[0]) wrapped(ui, TG_FONT_SMALL, (box){ x, CARD.y + 120, w, 0 }, why, 2, 0, C_AMBER);
    else if (seen) {
        const int margin = tg_ui_text_width(ui, TG_FONT_SMALL, end) + 24;
        tg_ui_text(ui, TG_FONT_SMALL, x, CARD.y + 134, at, C_SOFT);
        text_right(ui, TG_FONT_SMALL, x + w, CARD.y + 134, end, C_SOFT);
        dots(ui, x + margin, x + w - margin, CARD.y + 153, 28, near.bars, length ? (float)((double)left / (double)length) : 0);
    }
    tg_ui_rect(ui, x, FILMS_Y - 10, w, 2, 0, C_SHEET_EDGE);
    for (int i = first; i < list.n && i < first + FILMS; i++) {
        const int y = FILMS_Y + (i - first) * FILM_H, on = i == chosen;
        int room = w;
        row(ui, y, FILM_H, on);
        if (known[i].length) {
            clock_text(end, (double)known[i].length / SECOND);
            text_right(ui, TG_FONT_SMALL, x + w, y + (FILM_H - tg_ui_line_height(ui, TG_FONT_SMALL)) / 2, end, C_SOFT);
            room -= tg_ui_text_width(ui, TG_FONT_SMALL, end) + 24;
        }
        film_name(list.path[i], name, sizeof name);
        const int font = tg_ui_text_width(ui, TG_FONT_STRONG, name) <= room ? TG_FONT_STRONG : TG_FONT_SMALL;
        text(ui, font, x, y + (FILM_H - tg_ui_line_height(ui, font)) / 2, name, room, on ? C_CHOSEN : C_TEXT);
        if (!known[i].left || !known[i].length) continue;
        tg_ui_rect(ui, x, y + FILM_H - 11, w, 3, 1, C_TRACK);
        tg_ui_rect(ui, x, y + FILM_H - 11, (int)((double)w * (double)known[i].left / (double)known[i].length), 3, 1, C_GOLD);
    }
}

/* The film to be shown; -1: none, and `go` is what follows. */
static int choose(int chosen, const char *failed, int *anew, int *go, int (*turn)(void)) {
    tg_ui *ui = open_at(CARD);
    int first = 0, stale = 1, take = -1;
    if (!ui) { *go = SCREEN_NONE; return -1; }
    int64_t next = tgc_mono_ms(), rested = next - REST_MS;
    near.film = -1;
    while (*go < 0 && take < 0) {
        if (stale) {
            first = scrolled(first, chosen, FILMS);
            films_still(ui, chosen, first, failed);
            stale = 0;
        }
        const int k = frame_key(ui, &next), was = chosen;
        if ((*go = turn()) == SCREEN_FILMS) *go = -1;
        if (*go >= 0) break;
        if (drive_look() != drives) {
            chosen = films_read(chosen);
            failed = "";
            stale = 1;
            rested = tgc_mono_ms();
            continue;
        }
        if (k == TG_UI_BACK || k == TG_UI_EXIT) *go = SCREEN_NONE;
        if (!list.n) continue;
        if (k == TG_UI_UP && chosen > 0) chosen--;
        else if (k == TG_UI_DOWN && chosen < list.n - 1) chosen++;
        else if ((k == TG_UI_OK && !(near.film == chosen && near.dead)) || (k == TG_UI_RIGHT && known[chosen].left)) {
            if (!known[chosen].length) measured(chosen, film_peek(list.path[chosen]));
            *anew = k == TG_UI_RIGHT;
            take = chosen;
        }
        if (chosen != was) { failed = ""; stale = 1; rested = tgc_mono_ms(); }
        if (k != TG_UI_NONE) continue;
        /* between the keys: one file at a time */
        if (near.film != chosen && tgc_mono_ms() - rested >= REST_MS) {
            const int margin = 2 * (tg_ui_text_width(ui, TG_FONT_SMALL, "0:00:00") + 24);
            look_into(chosen, dots_n(0, CARD.w - 2 * IN - margin));
            stale = 1;
            continue;
        }
        for (int i = first; i < list.n && i < first + FILMS; i++) {
            if (known[i].told) continue;
            known[i].told = 1;
            measured(i, film_peek(list.path[i]));
            stale = 1;
            break;
        }
    }
    tg_ui_close(ui);
    return take;
}

int films_screen(int (*turn)(void)) {
    char why[128] = "";
    int go = -1, chosen = -1;
    while (go < 0) {
        int anew = 0;
        chosen = films_read(chosen);
        const int film = choose(chosen, why, &anew, &go, turn);
        if (film < 0) break;
        chosen = film;
        go = film_show(list.path[film], anew ? 0 : known[film].left, turn, why);
    }
    return go;
}
