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
    int stride, next;
} decode_job;

typedef struct {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    decode_job *pending;
    int running, active, stop;
} decoder;

/* Each macroblock row owns eight Y and four UV lines. Take short runs so
 * the picture thread can finish alone if the radio needs the other cores. */
static void decode_rows(decode_job *j) {
    const size_t rc = hdz_mode_row_cells(j->mode);
    const int rows = j->mode->rows;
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
        decode_job *j = d->pending;
        d->pending = NULL;
        d->active = 1;
        pthread_mutex_unlock(&d->mu);
        decode_rows(j);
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

static void decode_picture(decoder *d, const hdz_mode_t *mode, const uint8_t *cells, size_t size,
                           uint8_t *y, uint8_t *uv, int stride) {
    if (!d->running) {
        hdz_decode_frame_nv12(mode, cells, size, y, uv, stride);
        return;
    }
    decode_job j = { mode, cells, size, y, uv, stride, 0 };
    pthread_mutex_lock(&d->mu);
    d->pending = &j;
    pthread_cond_signal(&d->cv);
    pthread_mutex_unlock(&d->mu);
    decode_rows(&j);
    pthread_mutex_lock(&d->mu);
    d->pending = NULL;
    while (d->active) pthread_cond_wait(&d->cv, &d->mu);
    pthread_mutex_unlock(&d->mu);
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
