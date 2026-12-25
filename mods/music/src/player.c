// SPDX-License-Identifier: AGPL-3.0-or-later
/* The list of songs, their order, and the thread that plays them on whatever headphones there are. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bt.h"
#include "music.h"
#include "player.h"
#include "tgc.h"
#include "usb.h"

#define BLOCK 1024                  /* frames: a Bluetooth packet's worth */
#define RING 32768                  /* what was sent last, for the picture of the sound; more than it is behind the ear */
#define BACK_S 3                    /* "previous" this far into a song starts it anew */

static struct {
    pthread_mutex_t mu;
    pthread_cond_t wake;
    pthread_t thread;
    int started, stop, change;      /* change: another song is to be opened */
    const char *folder[2];
    int folders, shuffle;
    songs_t list;
    int order[TG_MUSIC_SONGS_MAX], at, way;         /* way: 1 or -1, as the last step through the order went */
    player_view view;
    int16_t ring[RING];
    int64_t sent, sent_at;          /* frames, and when the last of them went out */
    int rate;
} p = { .mu = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void lock(void) { pthread_mutex_lock(&p.mu); }
static void unlock(void) { pthread_mutex_unlock(&p.mu); }

/* with the lock held: so far on (or back) in the order */
static void go(int by) {
    if (!p.list.n) return;
    p.at = (p.at + by + p.list.n) % p.list.n;
    p.way = by < 0 ? -1 : 1;
    p.change = 1;
    pthread_cond_signal(&p.wake);
}

static void halt(const char *why) {
    p.view.playing = 0;
    snprintf(p.view.why, sizeof p.view.why, "%s", why);
    if (why[0]) say("player: %s", why);
}

/* loudness goes with the logarithm: a straight scale would do nearly everything in its lowest tenth */
static float curve(int percent) {
    const float x = (float)percent / 100;
    return x * x * x;
}

/* both sides scaled from one gain to the next over the block, so that nothing clicks */
static void scale(int16_t *pcm, float from, float to) {
    for (int i = 0; i < BLOCK; i++) {
        const float g = from + (to - from) * (float)(i + 1) / BLOCK;
        pcm[2 * i] = (int16_t)((float)pcm[2 * i] * g);
        pcm[2 * i + 1] = (int16_t)((float)pcm[2 * i + 1] * g);
    }
}

/* The headphones to play on: what is plugged in, else the headset. 0 while one is still being connected, -1: none. */
static int find_output(int usb) {
    bt_view v;
    if (usb && usb_open() == 0) return PLAYER_USB;
    bt_look(&v);
    if (v.phase == BT_CONNECTED) return PLAYER_BT;
    return bt_waiting(&v) ? PLAYER_NOWHERE : -1;
}

/* the song the order points at; with the lock held, let go of while the card is read */
static song_t *open_song(song_t *old, int *failed) {
    char *path = strdup(p.list.path[p.order[p.at]]);
    const int rate = p.rate;
    p.change = 0;
    unlock();
    if (old) song_close(old);
    song_t *s = path ? song_open(path, rate) : NULL;
    free(path);
    lock();
    if (s) {
        *failed = 0;
        p.view.song = p.order[p.at];
        p.view.position = 0;
        p.view.length = song_length(s);
        snprintf(p.view.title, sizeof p.view.title, "%s", song_title(s));
        snprintf(p.view.artist, sizeof p.view.artist, "%s", song_artist(s));
    } else if (++*failed < p.list.n) {
        go(p.way);
    } else {
        *failed = 0;
        halt("No song can be read. Is the SD card in?");
    }
    return s;
}

static void *work(void *arg) {
    (void)arg;
    static int16_t pcm[2 * BLOCK];
    song_t *song = NULL;
    int out = PLAYER_NOWHERE, waited = 0, failed = 0, rate = 0;
    float gain = 0;                 /* of the block sent last: 0 is silence, where songs change and pauses begin */
    lock();
    while (!p.stop) {
        if (p.change && gain == 0) {
            song = open_song(song, &failed);
            rate = p.rate;
            continue;
        }
        if (!p.view.playing && gain == 0) {
            if (out == PLAYER_USB) usb_close();
            p.view.output = out = PLAYER_NOWHERE;
            waited = 0;
            pthread_cond_wait(&p.wake, &p.mu);
            continue;
        }
        if (!song) {                /* none could be read the last time; the card may be back */
            go(0);
            continue;
        }
        if (!out) {
            unlock();
            const int found = find_output(!waited);
            if (!found) usleep(100000);
            lock();
            waited = 1;
            if (found < 0) halt("");
            else if (found) p.view.output = out = found;
            continue;
        }
        bt_view v = { .volume = -1 };
        if (out == PLAYER_BT) bt_look(&v);
        if (v.volume >= 0) p.view.volume = v.volume;
        const float to = !p.view.playing || p.change ? 0 : v.volume >= 0 ? 1 : curve(p.view.volume);
        unlock();
        const int now = out == PLAYER_USB ? USB_RATE : bt_rate();
        if (now != rate) song_rate(song, rate = now);
        const int n = song_read(song, pcm, BLOCK);
        memset(pcm + 2 * n, 0, sizeof *pcm * 2 * (size_t)(BLOCK - n));
        lock();
        for (int i = 0; i < BLOCK; i++) p.ring[(p.sent + i) % RING] = (int16_t)((pcm[2 * i] + pcm[2 * i + 1]) / 2);
        unlock();
        scale(pcm, gain, to);
        const int lost = (out == PLAYER_USB ? usb_write(pcm, BLOCK) : bt_write(pcm, BLOCK)) < 0;
        lock();
        gain = to;
        p.rate = rate;
        p.sent += BLOCK;
        p.sent_at = tgc_mono_ms();
        p.view.position = song_position(song);
        if (p.view.length < p.view.position) p.view.length = p.view.position;
        if (lost) {
            if (out == PLAYER_USB) usb_close();
            out = PLAYER_NOWHERE;
            gain = 0;
            halt("");
        } else if (n < BLOCK && !p.change) {
            gain = 0;
            go(1);
        }
    }
    if (out == PLAYER_USB) usb_close();
    unlock();
    if (song) song_close(song);
    return NULL;
}

/* ---- for the rest of the program ------------------------------------------------------------------- */

int player_scan(int shuffle) {
    songs_t found = { .n = 0 };
    const int n = songs_scan(&found, p.folder, p.folders);
    lock();
    int same = n == p.list.n && shuffle == p.shuffle;
    for (int i = 0; same && i < n; i++) same = !strcmp(found.path[i], p.list.path[i]);
    if (same) {                     /* the order stays too, so that "previous" is what was heard before */
        unlock();
        songs_free(&found);
        return n;
    }
    p.shuffle = shuffle;
    char *now = p.list.n ? strdup(p.list.path[p.order[p.at]]) : NULL;
    songs_t old = p.list;
    p.list = found;
    int at = -1;
    for (int i = 0; i < n; i++) {
        p.order[i] = i;
        if (now && !strcmp(now, found.path[i])) at = i;
    }
    if (shuffle)
        for (int i = n - 1; i > 0; i--) {
            const int j = (int)arc4random_uniform((uint32_t)i + 1), t = p.order[i];
            p.order[i] = p.order[j];
            p.order[j] = t;
        }
    for (int i = 0; shuffle && at >= 0 && i < n; i++)
        if (p.order[i] == at) { at = i; break; }
    p.view.songs = n;
    if (at >= 0) {
        p.at = at;
        p.view.song = p.order[at];
    } else {                        /* a new list, or the song is no longer on it */
        halt("");
        p.view.title[0] = p.view.artist[0] = 0;
        p.view.position = p.view.length = 0;
        p.view.song = p.at = p.change = 0;
        go(0);
    }
    unlock();
    free(now);
    songs_free(&old);
    return n;
}

void player_start(const char *const *folders, int n, int volume) {
    for (p.folders = 0; p.folders < n && p.folders < 2; p.folders++) p.folder[p.folders] = folders[p.folders];
    p.rate = 44100;
    player_volume(volume);
    p.started = pthread_create(&p.thread, NULL, work, NULL) == 0;
}

void player_stop(void) {
    lock();
    p.stop = 1;
    pthread_cond_signal(&p.wake);
    unlock();
    if (p.started) pthread_join(p.thread, NULL);
}

void player_look(player_view *v) {
    bt_view bt;
    bt_look(&bt);
    lock();
    if (bt.volume >= 0 && p.view.output != PLAYER_USB) p.view.volume = bt.volume;
    *v = p.view;
    unlock();
}

void player_play(int on) {
    lock();
    p.view.playing = on && p.list.n;
    p.view.why[0] = 0;
    pthread_cond_signal(&p.wake);
    unlock();
}

void player_skip(int by) {
    lock();
    if (by < 0 && p.view.position > BACK_S) by = 0;
    go(by);
    unlock();
}

void player_pick(int song) {
    lock();
    for (int i = 0; i < p.list.n; i++)
        if (p.order[i] == song) {
            p.view.playing = 1;
            p.view.why[0] = 0;
            go(i - p.at);
        }
    unlock();
}

void player_volume(int percent) {
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    lock();
    p.view.volume = percent;
    unlock();
    bt_volume(percent);
}

void player_name(int song, char *out, size_t n) {
    lock();
    if (song >= 0 && song < p.list.n) song_name(p.list.path[song], out, n);
    else out[0] = 0;
    unlock();
}

int player_heard(int16_t *out, int n) {
    lock();
    /* on its way to the ear: what bt.c and usb.c send ahead, and a headset's own buffer (about that much again) */
    const int64_t behind = p.rate * (p.view.output == PLAYER_USB ? 50 : 300) / 1000;
    const int64_t end = p.sent + (tgc_mono_ms() - p.sent_at) * p.rate / 1000 - behind;
    for (int i = 0; i < n; i++) {
        const int64_t k = end - n + i;
        out[i] = k >= 0 && k < p.sent && k >= p.sent - RING ? p.ring[k % RING] : 0;
    }
    const int rate = p.rate;
    unlock();
    return rate;
}
