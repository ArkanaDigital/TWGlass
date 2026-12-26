// SPDX-License-Identifier: AGPL-3.0-or-later
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "film_decoder.h"
#include "film_play.h"
#include "film_sound.h"
#include "tgc.h"

#define SECOND 1000000
#ifdef TG_MUSIC_N3
#define AHEAD_BYTES (4u << 20)      /* 38 MB were free there during a film, and this can become four times as much */
#else
#define AHEAD_BYTES (12u << 20)     /* of pictures read ahead: a second of the goggles' own 100 Mbit/s recordings */
#endif
#define AHEAD_PACKETS 64
#define OVERDUE (3 * SECOND)        /* how far the pictures in a file may be ahead of their sound */
#define PUSHES 8                    /* packets behind the last one, for the pictures still in the decoder */
#define LEAD 35                     /* ms before its time that a picture is made ready: enlarging one takes up to 26 */
#ifndef PATIENCE
#define PATIENCE 8000               /* ms for the first picture after a jump */
#endif

typedef struct packet { struct packet *next; film_packet p; uint8_t data[]; } packet;
typedef struct { packet *first, *last; _Atomic int n; size_t bytes; } queue;

static film_link *link_;
static const film_track *track;
static int tracks, video, fixed;
static float bars[PLAY_BARS];

/* between the two threads */
static struct {
    pthread_mutex_t mu;
    uint32_t asked;                 /* jumps, and the last one: */
    int64_t target;
    int way;                        /* 0: exactly there, and on; 1, -1: the key picture after or before, alone */
    uint32_t done;                  /* how many of them the worker has made, and where the last one led: */
    uint32_t part;                  /* as in the link */
    int64_t start, base;            /* its first frame of sound, and what time that is */
    int rate;
    uint32_t seen;                  /* the part whose first picture is on the screen: the sound may begin */
    int fed, got;                   /* its pictures: packets given to the decoder, and those that came out of it */
    int64_t end;                    /* when all of it has been heard; -1: not known yet */
    const char *trouble;
    subtitles *text[FILM_TRACKS], *beside, *shown;
} s = { .mu = PTHREAD_MUTEX_INITIALIZER, .end = -1 };

static void lock(void) { pthread_mutex_lock(&s.mu); }
static void unlock(void) { pthread_mutex_unlock(&s.mu); }

/* a picture's packet goes through the decoder with this: the part it belongs to and its time */
static int64_t tag_of(uint32_t part, int64_t us) {
    const int64_t most = (INT64_C(1) << 47) - 1;
    return (int64_t)((uint64_t)(part & 0xffff) << 48 | (uint64_t)((us > most ? most : us < -most ? -most : us) + most));
}
static uint32_t part_of(int64_t tag) { return (uint32_t)((uint64_t)tag >> 48); }
static int64_t time_of(int64_t tag) { return (tag & 0xffffffffffff) - ((INT64_C(1) << 47) - 1); }

/* ---- the worker ---------------------------------------------------------------------------------------------- */

static struct {
    film_file *f;
    queue video, sound;
    packet *key;                    /* the last key picture's */
    int alone;                      /* nothing has gone into the decoder since */
    int hear, scan, pushes;
    int full;                       /* of sound: minutes of it without a picture between them */
    _Atomic int eof;
    int64_t push_at, front;         /* front: the end of the last picture that was read */
    const int16_t *pcm;             /* decoded, but not in the ring yet, and the silence that comes before it */
    int64_t pcm_n, gap, ends;       /* ends: the film's time after the last packet of sound */
    film_stamp stamp;
} w;

static int push(queue *q, const film_packet *p) {
    packet *k = malloc(sizeof *k + p->size);
    if (!k) return -1;
    k->next = NULL;
    k->p = *p;
    memcpy(k->data, p->data, p->size);
    k->p.data = k->data;
    if (q->first) q->last->next = k; else q->first = k;
    q->last = k;
    q->n++;
    q->bytes += p->size;
    return 0;
}

static packet *pop(queue *q) {
    packet *k = q->first;
    q->first = k->next;
    q->n--;
    q->bytes -= k->p.size;
    return k;
}

static void drain(queue *q) { while (q->first) free(pop(q)); }

static void trouble(const char *why) {
    lock();
    if (!s.trouble) s.trouble = why;
    unlock();
}

static void put(const int16_t *pcm, int64_t n) {        /* NULL: silence */
    static const int16_t none[2];
    int64_t at = atomic_load(&link_->wrote);
    for (int64_t i = 0; i < n; i++, at++) memcpy(link_->ring[at % FILM_RING], pcm ? pcm + 2 * i : none, 4);
    atomic_store(&link_->wrote, at);
}

static int jump_turn(void) {
    lock();
    const uint32_t asked = s.asked;
    const int64_t target = s.target;
    const int way = s.way;
    unlock();
    if (asked == s.done) return 0;
    const int64_t start = atomic_load(&link_->wrote);
    atomic_store(&link_->start, start);                 /* what is still in the ring is passed over from now on */
    const uint32_t part = atomic_fetch_add(&link_->part, 1) + 1;
    atomic_thread_fence(memory_order_release);          /* the player is to see that before its frames are written over */
    drain(&w.video);
    drain(&w.sound);
    const int64_t key = fixed ? 0 : film_seek(w.f, target, way > 0);
    film_sound_jump();
    w.scan = way;
    w.eof = 0;
    w.pushes = 0;
    w.pcm_n = w.gap = 0;
    lock();
    s.part = part;
    s.start = start;
    s.base = w.front = way ? key : target;
    s.fed = s.got = 0;
    s.end = -1;
    s.done = asked;
    unlock();
    return 1;
}

static int read_turn(void) {
    film_packet p;
    const size_t most = w.hear < 0 || w.sound.n ? AHEAD_BYTES : 4 * AHEAD_BYTES;
    w.full = w.sound.bytes > AHEAD_BYTES;
    if (w.eof || w.full || w.video.bytes > most || (w.video.n >= AHEAD_PACKETS && (w.hear < 0 || w.sound.n >= 8))) return 0;
    const int r = film_next(w.f, &p);
    if (r < 0) trouble(film_waits() ? "Your phone has stopped sending the film." : "The film cannot be read any more. Is the card or drive in?");
    if (r <= 0) return w.eof = 1;
    const int kind = track[p.track].kind;
    if (kind == TRACK_TEXT) {
        lock();
        subtitles_add(s.text[p.track], track[p.track].codec, &p);
        unlock();
    } else if (p.track == video) {
        if (p.us + p.lasts > w.front) w.front = p.us + p.lasts;
        push(&w.video, &p);
        w.eof = w.scan != 0;                            /* that one is all a scan wants */
    } else if (kind == TRACK_SOUND && !w.scan) push(&w.sound, &p);
    return 1;
}

static int picture_turn(void) {
    const int64_t now = tgc_mono_ms();
    if (w.video.first) {
        const film_packet *p = &w.video.first->p;
        const int r = decoder_feed(p->data, p->size, tag_of(s.part, p->us));
        if (r < 0) trouble("The goggles' decoder has given up. Open the film again.");
        if (r <= 0) return 0;
        lock();
        s.fed++;
        unlock();
        packet *k = pop(&w.video);
        w.pushes = 0;
        w.alone = k->p.key;
        if (!w.alone) { free(k); return 1; }
        free(w.key);
        w.key = k;
        return 1;
    }
    /* The last pictures leave the decoder only when others come: a key picture once more, for no part of the film. Where
     * more may follow, that must not come between a picture and the one it builds on. */
    lock();
    const int missing = s.got < s.fed;
    unlock();
    if (!(w.eof || (w.full && w.alone)) || !w.key || !missing || now < w.push_at) return 0;
    if (w.pushes < PUSHES) {
        if (decoder_feed(w.key->p.data, w.key->p.size, tag_of(0, w.key->p.us)) > 0) w.pushes++;
        w.push_at = now + (w.pushes < PUSHES ? 10 : 500);
        return 1;
    }
    if (w.eof) {                    /* what is still missing never comes: after a jump the decoder drops what builds on pictures before it */
        lock();
        s.fed = s.got;
        unlock();
    }
    return 0;
}

static int sound_turn(void) {
    const int64_t here = atomic_load(&link_->wrote) - s.start;
    film_get_stamp(link_, &w.stamp);
    const int64_t taken = w.stamp.part == s.part ? w.stamp.read - s.start : 0, room = FILM_RING - here + taken;
    lock();
    const int seen = s.seen == s.part;
    unlock();
    if (w.scan || !seen || room < 256) return 0;
    if (w.gap > 0) {
        const int64_t n = w.gap < room ? w.gap : room;
        put(NULL, n);
        w.gap -= n;
        return 1;
    }
    if (w.pcm_n > 0) {
        const int64_t n = w.pcm_n < room ? w.pcm_n : room;
        put(w.pcm, n);
        w.pcm += 2 * n;
        w.pcm_n -= n;
        return 1;
    }
    if (!w.sound.first) {
        /* silence for as long as there are pictures; while more sound may come, only where it is long overdue */
        const int64_t until = w.front - (w.hear >= 0 && !w.eof ? OVERDUE : 0);
        w.gap = (until - s.base) * s.rate / SECOND - here;
        if (w.gap > 0) return 1;
        if (!w.eof) return 0;
        lock();
        if (s.end < 0) s.end = s.base + here * SECOND / s.rate;
        unlock();
        w.gap = s.rate;             /* silence behind it: the player tells how far it is only while it takes sound */
        return 1;
    }
    int rate = 0;
    packet *k = pop(&w.sound);
    w.pcm_n = film_sound_decode(k->p.data, k->p.size, &w.pcm, &rate);
    if (w.pcm_n > 0 && rate != s.rate) {                /* so far it was silence, at a rate that was a guess: it is as late as it was */
        lock();
        s.base += taken * SECOND / s.rate - taken * SECOND / rate;
        s.rate = rate;
        unlock();
        atomic_store(&link_->rate, rate);
    }
    if (k->p.us == FILM_GOES_ON) k->p.us = w.ends;
    w.ends = k->p.us + (w.pcm_n > 0 ? w.pcm_n * SECOND / rate : 0);
    if (w.pcm_n > 0) {
        /* where its time says, when that is more than a shade off; right at the start exactly */
        const int64_t off = (k->p.us - s.base) * rate / SECOND - here, slack = here ? rate / 20 : 0;
        if (off > slack) w.gap = off;
        if (off < -slack) {
            const int64_t skip = -off < w.pcm_n ? -off : w.pcm_n;
            w.pcm += 2 * skip;
            w.pcm_n -= skip;
        }
    }
    free(k);
    return 1;
}

static void *work(void *arg) {
    (void)arg;
    for (;;) {
        int moved = jump_turn();
        moved |= sound_turn();
        moved |= picture_turn();
        moved |= read_turn();
        if (!moved) usleep(4000);
    }
    return NULL;
}

/* ---- the thread that draws ------------------------------------------------------------------------------------- */

static struct {
    uint32_t part;
    int64_t at, now, since;         /* the film's time; when it was that; what the player told before is of no use */
    int64_t fine;                   /* when there was a picture last, or nothing to make one of */
    int playing;
    int stands;                     /* until what is heard has come up to the picture */
    int hunting;                    /* for this part's first picture */
    int delay;
    film_frame shown, held, next;   /* held: while hunting, the last one before the place */
    int has_shown, has_held, has_next;
    film_stamp stamp;
} c;

/* the film's time that has reached the ear; 0: not known */
static int heard(int64_t now, int64_t start, int64_t base, int rate, int64_t *us) {
    film_get_stamp(link_, &c.stamp);
    if (c.stamp.part != c.part || c.stamp.at < c.since) return 0;
    int64_t frames = c.stamp.read + (now - c.stamp.at - c.stamp.behind) * rate / 1000;
    if (frames > c.stamp.read) frames = c.stamp.read;
    *us = base + (frames - start) * SECOND / rate - c.delay * 1000;
    return 1;
}

static void clock_turn(int64_t now, int64_t passed, int64_t ear) {
    const int64_t off = ear - c.at - (c.stands ? 0 : passed);
    if (off > SECOND / 2) c.at = ear;
    else if (!c.stands && off > -SECOND / 10) {         /* at its own even pace, drawn to the sound a little */
        const int64_t most = passed / 10;
        c.at += passed + (off > most ? most : off < -most ? -most : off);
    }
    if (off >= 0) c.stands = 0;
    c.now = now;
}

static int next_picture(void) {
    while (!c.has_next && decoder_take(&c.next)) {
        if (part_of(c.next.tag) != (c.part & 0xffff)) { decoder_give(&c.next); continue; }
        lock();
        s.got++;
        unlock();
        c.has_next = 1;
    }
    return c.has_next;
}

static void show(film_frame f, play_view *v, int64_t due) {
    if (c.has_shown) decoder_give(&c.shown);
    c.shown = f;
    c.has_shown = v->fresh = 1;
    v->due = due;
}

/* After a jump: the last picture at or before the place, which is known by the one behind it. */
static void hunt(play_view *v, int all) {
    while (next_picture() && time_of(c.next.tag) <= c.at) {
        if (c.has_held) decoder_give(&c.held);
        c.held = c.next;
        c.has_held = 1;
        c.has_next = 0;
    }
    if (!c.has_held && c.has_next) { c.held = c.next; c.has_held = 1; c.has_next = 0; }     /* it begins later */
    else if (!c.has_held || !(c.has_next || all || time_of(c.held.tag) > c.at - 5000)) return;
    show(c.held, v, 0);
    c.has_held = c.hunting = 0;
    c.stands = 1;
    lock();
    s.seen = c.part;
    unlock();
}

void play_turn(play_view *v) {
    const int64_t now = tgc_mono_ms();
    lock();
    const int going = s.asked == s.done, all = s.fed && s.got == s.fed && w.eof, way = s.way;
    const int64_t start = s.start, base = s.base, end = s.end, target = s.target;
    const uint32_t part = s.part;
    const int rate = s.rate;
    v->trouble = s.trouble;
    unlock();
    const int64_t passed = (now - c.now) * 1000;
    const int playing = atomic_load(&link_->state) == FILM_PLAYING;
    c.now = now;
    v->fresh = v->over = 0;
    v->due = 0;
    v->rest = 100;
    if (going && c.part != part) {
        if (c.has_next) decoder_give(&c.next);
        if (c.has_held) decoder_give(&c.held);
        c.has_next = c.has_held = 0;
        c.part = part;
        c.at = base;
        c.hunting = 1;
        c.since = now;
    }
    if (playing != c.playing) {
        c.playing = playing;
        c.stands = 1;
        c.since = now;
    }
    if (!going) {
        c.at = way ? c.at : target;                     /* a scan's place is known when its picture is found */
        v->rest = 5;
    } else if (c.hunting) {
        hunt(v, all);
        v->rest = 3;
        if (film_waits()) c.since = now;                /* the file's fault, not the decoder's */
        if (c.hunting && now - c.since > PATIENCE && !v->trouble) v->trouble = "The goggles' decoder does not get on with this film.";
    } else {
        int64_t ear;
        const int known = playing && heard(now, start, base, rate, &ear);
        if (known) clock_turn(now, passed, ear);
        const int runs = known && !c.stands;
        film_frame best;
        int has = 0;
        /* the next one a little ahead of its time, or, late, the last one whose time has come */
        while (next_picture() && time_of(c.next.tag) <= (has ? c.at : c.at + (runs ? LEAD * 1000 : 0))) {
            if (has) decoder_give(&best);
            best = c.next;
            has = 1;
            c.has_next = 0;
        }
        if (has) show(best, v, now + (time_of(best.tag) - c.at) / 1000);
        if (playing) v->rest = 10;
        if (runs && c.has_next) {
            const int64_t left = (time_of(c.next.tag) - c.at) / 1000 - LEAD;
            v->rest = left < 1 ? 1 : left > 50 ? 50 : (int)left;
        }
        v->over = end >= 0 && known && ear >= end - c.delay * 1000 - 30000;
    }
    v->searching = !going || c.hunting;
    if (v->fresh || c.has_next || v->searching || !playing || !w.video.n) c.fine = now;
    else if (now - c.fine > PATIENCE && !v->trouble) v->trouble = "The goggles' decoder has given up. Open the film again.";
    v->at = c.at;
    v->length = film_length(w.f);
    v->picture = c.has_shown ? &c.shown.p : NULL;
}

/* ---- from outside ------------------------------------------------------------------------------------------------ */

int play_open(const char *path, int64_t at, film_link *link, const char **why) {
    film_packet p;
    pthread_t thread;
    if (!(w.f = film_open(path, why))) return -1;
    tracks = film_tracks(w.f, &track);
    for (video = 0; video < tracks && (track[video].kind != TRACK_VIDEO || !track[video].codec); video++) { }
    if (video == tracks) {
        *why = "The goggles can only decode H.264 and H.265 films. Convert this one.";
        return -1;
    }
    *why = "This film has no pictures.";
    do if (film_next(w.f, &p) <= 0) return -1; while (p.track != video);
    if (decoder_open(track[video].codec, p.data, p.size, track[video].turn, why) < 0) return -1;
    film_shape(w.f, bars, PLAY_BARS);
    if ((fixed = film_seek(w.f, 0, 0) < 0)) {           /* from its start then, where only opening it leads */
        film_close(w.f);
        if (!(w.f = film_open(path, why))) return -1;
        tracks = film_tracks(w.f, &track);
    }
    w.hear = -1;
    for (int i = tracks - 1; i >= 0; i--) {
        if (track[i].kind == TRACK_SOUND && track[i].codec) w.hear = i;
        if (track[i].kind == TRACK_TEXT && track[i].codec) s.text[i] = subtitles_read(NULL);
    }
    if (w.hear >= 0 && film_sound_open(&track[w.hear]) < 0) w.hear = -1;
    film_hear(w.f, w.hear);
    link_ = link;
    atomic_store(&link->rate, s.rate = 48000);          /* until its sound tells */
    const int64_t length = film_length(w.f);            /* a place beyond it was noted for another film of this name */
    s.target = fixed || (length && at >= length) ? 0 : at;
    s.asked = 1;
    *why = "The goggles have too little memory left for this film.";
    return pthread_create(&thread, NULL, work, NULL) ? -1 : 0;
}

int play_tracks(const film_track **t) { *t = track; return tracks; }
int play_sound(void) { return w.hear; }
const float *play_bars(void) { return bars; }
int play_fixed(void) { return fixed; }
void play_delay(int ms) { c.delay = ms; }

void play_size(int *width, int *height, int *shape_w, int *shape_h) {
    decoder_size(width, height);
    *shape_w = track[video].w;
    *shape_h = track[video].h;
    /* a file that says nothing, or nonsense */
    const double odd = *shape_h > 0 ? (double)*shape_w * *height / *shape_h / *width : 0;
    if (odd < .6 || odd > 2.5) { *shape_w = *width; *shape_h = *height; }
}

static void ask(int64_t us, int way) {
    const int64_t last = film_length(w.f) - SECOND / 2;
    if (us > last && last > 0) us = last;
    lock();
    s.target = us < 0 ? 0 : us;
    s.way = way;
    s.asked++;
    unlock();
}

void play_jump(int64_t us) { ask(us, 0); }
void play_scan(int64_t us, int way) { ask(us, way); }

int play_subtitles(int which, const char *file) {
    subtitles *beside = file ? subtitles_read(file) : NULL;
    lock();
    subtitles *old = s.beside;
    s.beside = beside;
    s.shown = file ? beside : which >= 0 ? s.text[which] : NULL;
    unlock();
    if (old) subtitles_free(old);
    return file && !beside ? -1 : 0;
}

void play_text(char out[SUBTITLE_TEXT]) {
    lock();
    const char *t = s.shown ? subtitles_at(s.shown, c.at) : "";
    size_t n = strlen(t);
    if (n >= SUBTITLE_TEXT) n = SUBTITLE_TEXT - 1;
    memcpy(out, t, n);
    out[n] = 0;
    unlock();
}

int play_foreign(void) {
    lock();
    const int is = s.shown && subtitles_foreign(s.shown);
    unlock();
    return is;
}
