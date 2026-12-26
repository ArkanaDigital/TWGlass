// SPDX-License-Identifier: AGPL-3.0-or-later
/* The RAM file the Music program shares with mod_music_view inside dji_glasses, a new one for each
 * screen it opens: the canvas that lies over the stock UI (over a clear layer during a film) and the
 * film's 1920x1080 NV12 picture for the display's video layer. */
#ifndef MUSIC_SHM_H
#define MUSIC_SHM_H

#include <stddef.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define MUSIC_UI_MAGIC 0x4d554933u      /* "3IUM" */
#define MUSIC_SHM_VERSION 2u
#define MUSIC_PANEL_W 1920
#define MUSIC_PANEL_H 1080
#define MUSIC_STRIDE 2048
#define MUSIC_FRAME_BYTES (MUSIC_STRIDE * MUSIC_PANEL_H * 3 / 2)

enum { MUSIC_ASKED, MUSIC_SHOWN, MUSIC_REFUSED };   /* refused: live video has the screen */

typedef struct {
    uint32_t magic, version;
    int32_t owner;                  /* the program's process: without it DJI's screen comes back */
    uint32_t film;                  /* 1: the whole screen, clear but for the canvas. 0: a card */
    int32_t x, y, w, h;             /* the canvas' place */
    uint32_t changes;               /* one more with whatever follows (futex) */
    uint32_t closed;
    uint32_t picture;               /* which one is in `pixels` */
    /* The view's side. */
    uint32_t answers;               /* one more with whatever follows (futex) */
    uint32_t state;                 /* MUSIC_ASKED until the view has seen it */
    uint32_t taken;                 /* the last picture that `pixels` is no longer needed for */
    uint32_t row[MUSIC_PANEL_H];    /* the change that wrote this row of the screen last; 0: none, it is clear */
    /* Memory is taken only by what has been written: w pixels a row, from the canvas' first one on. */
    uint32_t canvas[MUSIC_PANEL_W * MUSIC_PANEL_H] __attribute__((aligned(4096)));
    uint8_t pixels[MUSIC_FRAME_BYTES] __attribute__((aligned(4096)));
} music_shm;

static inline uint32_t music_get(const uint32_t *word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }
static inline void music_set(uint32_t *word, uint32_t value) { __atomic_store_n(word, value, __ATOMIC_RELEASE); }

enum { MUSIC_FUTEX_WAIT, MUSIC_FUTEX_WAKE };        /* linux/futex.h, which a Mac that runs the tests lacks */

/* One more on `word`, for whoever waits at it. */
static inline void music_wake(uint32_t *word) {
    __atomic_add_fetch(word, 1, __ATOMIC_RELEASE);
#ifdef SYS_futex
    syscall(SYS_futex, word, MUSIC_FUTEX_WAKE, 1, NULL, NULL, 0);
#endif
}
/* Until `word` is no longer `seen`, or that time is over. It may end earlier. */
static inline void music_wait(uint32_t *word, uint32_t seen, int ms) {
#ifdef SYS_futex
    const struct timespec t = { ms / 1000, ms % 1000 * 1000000L };
    syscall(SYS_futex, word, MUSIC_FUTEX_WAIT, seen, &t, NULL, 0);
#else
    while (ms-- > 0 && music_get(word) == seen) usleep(1000);
#endif
}

#endif /* MUSIC_SHM_H */
