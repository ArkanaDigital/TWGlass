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
#define FILM_BLOCK 256              /* frames of a film taken at once */
#define FILM_WAIT_S 8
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
    film_link *film;
    uint32_t part;                  /* of the film's sound, and the next frame of it */
    int64_t read;
    int in_film;                    /* the thread is at it */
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

/* ms on its way to the ear: what bt.c and usb.c send ahead, and a headset's own buffer (about that much again) */
static int behind(int out) { return out == PLAYER_USB ? 50 : out == PLAYER_BT ? 300 : 0; }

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
        halt("No song can be read. Is the card or drive in?");
    }
    return s;
}

/* a film's next frames; few at a time, as it is told how far they have been taken */
static int from_film(void *user, int16_t *pcm, int *hz) {
    film_link *l = user;
    const uint32_t part = atomic_load(&l->part);
    if (part != p.part) {
        p.part = part;
        p.read = atomic_load(&l->start);
    }
    int64_t n = atomic_load(&l->wrote) - p.read;
    if (n > FILM_BLOCK) n = FILM_BLOCK;
    /* a film's process may go wrong in any way: whatever it says, nothing outside the ring is read */
    for (int i = 0; i < n; i++) memcpy(pcm + 2 * i, l->ring[(uint64_t)(p.read + i) % FILM_RING], 4);
    atomic_thread_fence(memory_order_acquire);
    if (atomic_load(&l->part) != part) n = 0;           /* a jump meanwhile, and they may have been written over */
    if (n > 0) p.read += n;
    const int rate = atomic_load(&l->rate);
    *hz = rate < 8000 || rate > 96000 ? USB_RATE : rate;
    return n > 0 ? (int)n : 0;
}

/* what the film's screen asks for and shows of the headphones; out: those it was heard on last */
static bt_view film_turn(film_link *l, int out) {
    bt_view v;
    char name[sizeof l->name];
    const int louder = atomic_exchange(&l->louder, 0);
    player_view now;
    player_look(&now);
    if (louder) player_volume(now.volume + louder);
    bt_look(&v);
    const int bt = out != PLAYER_USB && v.phase == BT_CONNECTED;
    snprintf(name, sizeof name, "%s", out == PLAYER_USB ? "USB-C" : bt ? v.name : "");
    if (strcmp(name, l->name)) memcpy(l->name, name, sizeof name);
    atomic_store(&l->volume, now.volume);
    atomic_store(&l->charge, bt ? bt_charge(&v) : 0);
    if (out != PLAYER_BT) v.volume = -1;
    return v;
}

/* With the lock held: the sound of a film until it ends, on the headphones there are. Without any it is taken as fast
 * as it would be heard, for the picture goes by it, and every second a headset is looked for. */
static void film(int16_t *pcm) {
    film_link *l = p.film;
    int rate = USB_RATE, out = PLAYER_NOWHERE, last = out;      /* last: while it is paused, too */
    song_t *s = song_from(from_film, l, rate);
    int64_t look = 0, begun = 0, taken = 0;
    float gain = 0;
    int waited = 0;
    if (!s) {                       /* no memory now: the film stands until there is some */
        unlock();
        usleep(100000);
        lock();
        return;
    }
    p.in_film = 1;
    p.part = atomic_load(&l->part) - 1;
    while (p.film == l && !p.stop) {
        const int volume = p.view.volume;
        unlock();
        const bt_view v = film_turn(l, last);
        const int64_t now = tgc_mono_ms();
        const int playing = atomic_load(&l->state) == FILM_PLAYING;
        if (!playing && gain == 0) {
            if (out == PLAYER_USB) usb_close();
            out = PLAYER_NOWHERE;
            look = 0;
            usleep(5000);
            lock();
            continue;
        }
        if (!out && now >= look) {
            const int found = find_output(!look);
            last = out = found > 0 ? found : PLAYER_NOWHERE;
            look = now + 1000;
            /* one that is on its way as the film begins is waited for; later on it goes without */
            atomic_store(&l->waits, !found && waited < FILM_WAIT_S);
            if (l->waits) {
                waited++;
                usleep(1000000);
                lock();
                continue;
            }
            waited = FILM_WAIT_S;
        }
        const float to = !playing ? 0 : v.volume >= 0 ? 1 : curve(volume);
        song_rate(s, rate = out == PLAYER_BT ? bt_rate() : USB_RATE);
        const int n = song_read(s, pcm, BLOCK);
        memset(pcm + 2 * n, 0, sizeof *pcm * 2 * (size_t)(BLOCK - n));
        scale(pcm, gain, to);
        gain = to;
        int lost = 0;
        if (out) lost = (out == PLAYER_USB ? usb_write(pcm, BLOCK) : bt_write(pcm, BLOCK)) < 0;
        else {
            if (now - begun - taken * 1000 / rate > 100) { begun = now; taken = 0; }
            taken += BLOCK;
            const int64_t due = begun + taken * 1000 / rate;
            if (due > now) usleep((useconds_t)(due - now) * 1000);
        }
        /* none after silence: what was sent last is then heard to its end */
        if (n) film_put_stamp(l, (film_stamp){ p.part, p.read, tgc_mono_ms(), behind(out) });
        if (lost) {                 /* taken off, or its case is closed: the film waits */
            if (out == PLAYER_USB) usb_close();
            last = out = PLAYER_NOWHERE;
            gain = 0;
            look = 0;
            atomic_store(&l->state, FILM_PAUSED);
        }
        lock();
        p.view.output = out;
    }
    if (out == PLAYER_USB) usb_close();
    p.view.output = PLAYER_NOWHERE;
    p.in_film = 0;
    song_close(s);
    pthread_cond_broadcast(&p.wake);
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
            if (p.film) film(pcm);
            else pthread_cond_wait(&p.wake, &p.mu);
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
    const int n = songs_scan(&found, p.folder, p.folders, SONG_ENDINGS);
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
    if (p.film) v->playing = atomic_load(&p.film->state) == FILM_PLAYING;
    unlock();
}

void player_film(film_link *l) {
    lock();
    p.film = l;
    if (l) p.view.playing = 0;
    pthread_cond_broadcast(&p.wake);
    while (!l && p.in_film) pthread_cond_wait(&p.wake, &p.mu);
    unlock();
}

void player_play(int on) {
    lock();
    if (p.film) atomic_store(&p.film->state, on ? FILM_PLAYING : FILM_PAUSED);
    p.view.playing = on && p.list.n && !p.film;
    p.view.why[0] = 0;
    pthread_cond_signal(&p.wake);
    unlock();
}

void player_skip(int by) {
    lock();
    if (p.film) atomic_fetch_add(&p.film->skips, by);
    else go(by < 0 && p.view.position > BACK_S ? 0 : by);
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
    const int64_t end = p.sent + (tgc_mono_ms() - p.sent_at - behind(p.view.output)) * p.rate / 1000;
    for (int i = 0; i < n; i++) {
        const int64_t k = end - n + i;
        out[i] = k >= 0 && k < p.sent && k >= p.sent - RING ? p.ring[k % RING] : 0;
    }
    const int rate = p.rate;
    unlock();
    return rate;
}
