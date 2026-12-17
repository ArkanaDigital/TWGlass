// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "sdr_shm3.h"

// N3's DJI wallpaper covers VIDEO0. Its TWGlass presenter reads SHM3 on top.
// The still occupies one immutable slot at the presenter's maximum resolution.
static unsigned hdz_byte(int n) { return n < 0 ? 0 : n > 255 ? 255 : (unsigned)n; }

static void hdz_fill_slot(sdr_shm3_t *m, const uint8_t *src, unsigned w, unsigned h) {
    unsigned rows = h < SHM3_MAX_H ? h : SHM3_MAX_H;
    const uint8_t *uv = src + w * h;
    for (unsigned y = 0; y < rows; ++y) {
        unsigned sy = (2*y + 1) * h / (2*rows);
        for (unsigned x = 0; x < SHM3_MAX_W; ++x) {
            unsigned sx = (2*x + 1) * w / (2*SHM3_MAX_W);
            const uint8_t *pair = uv + sy/2*w + (sx & ~1u);
            int luma = src[sy*w + sx] * 256 + 128, u = pair[0] - 128, v = pair[1] - 128;
            unsigned r = hdz_byte((luma + 359*v) >> 8);
            unsigned g = hdz_byte((luma - 88*u - 183*v) >> 8);
            unsigned b = hdz_byte((luma + 454*u) >> 8);
            m->pixels[0][y*SHM3_MAX_W + x] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    }
    m->slot[0] = (sdr_shm3_slot_t){ .w = SHM3_MAX_W, .stride = SHM3_MAX_W, .h = rows,
        .frame_h = rows, .rows_ready = rows, .gen = 1 };
}

static volatile sig_atomic_t hdz_stop;
static void hdz_cancel(int sig) { (void)sig; hdz_stop = 1; }

static uint64_t hdz_mono_us(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

static int hdz_n3_present(const uint8_t *src, unsigned w, unsigned h) {
    if (!src || !((w == 720 && h == 536) || (w == 960 && h == 720) || (w == 1440 && h == 1080))) return 4;
    signal(SIGINT, hdz_cancel);
    signal(SIGHUP, hdz_cancel);
    signal(SIGTERM, hdz_cancel);
    int fd = open(N3_ANALOG_VIDEO, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return 4;
    int rc = 4;
    struct stat opened, current;
    if (ftruncate(fd, sizeof(sdr_shm3_t))) goto done;
    sdr_shm3_t *m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) goto done;
    m->version = SDR_SHM3_VERSION;
    m->hdr_size = offsetof(sdr_shm3_t, ovl);
    m->nslots = SHM3_NSLOTS;
    m->max_w = SHM3_MAX_W;
    m->max_h = SHM3_MAX_H;
    m->ovl_w = SHM3_OVL_W;
    m->ovl_h = SHM3_OVL_H;
    m->mode = 1;
    m->flags = 1 | 8; // 4:3, complete field, no analog sync
    m->build_slot = 1;
    hdz_fill_slot(m, src, w, h);
    uint64_t deadline = hdz_mono_us() + N3_BENCH_MS * 1000u;
    unsigned seq = 0;
    do {
        m->slot[0].ts_us = m->frame_ts_us = hdz_mono_us();
        __atomic_store_n(&m->commit_seq, ++seq, __ATOMIC_RELEASE);
        __atomic_store_n(&m->pub_seq, seq, __ATOMIC_RELEASE);
        __atomic_store_n(&m->magic, SDR_SHM3_MAGIC, __ATOMIC_RELEASE);
        usleep(N3_CAPTURE_MS * 1000);
        // Relinquish the path if a receiver starts publishing during a preview.
        if (m->active_slot || m->build_slot != 1 || m->commit_seq != seq || m->slot[0].gen != 1) {
            munmap(m, sizeof *m);
            close(fd);
            return 4;
        }
    } while (!hdz_stop && hdz_mono_us() < deadline);
    __atomic_store_n(&m->magic, 0u, __ATOMIC_RELEASE);
    munmap(m, sizeof *m);
    rc = 0;
done:
    if (fstat(fd, &opened) || lstat(N3_ANALOG_VIDEO, &current) || opened.st_dev != current.st_dev ||
        opened.st_ino != current.st_ino || unlink(N3_ANALOG_VIDEO)) rc = 4;
    close(fd);
    return rc;
}
