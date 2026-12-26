/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What a film's process and the player's share. The film puts its sound in; the player takes it, on headphones or
 * without any at the same pace, and tells how far it has been heard: the picture goes by that.
 * Sound is counted in frames from the film's opening. A jump starts a new part of them; what is left of the old one is
 * passed over. */
#ifndef MUSIC_FILM_LINK_H
#define MUSIC_FILM_LINK_H

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#define FILM_RING 65536             /* 1.4 s at 48 kHz */
#define PIECE (512u << 10)
#define PIECES 16
#define PIECES_AHEAD 6              /* 3 MB: some seconds of a phone's film, longer than its Wi-Fi stumbles */

enum { FILM_PAUSED, FILM_PLAYING };

typedef struct {
    uint32_t part;
    int64_t read, at;               /* the next frame to be taken, and when that was so (tgc_mono_ms) */
    int behind;                     /* ms from there to the ear */
} film_stamp;

typedef struct {
    /* the film's */
    _Atomic uint32_t part;
    _Atomic int64_t start, wrote;   /* this part's first frame, and the one after the last */
    _Atomic int rate;
    _Atomic int louder;             /* steps of volume asked for */
    _Atomic uint32_t turns;         /* of its screen, which hangs when they stop */
    int16_t ring[FILM_RING][2];
    /* either's */
    _Atomic int state;
    _Atomic int skips;              /* the headset's buttons: so many times on (or back) */
    /* the player's */
    _Atomic uint32_t stamps;        /* odd while it writes one */
    film_stamp stamp;
    _Atomic int waits;              /* for headphones that are being connected */
    _Atomic int volume, charge;     /* the headphones': 0..100; percent, 0: not told */
    char name[48];                  /* theirs, "" without any */
    /* the phone's: its page is a remote control */
    _Atomic int64_t jump;           /* to there (us) + 1; 0: none */
    _Atomic int leave;
    /* the film's, for that page */
    _Atomic int64_t at, length;
    /* the film's, at its end */
    char why[128];                  /* why it could not go on, "": it could */
    _Atomic int through;            /* it was seen to its end, not left before */
} film_link;

/* Behind the link, when the film lies on a phone: those pieces of its file that are here. The film's process says where
 * it reads; the player's gets what comes next from the phone (phone.c). */
typedef struct film_pieces {
    uint64_t size;                  /* of the file */
    _Atomic int64_t near[2];        /* the pieces read last, at two places: a file may keep its sound far from its pictures */
    _Atomic int64_t waits;          /* since when the film has stood still for one (tgc_mono_ms); 0: it does not */
    _Atomic uint32_t turns;         /* of its reading: to wait for the phone is not to hang */
    _Atomic int gone;               /* none will come any more */
    struct { _Atomic int64_t is; uint8_t data[PIECE]; } piece[PIECES];      /* its number in the file, -1: not here */
} film_pieces;

static inline void film_put_stamp(film_link *l, film_stamp s) {
    atomic_fetch_add(&l->stamps, 1);
    atomic_thread_fence(memory_order_release);
    l->stamp = s;
    atomic_fetch_add_explicit(&l->stamps, 1, memory_order_release);
}

/* 0 when none could be had whole just now: the last one still tells */
static inline int film_get_stamp(film_link *l, film_stamp *s) {
    const uint32_t n = atomic_load(&l->stamps);
    film_stamp got;
    memcpy(&got, &l->stamp, sizeof got);
    atomic_thread_fence(memory_order_acquire);
    if (!n || n & 1 || atomic_load(&l->stamps) != n) return 0;
    *s = got;
    return 1;
}
#endif
