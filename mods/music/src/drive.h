/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A USB drive in the goggles' socket. Their kernel knows it, but DJI's vold mounts nothing but the card, so the mod
 * does: at TG_MUSIC_DRIVE, and read-only, because people pull a drive out when they please. */
#ifndef MUSIC_DRIVE_H
#define MUSIC_DRIVE_H

/* Looks for one coming or going, once a second at most; how often that has happened so far. */
int drive_look(void);
const char *drive_why(void);        /* why the one that is plugged in cannot be read, else "" */
void drive_off(void);

/* what is on it comes first in a list that it has just joined */
int drive_has(const char *path);
#endif
