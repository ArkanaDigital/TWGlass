// SPDX-License-Identifier: AGPL-3.0-or-later
/* Compile against the pinned receiver. Frames arrive row by row while they are
 * decoded; every picture that comes out must equal the serial decoder's. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../view/decode.h"
#include "../view/strips.h"

enum { FRAMES = 240, SLOW = 7 };
typedef struct { int id; size_t n; const hdz_mode_t *mode; } frame_t;

static strips_t Q = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static frame_t with[PIC_SLOTS];             /* goes with the picture, as the OSD does */
static unsigned shown, early;

static void fill(uint8_t *cells, int id) {
    for (size_t i = 0; i < HDZ_MAX_STREAM; ++i) cells[i] = (uint8_t)((i * 31 + i / 41) ^ (size_t)(id * 73 + 5));
}

static void send_rows(const uint8_t *cells, const hdz_mode_t *m, int from, int to) {
    const size_t rc = hdz_mode_row_cells(m);
    for (int r = from; r < to; ++r) strips_row(&Q, r, cells + (size_t)r * rc, rc, m);
}

static void send_end(const uint8_t *cells, size_t n, const hdz_mode_t *m, int id) {
    const unsigned s = strips_whole(&Q, cells, n, m);
    with[s] = (frame_t){ id, n, m };
    strips_publish(&Q);
}

static void *reader(void *arg) {
    (void)arg;
    const size_t luma = (size_t)HDZ_MAX_W * HDZ_MAX_H, size = luma + luma / 2;
    uint8_t *cells = malloc(HDZ_MAX_STREAM), *a = calloc(1, size), *b = calloc(1, size);
    assert(cells && a && b);
    decoder d = {0};
    decoder_start(&d);
    for (int s, last = -1; (s = strips_take(&Q)) >= 0;) {
        const hdz_mode_t *m = Q.slot[s].mode;
        int row = 0;
        for (int whole = 0; !whole && row >= 0;) {
            size_t n;
            const int first = row;
            row = strips_wait(&Q, s, first, &n, &whole);
            if (row > first && !whole) ++early;
            if (row > first) decode_part(&d, m, Q.slot[s].cells, n, first, row, a, a + luma, HDZ_MAX_W);
        }
        if (row < 0) continue;
        const frame_t f = with[s];
        assert(f.id > last && f.mode == m && row == m->rows);       /* in order, none twice */
        assert(f.id % 5 != 3);                                      /* never one that had no end */
        last = f.id;
        fill(cells, f.id);
        hdz_decode_frame_nv12(m, cells, f.n, b, b + luma, HDZ_MAX_W);
        for (int y = 0; y < m->h; ++y) {
            assert(!memcmp(a + (size_t)y * HDZ_MAX_W, b + (size_t)y * HDZ_MAX_W, (size_t)m->w));
            if (y < m->h / 2)
                assert(!memcmp(a + luma + (size_t)y * HDZ_MAX_W, b + luma + (size_t)y * HDZ_MAX_W, (size_t)m->w));
        }
        __atomic_fetch_add(&shown, 1, __ATOMIC_RELAXED);
        if (f.id % SLOW == 0) usleep(20000);                        /* let frames pile up */
    }
    decoder_stop(&d);
    free(cells); free(a); free(b);
    return NULL;
}

/* One thread, step by step: what the reader finds */
static void check_steps(void) {
    uint8_t *cells = malloc(HDZ_MAX_STREAM);
    assert(cells);
    const hdz_mode_t *m = HDZ_MODES[4], *other = HDZ_MODES[0];
    size_t n;
    int whole;
    fill(cells, 0);
    send_rows(cells, m, 0, HDZ_STRIP_ROWS + 1);                     /* one strip and a row of the next */
    int s = strips_take(&Q);
    assert(strips_wait(&Q, s, 0, &n, &whole) == HDZ_STRIP_ROWS && !whole && n == HDZ_STRIP_ROWS * hdz_mode_row_cells(m));
    send_rows(cells, m, 0, 3);                                      /* a new frame: the taken one never ends */
    assert(strips_wait(&Q, s, HDZ_STRIP_ROWS, &n, &whole) == -1);
    send_rows(cells, other, 0, 3);                                  /* nor does this one, which nobody took */
    assert(Q.queue.pending && Q.replaced == 0);
    send_end(cells, hdz_mode_stream(other) - 5, other, 0);
    assert((s = strips_take(&Q)) >= 0 && Q.slot[s].mode == other);
    assert(strips_wait(&Q, s, 0, &n, &whole) == other->rows && whole && n == hdz_mode_stream(other) - 5);
    send_end(cells, hdz_mode_stream(m), m, 0);                      /* the end alone, twice: the later one counts */
    send_end(cells, hdz_mode_stream(m), m, 0);
    assert(Q.replaced == 1);
    assert((s = strips_take(&Q)) >= 0 && strips_wait(&Q, s, 0, &n, &whole) == m->rows && whole);
    assert(!memcmp(Q.slot[s].cells, cells, n));
    free(cells);
}

int main(void) {
    hdz_blocks_init();
    for (int s = 0; s < PIC_SLOTS; ++s) assert((Q.slot[s].cells = malloc(HDZ_MAX_STREAM)));
    check_steps();
    pthread_t th;
    assert(!pthread_create(&th, NULL, reader, NULL));
    uint8_t *cells = malloc(HDZ_MAX_STREAM);
    assert(cells);
    for (int id = 1; id <= FRAMES; ++id) {
        const hdz_mode_t *m = HDZ_MODES[(id / 40) % HDZ_NUM_MODES];
        fill(cells, id);
        for (int r = 0; r < m->rows; r += HDZ_STRIP_ROWS) {
            send_rows(cells, m, r, r + HDZ_STRIP_ROWS < m->rows ? r + HDZ_STRIP_ROWS : m->rows);
            if (id % 3) usleep(200);                                /* the air is slower than the decoder */
            if (id % 5 == 3 && r >= m->rows / 2) break;             /* a fade */
        }
        if (id % 5 != 3) send_end(cells, hdz_mode_stream(m), m, id);
        memset(cells, 0xee, HDZ_MAX_STREAM);                        /* only valid during the calls */
    }
    usleep(200000);
    pthread_mutex_lock(&Q.mu);
    Q.stop = 1;
    pthread_cond_signal(&Q.cv);
    pthread_mutex_unlock(&Q.mu);
    pthread_join(th, NULL);
    printf("%u pictures, %u strips decoded early, %llu replaced\n", shown, early, (unsigned long long)Q.replaced);
    assert(shown > FRAMES / 8 && early);
    for (int s = 0; s < PIC_SLOTS; ++s) free(Q.slot[s].cells);
    free(cells);
    return 0;
}
