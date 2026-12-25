// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <fcntl.h>
#include <linux/futex.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "nv12_argb.h"

// The installed TWGlass presenter shows what is in this shared file, on the video
// layer if it can (video_plane.h). A single producer owns the mapping from first
// picture to close.
typedef struct {
    // For the presenter's signal card. card comes with every packet of the
    // radio: the HUD's settings as flags, and the level in dBm in the top 8
    // bits (hdz_status() in the daemon). 0 in a recording.
    struct { uint32_t card, meta; unsigned mhz; } link;
    int fd;
    sdr_shm3_t *m;
    unsigned active, seq;
} hdz_n3_display_t;

static volatile sig_atomic_t hdz_stop;
static void hdz_cancel(int sig) { (void)sig; hdz_stop = 1; }

static uint64_t hdz_mono_us(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

static void hdz_wake(sdr_shm3_t *m) {
    unsigned seq = m->pub_seq + 1;
    __atomic_store_n(&m->pub_seq, seq ? seq : 1u, __ATOMIC_RELEASE);
    // Cross-process wake avoids waiting for the presenter's polling timeout.
    syscall(SYS_futex, &m->pub_seq, FUTEX_WAKE, 1, NULL, NULL, 0);
}

static int hdz_same_file(int fd, off_t size) {
    struct stat opened, current;
    return !fstat(fd, &opened) && !lstat(N3_ANALOG_VIDEO, &current) && current.st_size == size &&
           opened.st_dev == current.st_dev && opened.st_ino == current.st_ino;
}

// The Analog receiver can reopen the same inode during startup. In that case
// relinquish our mapping without publishing, clearing or deleting its video.
static int hdz_owns(const hdz_n3_display_t *p) {
    const sdr_shm3_t *m = p->m;
    if (!p->seq) return !m->magic && !m->mode;
    return __atomic_load_n(&m->magic, __ATOMIC_ACQUIRE) == SDR_SHM3_MAGIC && m->mode == 1 &&
           m->pub_seq == p->seq && m->commit_seq == p->seq && m->active_slot == p->active && m->build_slot == p->active &&
           m->slot[p->active].gen == p->seq;
}

static void hdz_catch(void) {
    signal(SIGINT, hdz_cancel);
    signal(SIGHUP, hdz_cancel);
    signal(SIGTERM, hdz_cancel);
}

// A session's decoder that something ended leaves its last picture on the
// panel. The next one goes on in the same file, which the presenter keeps
// mapped. The old one may have stopped between any two of these numbers.
static inline int hdz_n3_adopt(hdz_n3_display_t *p) {
    int fd = open(N3_ANALOG_VIDEO, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 4;
    sdr_shm3_t *m = MAP_FAILED;
    if (hdz_same_file(fd, sizeof *m)) m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m != MAP_FAILED && __atomic_load_n(&m->magic, __ATOMIC_ACQUIRE) == SDR_SHM3_MAGIC && m->mode == 1 &&
        m->source == SHM3_SOURCE_HDZERO && m->commit_seq) {
        hdz_catch();
        *p = (hdz_n3_display_t){ .fd = fd, .m = m, .active = m->active_slot % SHM3_NSLOTS, .seq = m->commit_seq };
        m->slot[p->active].gen = m->pub_seq = p->seq;
        m->active_slot = m->build_slot = p->active;
        return 0;
    }
    // One that was ended before its first picture leaves a file that no decoder can use.
    if (m == MAP_FAILED ? hdz_same_file(fd, 0) : !m->magic) unlink(N3_ANALOG_VIDEO);
    if (m != MAP_FAILED) munmap(m, sizeof *m);
    close(fd);
    return 4;
}

static int hdz_n3_open(hdz_n3_display_t *p) {
    hdz_catch();
    int fd = open(N3_ANALOG_VIDEO, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return 4;
    sdr_shm3_t *m = MAP_FAILED;
    int sized = ftruncate(fd, sizeof *m) == 0;
    if (sized) m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) {
        if (hdz_same_file(fd, sized ? sizeof *m : 0)) unlink(N3_ANALOG_VIDEO);
        close(fd);
        return 4;
    }
    *p = (hdz_n3_display_t){ .link = p->link, .fd = fd, .m = m, .active = SHM3_NSLOTS - 1 };
    m->version = SDR_SHM3_VERSION;
    m->hdr_size = offsetof(sdr_shm3_t, ovl);
    m->nslots = SHM3_NSLOTS;
    m->max_w = SHM3_MAX_W;
    m->max_h = SHM3_MAX_H;
    m->ovl_w = SHM3_OVL_W;
    m->ovl_h = SHM3_OVL_H;
    m->source = SHM3_SOURCE_HDZERO;
    m->ant_sel = 1; // ANT2, the one the radio sends
    return 0;
}

static int hdz_n3_close(hdz_n3_display_t *p) {
    if (!p->m) return 0;
    int rc = 4;
    if (hdz_same_file(p->fd, sizeof *p->m) && hdz_owns(p)) {
        p->m->mode = 0;
        __atomic_store_n(&p->m->magic, 0u, __ATOMIC_RELEASE);
        hdz_wake(p->m);
        if (!unlink(N3_ANALOG_VIDEO)) rc = 0;
    }
    munmap(p->m, sizeof *p->m);
    close(p->fd);
    *p = (hdz_n3_display_t){0};
    return rc;
}

static int hdz_n3_frame(hdz_n3_display_t *p, const uint8_t *src, unsigned w, unsigned h) {
    if (!src || !((w == 720 && h == 536) || (w == 960 && h == 720) || (w == 1440 && h == 1080))) return 4;
    if (!p->m && hdz_n3_open(p)) return 4;
    if (!hdz_same_file(p->fd, sizeof *p->m) || !hdz_owns(p)) return 4;
    sdr_shm3_t *m = p->m;
    unsigned slot = sdr_shm3_next_slot(p->active);
    sdr_shm3_slot_t *s = m->slot + slot;
    unsigned rows = h < SHM3_MAX_H ? h : SHM3_MAX_H;
    // 540p fits a slot as it is, and the presenter enlarges it straight from there.
    const int nv12 = w == 720;
    // Zero the generation before reusing a slot. No partial rows are published.
    __atomic_store_n(&s->gen, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&s->rows_ready, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if (nv12) memcpy(m->pixels[slot], src, w * h * 3 / 2);
    else hdz_argb(m->pixels[slot], src, w, h, rows);
    if (!hdz_owns(p)) return 4;
    if (++p->seq == 0) ++p->seq;
    m->flags = 1 | 8 | (p->link.card & 0xffffffu); // full-height 4:3, frame end, no analog sync
    m->hud_meta = p->link.card ? p->link.meta : 0;
    m->signal_db = (int32_t)p->link.card >> 24;
    m->freq_mhz = p->link.mhz;
    p->active = slot;
    s->w = s->stride = nv12 ? w : SHM3_MAX_W;
    s->h = s->frame_h = rows;
    s->fmt = nv12 ? SHM3_FMT_NV12 : 0;
    s->ts_us = m->frame_ts_us = hdz_mono_us();
    __atomic_store_n(&s->rows_ready, rows, __ATOMIC_RELEASE);
    __atomic_store_n(&s->gen, p->seq, __ATOMIC_RELEASE);
    __atomic_store_n(&m->build_slot, slot, __ATOMIC_RELEASE);
    __atomic_store_n(&m->active_slot, slot, __ATOMIC_RELEASE);
    __atomic_store_n(&m->commit_seq, p->seq, __ATOMIC_RELEASE);
    m->mode = 1;
    __atomic_store_n(&m->magic, SDR_SHM3_MAGIC, __ATOMIC_RELEASE);
    hdz_wake(m);
    return 0;
}
