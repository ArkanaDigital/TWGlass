// SPDX-License-Identifier: AGPL-3.0-or-later
/* OpenDJI OSDR layout and publication protocol, sdr/canvas_shm.h
 * (LAP87, MIT, see ../view/LICENSE.OpenDJI). The reader keeps its mapping
 * for the life of the UI, so never replace or truncate an existing canvas. */
#include "canvas.h"
#ifdef G2_CONSOLE
#include "console.h"
#include <time.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAGIC = 0x5244534f, WIDTH = 640, HEIGHT = 360, ACTIVE = 480, LEFT = (WIDTH - ACTIVE) / 2 };
typedef struct {
    uint32_t magic, w, h, seq, mode, freq_mhz;
    int32_t signal_db;
    uint32_t ant_sel, hsync_score, seqlock, reserved[6];
} header;
typedef struct {
    header hdr;
    uint32_t pixels[HEIGHT][WIDTH];
} canvas;
_Static_assert(sizeof(header) == 64 && CVBS_OUT_W * 3 == ACTIVE * 4, "OSDR geometry");

static canvas *screen;
static int lock_fd = -1, directory = -1;
static unsigned frequency;

int canvas_open(unsigned mhz) {
    if (screen) return -1;
    /* The mod directory is in a writable staging area. Reject a redirected
     * directory as well as a symlink in the final component. */
    int parent = open(G2_DIR, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (parent < 0) return -1;
    const int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    int fd = openat(parent, G2_CANVAS, flags | O_CREAT | O_EXCL, 0644);
    int fresh = fd >= 0;
    if (!fresh && errno == EEXIST) fd = openat(parent, G2_CANVAS, flags);
    if (fd < 0) { close(parent); return -1; }
    struct stat st = {0};
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        flock(fd, LOCK_EX | LOCK_NB)) goto fail;
    if (fresh) {
        if (fchmod(fd, 0644)) goto fail;
    } else {
        header h;
        if (st.st_size != (off_t)sizeof(canvas) || pread(fd, &h, sizeof h, 0) != (ssize_t)sizeof h ||
            h.magic != MAGIC || h.w != WIDTH || h.h != HEIGHT || h.seqlock != 1) goto fail;
    }
    /* A sparse file on a full volume could SIGBUS during the first draw. */
    if (posix_fallocate(fd, 0, sizeof(canvas))) goto fail;
    void *p = mmap(NULL, sizeof(canvas), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) goto fail;
    screen = p;
    lock_fd = fd;
    directory = parent;
    frequency = mhz;
    canvas_publish(NULL);
    return directory;
fail:
    if (fresh) {
        struct stat current;
        if (!fstatat(parent, G2_CANVAS, &current, AT_SYMLINK_NOFOLLOW) &&
            current.st_dev == st.st_dev && current.st_ino == st.st_ino)
            unlinkat(parent, G2_CANVAS, 0);
    }
    close(parent);
    close(fd);
    return -1;
}

static inline uint32_t clip(int v) {
    return v < 0 ? 0 : v > 255 * 256 ? 255 : (uint32_t)v >> 8;
}

/* Limited-range BT.709, rounded once per component. */
static inline uint32_t argb(int y, int u, int v) {
    y = 298 * (y - 16) + 128;
    u -= 128;
    v -= 128;
    return 0xff000000u | (clip(y + 459 * v) << 16) |
           (clip(y - 55 * u - 136 * v) << 8) | clip(y + 541 * u);
}

static void draw(const fm_cvbs_demod_t *field) {
    int previous = -1;
    for (int y = 0; y < HEIGHT; y++) {
        uint32_t *dst = screen->pixels[y] + LEFT;
        int row = (2 * y + 1) * field->out_h / (2 * HEIGHT);
        if (row == previous) {
            memcpy(dst, screen->pixels[y-1] + LEFT, ACTIVE * sizeof(*dst));
            continue;
        }
        previous = row;
        const uint8_t *l = field->out_y[row], *u = field->out_c[0][row], *v = field->out_c[1][row];
        /* Area-average four 4:2:2 pixels into three, keeping thin OSD strokes. */
        for (int x = 0; x < ACTIVE; x += 3, l += 4, u += 2, v += 2) {
            dst[x] = argb((3*l[0] + l[1] + 2)/4, u[0], v[0]);
            dst[x+1] = argb((l[1] + l[2] + 1)/2, (u[0] + u[1] + 1)/2, (v[0] + v[1] + 1)/2);
            dst[x+2] = argb((l[2] + 3*l[3] + 2)/4, u[1], v[1]);
        }
    }
}

void canvas_publish(const fm_cvbs_demod_t *field) {
    if (!screen) return;
#ifdef G2_CONSOLE
    static int overlay;
#endif
    header *h = &screen->hdr;
    uint32_t odd = __atomic_load_n(&h->seq, __ATOMIC_RELAXED) | 1u;
    __atomic_store_n(&h->seq, odd, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if (field && (field->out_h == 240 || field->out_h == 288)) {
        h->signal_db = (int32_t)field->est_snr_db;
        h->hsync_score = field->color_locked ? 100 : 80;
#ifdef G2_CONSOLE
        /* The video overwrites only the centre. Clear the previous drawer
         * in both side bars before blending this frame, even on close. */
        if (overlay) {
            for (int y = 0; y < HEIGHT; y++)
                for (int x = 0; x < LEFT; x++)
                    screen->pixels[y][x] = screen->pixels[y][WIDTH - 1 - x] = 0xff000000u;
        }
#endif
        draw(field);
    } else {
        /* Digital mode makes the reader ignore the new frame. Publish black
         * in analog mode so the last good picture cannot remain on screen. */
        h->magic = MAGIC;
        h->w = WIDTH;
        h->h = HEIGHT;
        h->mode = 1;
        h->seqlock = 1;
        h->freq_mhz = frequency;
        h->signal_db = h->ant_sel = h->hsync_score = 0;
        memset(h->reserved, 0, sizeof h->reserved);
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++) screen->pixels[y][x] = 0xff000000u;
    }
#ifdef G2_CONSOLE
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    overlay = g2_console_draw(&screen->pixels[0][0], field, (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
#endif
    __atomic_store_n(&h->seq, odd + 1, __ATOMIC_RELEASE);
}

void canvas_close(void) {
    if (!screen) return;
    canvas_publish(NULL);
    munmap(screen, sizeof(canvas));
    close(lock_fd);
    close(directory);
    screen = NULL;
    lock_fd = directory = -1;
}
