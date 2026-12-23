// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_DECODE_H
#define HDZ_DECODE_H
#include <pthread.h>
#include "hdz_blocks.h"

typedef struct {
    const hdz_mode_t *mode;
    const uint8_t *cells;
    size_t size;
    uint8_t *y, *uv;
    int stride, next, end;
} decode_job;

typedef struct {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    void (*run)(void *);
    void *pending;                      /* the job run() takes its share of */
    int running, active, stop;
} decoder;

/* Each macroblock row owns eight Y and four UV lines. Take short runs so
 * the picture thread can finish alone if the radio needs the other cores. */
static void decode_rows(void *arg) {
    decode_job *j = arg;
    const size_t rc = hdz_mode_row_cells(j->mode);
    const int rows = j->end;
    for (;;) {
        int first = __atomic_fetch_add(&j->next, 4, __ATOMIC_RELAXED);
        if (first >= rows) return;
        for (int r = first; r < rows && r < first + 4; ++r) {
            const size_t off = (size_t)r * rc;
            const size_t n = off < j->size ? j->size - off : 0;
            hdz_decode_row_nv12(j->mode, j->cells + off, n < rc ? n : rc,
                                r, j->y, j->uv, j->stride);
        }
    }
}

static void *decode_helper(void *arg) {
    decoder *d = arg;
    pthread_mutex_lock(&d->mu);
    for (;;) {
        while (!d->pending && !d->stop) pthread_cond_wait(&d->cv, &d->mu);
        if (d->stop) break;
        void (*run)(void *) = d->run;
        void *job = d->pending;
        d->pending = NULL;
        d->active = 1;
        pthread_mutex_unlock(&d->mu);
        run(job);
        pthread_mutex_lock(&d->mu);
        d->active = 0;
        pthread_cond_signal(&d->cv);
    }
    pthread_mutex_unlock(&d->mu);
    return NULL;
}

static void decoder_start(decoder *d) {
    pthread_mutex_init(&d->mu, NULL);
    pthread_cond_init(&d->cv, NULL);
    d->running = pthread_create(&d->thread, NULL, decode_helper, d) == 0;
}

/* run() on both threads, each taking what is left of the job until there is no more. */
static void decoder_share(decoder *d, void (*run)(void *), void *job) {
    if (!d->running) {
        run(job);
        return;
    }
    pthread_mutex_lock(&d->mu);
    d->run = run;
    d->pending = job;
    pthread_cond_signal(&d->cv);
    pthread_mutex_unlock(&d->mu);
    run(job);
    pthread_mutex_lock(&d->mu);
    d->pending = NULL;
    while (d->active) pthread_cond_wait(&d->cv, &d->mu);
    pthread_mutex_unlock(&d->mu);
}

/* Rows [first, end) of a picture. A single run has nothing to share with the helper. */
static void decode_part(decoder *d, const hdz_mode_t *mode, const uint8_t *cells, size_t size,
                        int first, int end, uint8_t *y, uint8_t *uv, int stride) {
    decode_job j = { mode, cells, size, y, uv, stride, first, end };
    if (end - first <= 4) decode_rows(&j);
    else decoder_share(d, decode_rows, &j);
}

static inline void decode_picture(decoder *d, const hdz_mode_t *mode, const uint8_t *cells, size_t size,
                                  uint8_t *y, uint8_t *uv, int stride) {
    decode_part(d, mode, cells, size, 0, mode->rows, y, uv, stride);
}

static void decoder_stop(decoder *d) {
    if (d->running) {
        pthread_mutex_lock(&d->mu);
        d->stop = 1;
        pthread_cond_signal(&d->cv);
        pthread_mutex_unlock(&d->mu);
        pthread_join(d->thread, NULL);
    }
    pthread_cond_destroy(&d->cv);
    pthread_mutex_destroy(&d->mu);
}
#endif
