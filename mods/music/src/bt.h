/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MUSIC_BT_H
#define MUSIC_BT_H

#include <stddef.h>
#include <stdint.h>

#define BT_SHOWN 8                  /* headsets the pairing screen can list */

enum bt_phase {
    BT_OFF,                         /* nothing asked of it yet */
    BT_STARTING,                    /* the chip and its services come up */
    BT_IDLE,                        /* up, no headset */
    BT_SEARCHING,
    BT_PAIRING,
    BT_CONNECTING,
    BT_CONNECTED,                   /* a headset that takes sound */
    BT_FAILED,                      /* `why` says what to do */
};

typedef struct {
    unsigned id;                    /* of bt_choose; stays while the headset is listed */
    char name[48];
    int signal;                     /* dBm; 0: not heard in this search */
    int paired;                     /* 2: the one in use */
} bt_headset;

typedef struct {
    int phase;
    bt_headset list[BT_SHOWN];      /* strongest first */
    int n;
    char name[48];                  /* the headset in use, being connected, or used last; "" for none */
    char why[96];
    int volume;                     /* the headset's own, 0..100; -1: it has none to set */
    int charge[3];                  /* percent left, right and of the case; 0: not told */
} bt_view;

/* a headset is on its way: worth waiting for */
static inline int bt_waiting(const bt_view *v) {
    return v->phase == BT_STARTING || v->phase == BT_PAIRING || v->phase == BT_CONNECTING;
}

/* the emptier side's charge, or that of the one that is there; 0: not told */
static inline int bt_charge(const bt_view *v) {
    return v->charge[0] && (!v->charge[1] || v->charge[0] < v->charge[1]) ? v->charge[0] : v->charge[1];
}

/* All of these return at once; a thread of bt.c does the work and bt_look tells how it goes. */
void bt_look(bt_view *v);
void bt_search(int on);             /* starts Bluetooth when it is off */
void bt_choose(unsigned id);        /* pairs when needed, then connects */
void bt_reconnect(void);            /* the headset used last, a few tries */
void bt_volume(int percent);
void bt_off(void);                  /* disconnects and switches the radio off; waits for that */
/* What the headset's own buttons ask for, from bt.c's thread */
enum bt_key { BT_KEY_PLAY = 1, BT_KEY_PAUSE, BT_KEY_NEXT, BT_KEY_PREVIOUS };
void bt_on_key(void (*fn)(int key));

/* For the player's thread: stereo at bt_rate(), in multiples of 128 frames. Blocks at the pace it is heard;
 * -1: no headset takes it. */
int bt_rate(void);
int bt_write(const int16_t *stereo, int frames);

/* bt_stack.c: DJI's driver and services, once per power-up. 0, or -1 with the reason. */
int bt_stack_up(const char *store, char *why, size_t n);
/* bt_keys.c: the buttons of the headset with this address; -1 while there are none */
int bt_keys_open(const char *address);
int bt_keys_read(int fd);           /* a bt_key, 0 for nothing of use, -1 when it is gone */
/* bt_charge.c: a socket that connects in the background, to be looked at now and then; -1 when it is gone */
int bt_charge_open(const char *address);
int bt_charge_look(int fd, int percent[3]);
#endif
