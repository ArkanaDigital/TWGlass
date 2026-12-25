/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The goggles' Wi-Fi: the Network mod's, as it is set there (mods/network/README.md, "Asking for a link"), or the
 * goggles' own hotspot when they cannot join what is set. */
#ifndef MUSIC_WIFI_H
#define MUSIC_WIFI_H

enum { WIFI_OFF, WIFI_STARTING, WIFI_ON, WIFI_FAILED };

typedef struct {
    int phase, hotspot;             /* hotspot: the goggles' own, else they are in someone's network */
    char name[33], password[64];    /* password: the hotspot's, which is no secret; "" in a network */
    char address[16];
    char why[200];                  /* WIFI_FAILED; WIFI_STARTING: why it is the hotspot now */
} wifi_view;

void wifi_on(void);                 /* begins to; what follows is seen by wifi_look */
void wifi_look(wifi_view *v);
void wifi_off(void);                /* unless someone else has switched it on */
#endif
