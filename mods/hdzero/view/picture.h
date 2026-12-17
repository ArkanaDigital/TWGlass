// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_PICTURE_H
#define HDZ_PICTURE_H
#include <stdint.h>

/* A single reader and writer, both under the picture mutex. Only the reader
 * switches slots. Bursts refresh the pending frame while it decodes the other. */
enum { PIC_SLOTS = 2 };
typedef struct { unsigned slot, pending; } picture_queue_t;

static inline unsigned picture_offer(picture_queue_t *q, uint64_t *replaced) {
    if (q->pending) ++*replaced;
    q->pending = 1;
    return q->slot;
}

static inline unsigned picture_take(picture_queue_t *q) {
    unsigned s = q->slot;
    q->slot ^= 1;
    q->pending = 0;
    return s;
}

/* A brief radio lock can occur before the first picture arrives. */
static inline int picture_live(int locked, uint64_t now, uint64_t last, uint64_t grace) {
    return locked && last && (last >= now || now - last < grace);
}
#endif
