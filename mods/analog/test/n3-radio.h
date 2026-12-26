// SPDX-License-Identifier: GPL-3.0-or-later
// What a test sets and reads of the radio in n3-radio.c.
#pragma once
extern struct radio {
    double time;                                /* us */
    const char *dir;                            /* the daemon's files */
    struct { int mhz; double db; } camera[4];   /* the level at gain index 10, in dB above one count */
    double step[45];                            /* what the gain falls from one index to the next, dB */
    int wifi;                                   /* its frequency: louder than any camera, two looks in three */
    int mhz, gain, wide;                        /* tuned to, gain index, second scan slot */
    int slow, stuck, broken;                    /* so many requests for 20 MHz do not take; so many reverts, every set-up fails */
    double deaf;                                /* until when its gain registers read zero */
    int skipped;                                /* a channel that it does not tune to */
    int lost, gaps;                             /* samples that fell out of the ring between two epochs, inside one */
    int epochs, words, tunes, refuse;           /* gain words that came with them; every so many queued requests fail */
    double loud, faint;                         /* HDZero: how long the level was above 200, below 40, us */
    double stall, every;                        /* the daemon does not run for so long, so often, us */
    struct { double at; const char *line; } control[8];   /* lines for its journal, or "camera <MHz> <dB>" */
    int pinned;                                 /* its thread keeps to core 0 */
    int setups, reverts;

    int decoders, running, packets, breaks, searching, said;   /* said: the channel in the last packet's header */
    unsigned card;                              /* and what it says for the signal card */
    double lives, hangs, seen, dark;            /* a decoder's time until it dies or stops reading; longest time without samples */
    double after;                               /* from the packet that says "searching" to the next with samples */
} radio;

double radio_db(int mhz);
float radio_score(void), radio_tilt(void);
int radio_setup(int *fd), radio_switch(const char *action);
int hdz_start_decoder(int *pid, unsigned mhz), hdz_finish_decoder(int pid);
