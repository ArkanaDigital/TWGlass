// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "sdr_shm3.h"
#include "../n3/display.h"

enum { W = 720, H = 536 };
static uint8_t input[1440 * 1080 * 3 / 2];

static int clip(int n) { return n < 0 ? 0 : n > 255 ? 255 : n; }

// Compare every destination pixel, including the final unpadded source row.
static void colors(unsigned w, unsigned h) {
    unsigned seed = 729;
    size_t size = w*h*3/2;
    uint8_t *src = malloc(size);
    assert(src);
    for (size_t i = 0; i < size; ++i) {
        seed = seed * 1664525u + 1013904223u;
        src[i] = seed >> 24;
    }
    static unsigned rgb[SHM3_MAX_W * SHM3_MAX_H];
    unsigned rows = h < SHM3_MAX_H ? h : SHM3_MAX_H;
    hdz_argb(rgb, src, w, h, rows);
    for (unsigned y = 0; y < rows; ++y) {
        unsigned sy = (y*h + h/2) / rows;
        for (unsigned x = 0; x < SHM3_MAX_W; ++x) {
            unsigned sx = (x*w + w/2) / SHM3_MAX_W;
            unsigned i = w*h + sy/2*w + (sx & ~1u);
            int l = src[sy*w + sx] * 256 + 128, u = src[i]-128, v = src[i+1]-128;
            unsigned r = clip((l + 359*v) / 256);
            unsigned g = clip((l - 88*u - 183*v) / 256);
            unsigned b = clip((l + 454*u) / 256);
            assert(rgb[y*SHM3_MAX_W+x] == (0xff000000u | r<<16 | g<<8 | b));
        }
    }
    free(src);
}

static void motion(void) {
    hdz_n3_display_t p = {0}, other = {0};
    const unsigned widths[] = {720, 960, 1440, 720};
    const unsigned heights[] = {536, 720, 1080, 536};
    unsigned last = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned w = widths[i], h = heights[i];
        memset(input, i + 1, w*h);
        memset(input+w*h, 128, w*h/2);
        assert(!hdz_n3_frame(&p, input, w, h));
        const sdr_shm3_t *m = p.m;
        unsigned slot = m->active_slot;
        assert(slot < SHM3_NSLOTS && (!i || slot == sdr_shm3_next_slot(last)));
        assert(m->magic == SDR_SHM3_MAGIC && m->commit_seq == i+1 && m->pub_seq == i+1);
        assert(m->slot[slot].gen == i+1 && m->slot[slot].rows_ready == (h < SHM3_MAX_H ? h : SHM3_MAX_H));
        assert(m->slot[slot].ts_us && m->slot[slot].ts_us == m->frame_ts_us);
        assert(!m->slot[slot].fmt && m->pixels[slot][0] == 0xff000000u + (i+1)*0x10101u);
        if (i) assert(m->pixels[last][0] == 0xff000000u + i*0x10101u);
        last = slot;
        assert(hdz_n3_frame(&other, input, w, h) == 4);
        assert(!hdz_n3_close(&other));
    }
    assert(!hdz_n3_close(&p));
    assert(access(N3_ANALOG_VIDEO, F_OK) != 0);
    // Reacquisition gets a fresh mapping. A new Analog writer taking that same
    // file takes ownership of the path, even if its inode has not changed.
    assert(!hdz_n3_frame(&p, input, W, H));
    p.m->mode = 2;
    assert(hdz_n3_frame(&p, input, W, H) == 4);
    assert(hdz_n3_close(&p) == 4);
    assert(!unlink(N3_ANALOG_VIDEO));
    // Never dereference a mapping that another writer has truncated.
    assert(!hdz_n3_frame(&p, input, W, H));
    assert(!truncate(N3_ANALOG_VIDEO, 0));
    assert(hdz_n3_frame(&p, input, W, H) == 4);
    assert(hdz_n3_close(&p) == 4);
    assert(!unlink(N3_ANALOG_VIDEO));
}

static void observe(void) {
    int fd = -1;
    struct stat st;
    for (int i = 0; i < 1000; ++i) {
        if (fd < 0) fd = open(N3_ANALOG_VIDEO, O_RDONLY);
        if (fd >= 0 && !fstat(fd, &st) && st.st_size == sizeof(sdr_shm3_t)) break;
        usleep(1000);
    }
    assert(fd >= 0 && st.st_size == sizeof(sdr_shm3_t));
    const sdr_shm3_t *m = mmap(NULL, sizeof(*m), PROT_READ, MAP_SHARED, fd, 0);
    assert(m != MAP_FAILED);
    close(fd);
    for (int i = 0; i < 1000 && !__atomic_load_n(&m->magic, __ATOMIC_ACQUIRE); ++i)
        usleep(1000);
    assert(m->commit_seq && m->magic == SDR_SHM3_MAGIC && m->version == SDR_SHM3_VERSION);
    assert(m->mode == 1 && (m->flags & 9) == 9);  // 4:3, frame end
    unsigned slot = m->active_slot;
    assert(slot < SHM3_NSLOTS);
    const sdr_shm3_slot_t *s = &m->slot[slot];
    assert(s->gen && s->w == SHM3_MAX_W && s->stride == s->w && s->h == H);
    assert(s->frame_h == H && s->rows_ready == H && !(s->fmt & (SHM3_FMT_FIELD | SHM3_FMT_UI)));
    const unsigned *px = m->pixels[slot];
    assert(px[s->w / 4] == 0xff404040u);
    assert(px[(H - 1) * s->w + s->w / 4] == 0xffc0c0c0u);
    unsigned red = px[3 * s->w / 4];
    assert(red >> 24 == 255 && ((red >> 16) & 255) > 220 && ((red >> 8) & 255) < 40 && (red & 255) < 40);
    munmap((void *)m, sizeof(*m));
}

static inline int hdz_n3_present(const uint8_t *src, unsigned w, unsigned h) {
    hdz_n3_display_t p = {0};
    uint64_t deadline = hdz_mono_us() + N3_BENCH_MS * 1000u;
    int rc;
    do {
        rc = hdz_n3_frame(&p, src, w, h);
        if (rc) break;
        usleep(N3_CAPTURE_MS * 1000);
    } while (!hdz_stop && hdz_mono_us() < deadline);
    int closed = hdz_n3_close(&p);
    return rc ? rc : closed;
}

int main(int argc, char **argv) {
    colors(720, 536);
    colors(960, 720);
    colors(1440, 1080);
    if (argc == 2 && !strcmp(argv[1], "colors")) return 0;
    motion();
    assert(hdz_n3_present(input, W - 1, H) == 4);
    assert(access(N3_ANALOG_VIDEO, F_OK) != 0);
    // Full-range neutral grays on the left, red on the right (NV12, U before V).
    for (int y = 0; y < H; ++y) {
        memset(input + y * W, y < H / 2 ? 64 : 192, W / 2);
        memset(input + y * W + W / 2, 76, W / 2);
    }
    for (int y = H; y < H * 3 / 2; ++y) {
        memset(input + y * W, 128, W / 2);
        for (int x = W / 2; x < W; x += 2) {
            input[y * W + x] = 85;
            input[y * W + x + 1] = 255;
        }
    }
    pid_t writer = fork();
    assert(writer >= 0);
    if (!writer) _exit(hdz_n3_present(input, W, H));
    observe();
    int status;
    assert(waitpid(writer, &status, 0) == writer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(access(N3_ANALOG_VIDEO, F_OK) != 0);
    int fd = open(N3_ANALOG_VIDEO, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "active", 6) == 6);
    close(fd);
    assert(hdz_n3_present(input, W, H) == 4);
    return 0;
}
