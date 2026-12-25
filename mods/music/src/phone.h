/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film from a phone. The goggles serve a page, the phone's browser opens it and its owner chooses a film there. While
 * that is shown the page sends the part of it that is played next, and is its remote control. */
#ifndef MUSIC_PHONE_H
#define MUSIC_PHONE_H

#include "film_link.h"

typedef struct {
    int here;                       /* a phone has the page open */
    int film;                       /* its number, another for each; 0: none is to be shown */
    char path[320];                 /* the last one, as if it lay in TG_MUSIC_PHONE */
} phone_view;

/* The page is there from phone_on (-1, errno) to phone_off. `page`: its file. */
int phone_on(int port, const char *page);
void phone_off(void);
void phone_look(phone_view *v);

/* The link of the film that is shown, with film_pieces behind it, until phone_ended, which says why it ended ("": as it
 * should). */
void phone_shows(film_link *l, const char *path);
void phone_ended(const char *why);

/* phone_card.c: how a phone gets there, a screen as in screen.h */
int phone_screen(int (*turn)(void));
#endif
