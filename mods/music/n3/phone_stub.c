// SPDX-License-Identifier: AGPL-3.0-or-later
/* Phone films are connected in a later step; film.c only needs these entry points to link. */
#include <stddef.h>

#include "film_link.h"
#include "phone.h"
#include "screen.h"

void phone_shows(film_link *l, const char *path) { (void)l; (void)path; }
void phone_ended(const char *why) { (void)why; }

int phone_screen(int (*turn)(void)) { (void)turn; return SCREEN_NONE; }
