// SPDX-License-Identifier: AGPL-3.0-or-later
/* A frame's rows on their way from the equalizer to the picture thread while the
 * rest of the frame is still on the air, so that little is left to decode when its
 * last symbol arrives. The idea is fpvDROID's (native/radio/hdz_watch.h, strips).
 * The slots are picture.h's: a new frame replaces the one nobody has taken yet. */
#ifndef HDZ_STRIPS_H
#define HDZ_STRIPS_H
#include <pthread.h>
#include <string.h>
#include "hdz_mode.h"
#include "picture.h"

/* Rows handed over at a time: two of the decoder's runs, one for each of its threads */
enum { HDZ_STRIP_ROWS = 8 };

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    picture_queue_t queue;
    uint64_t        replaced;
    int             stop;
    /* the equalizer thread's: the frame under way, its slot and the rows copied so far */
    int             open, got;
    unsigned        in;
    struct {
        uint8_t          *cells;        /* HDZ_MAX_STREAM */
        const hdz_mode_t *mode;
        size_t            size;         /* cells that may be read */
        int               rows;         /* rows that may be decoded */
        int               whole, gone;  /* nothing more comes: all there, or given up on the way */
    } slot[PIC_SLOTS];
} strips_t;

/* mu held. A frame that never got its end (a fade, another mode) must not hold up the reader. */
static inline void strips_begin(strips_t *q, const hdz_mode_t *mode) {
    if (q->open) {
        if (q->queue.pending) q->queue.pending = 0;     /* not taken: not a picture that was replaced */
        else { q->slot[q->in].gone = 1; pthread_cond_signal(&q->cv); }
    }
    const unsigned s = q->in = picture_offer(&q->queue, &q->replaced);
    q->slot[s].mode = mode;
    q->slot[s].size = 0;
    q->slot[s].rows = q->slot[s].whole = q->slot[s].gone = 0;
    q->open = 1;
    q->got = 0;
}

/* The equalizer thread: a row of the frame under way. The cells are only valid during the call. */
static inline void strips_row(strips_t *q, int row, const uint8_t *cells, size_t n, const hdz_mode_t *mode) {
    if (!row) {
        pthread_mutex_lock(&q->mu);
        strips_begin(q, mode);
        pthread_mutex_unlock(&q->mu);
    } else if (!q->open || row != q->got || q->slot[q->in].mode != mode) return;    /* strips_whole takes it all */
    const unsigned s = q->in;
    memcpy(q->slot[s].cells + (size_t)row * n, cells, n);
    q->got = row + 1;
    if (q->got % HDZ_STRIP_ROWS) return;
    pthread_mutex_lock(&q->mu);
    q->slot[s].rows = q->got;
    q->slot[s].size = (size_t)q->got * n;
    pthread_cond_signal(&q->cv);
    pthread_mutex_unlock(&q->mu);
}

/* The equalizer thread: the frame is complete. Returns with mu held and the slot, for what goes
 * with the picture; strips_publish then hands it over. */
static inline unsigned strips_whole(strips_t *q, const uint8_t *cells, size_t n, const hdz_mode_t *mode) {
    const size_t row = hdz_mode_row_cells(mode);
    if (n > HDZ_MAX_STREAM) n = HDZ_MAX_STREAM;
    /* Fewer cells than were copied: those rows were an earlier frame's */
    if (!q->open || q->slot[q->in].mode != mode || (size_t)q->got * row > n) {
        pthread_mutex_lock(&q->mu);
        strips_begin(q, mode);
        pthread_mutex_unlock(&q->mu);
    }
    const unsigned s = q->in;
    const size_t have = (size_t)q->got * row;
    if (n > have) memcpy(q->slot[s].cells + have, cells + have, n - have);
    pthread_mutex_lock(&q->mu);
    q->slot[s].size = n;
    q->slot[s].rows = mode->rows;
    q->slot[s].whole = 1;
    q->open = 0;
    return s;
}

static inline void strips_publish(strips_t *q) {
    pthread_cond_signal(&q->cv);
    pthread_mutex_unlock(&q->mu);
}

/* The picture thread: the next frame's slot, its own until the next call. -1: stop. */
static inline int strips_take(strips_t *q) {
    pthread_mutex_lock(&q->mu);
    while (!q->queue.pending && !q->stop) pthread_cond_wait(&q->cv, &q->mu);
    const int s = q->stop ? -1 : (int)picture_take(&q->queue);
    pthread_mutex_unlock(&q->mu);
    return s;
}

/* The picture thread: waits for rows past `from`, or the frame's end. Returns how many rows can be
 * decoded, -1 if this frame will not be shown. */
static inline int strips_wait(strips_t *q, int s, int from, size_t *size, int *whole) {
    pthread_mutex_lock(&q->mu);
    while (q->slot[s].rows <= from && !q->slot[s].whole && !q->slot[s].gone && !q->stop)
        pthread_cond_wait(&q->cv, &q->mu);
    const int rows = q->slot[s].gone || q->stop ? -1 : q->slot[s].rows;
    *size = q->slot[s].size;
    *whole = q->slot[s].whole;
    pthread_mutex_unlock(&q->mu);
    return rows;
}

#endif
