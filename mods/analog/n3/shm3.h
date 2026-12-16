// SPDX-License-Identifier: AGPL-3.0-or-later
// Read-only SHM3 v1 video as described by TamairNV/analog-n3, sdr_shm3.h.
// A per-slot generation changes before the producer reuses its pixels.
#pragma once
#include <sys/stat.h>

enum { SLOTS = 3, MAX_ROWS = 576, BAR_ROWS = 16 };
typedef struct {
    uint32_t generation, width, rows, stride, full, format, ready, reserved[9];
} shared_slot;
typedef struct {
    uint32_t layout[8], published, sequence, active, building, mode, reserved[19];
    shared_slot slot[SLOTS];
    uint32_t padding[48];
} shared_header;
_Static_assert(sizeof(shared_header) == 512 && sizeof(shared_slot) == 64, "SHM3 layout");

static int read_header(int fd, shared_header *h) {
    static const uint32_t expected[] = {0x53484d33, 1, 512, SLOTS, CVBS_OUT_W, MAX_ROWS, CVBS_OUT_W, BAR_ROWS};
    return pread(fd, h, sizeof(*h), 0) == sizeof(*h) &&
           !memcmp(h->layout, expected, sizeof(expected)) && h->active < SLOTS && h->mode == 1;
}

static unsigned shared_field(int fd, const shared_header *h) {
    static uint32_t pixels[CVBS_OUT_W * MAX_ROWS];
    const shared_slot *s = &h->slot[h->active];
    if (!s->generation || s->width != CVBS_OUT_W || s->stride != CVBS_OUT_W ||
        (s->full != 480 && s->full != 576) || s->format > 7 ||
        s->rows != s->full / (s->format & 1 ? 2 : 1) || s->ready != s->rows) return 0;
    size_t bytes = s->rows * CVBS_OUT_W * sizeof(uint32_t);
    off_t offset = sizeof(*h) + BAR_ROWS * CVBS_OUT_W * sizeof(uint32_t) + h->active * sizeof(pixels);
    shared_header after;
    if (pread(fd, pixels, bytes, offset) != (ssize_t)bytes || !read_header(fd, &after) ||
        after.slot[h->active].generation != s->generation) return 0;
    // The USB protocol carries a single field, even from a deinterlaced source.
    if (!(s->format & 1))
        for (unsigned y = 1; y < s->rows / 2; ++y)
            memcpy(pixels + y * CVBS_OUT_W, pixels + 2 * y * CVBS_OUT_W, CVBS_OUT_W * sizeof(uint32_t));
    n3_nv12(pixels, picture, CVBS_OUT_W, s->full / 2);
    return s->full / 2;
}

static int shared_video(int probe) {
    const char *paths[] = {N3_SHARED_VIDEO, N3_RECEIVER_VIDEO,
#ifdef N3_ANALOG_VIDEO
        N3_ANALOG_VIDEO
#endif
    };
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int fd = open(paths[i], O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) continue;
        struct stat st;
        shared_header h;
        const off_t required = sizeof(h) + (BAR_ROWS + SLOTS * MAX_ROWS) * CVBS_OUT_W * sizeof(uint32_t);
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= required && read_header(fd, &h)) {
            for (;;) {
                uint32_t last = h.sequence;
                usleep(N3_CAPTURE_MS * 1000);
                if (!read_header(fd, &h) || h.sequence == last) break;
                if (probe) { close(fd); return puts("SHARED") < 0; }
                if (send_field(shared_field(fd, &h))) { close(fd); return 4; }
            }
        }
        close(fd);
    }
    return probe ? puts("UNAVAILABLE") < 0 : 3;
}
