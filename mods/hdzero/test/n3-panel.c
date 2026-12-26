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
#include "g3_analog_hud.h"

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

// The top left pixel's shade. 540p stays NV12, for the display's video layer; the presenter gets the others as ARGB.
static unsigned shade(const sdr_shm3_t *m, unsigned slot) {
    const sdr_shm3_slot_t *s = &m->slot[slot];
    const unsigned px = m->pixels[slot][0];
    if (s->fmt == SHM3_FMT_NV12) return assert(s->w == W && s->stride == W && s->h == H), px & 255;
    return assert(!s->fmt && s->w == SHM3_MAX_W && s->stride == s->w && px == 0xff000000u + (px & 255) * 0x10101u), px & 255;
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
        assert(m->slot[slot].fmt == (w == W ? SHM3_FMT_NV12 : 0) && shade(m, slot) == i+1);
        if (w == W) assert(!memcmp(m->pixels[slot], input, W*H*3/2));
        if (i) assert(shade(m, last) == i);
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

// What the presenter makes of the numbers beside a picture.
static void card(void) {
    hdz_n3_display_t p = {0};
    g3h_params_t hud;
    for (int known = 0; known < 2; ++known) {
        if (known) {
            p.link.card = 1 | 32 | 64 | 2 << 10 | 1 << 15 | 1 << 16 | (uint32_t)-62 << 24;
            p.link.meta = 5 << 2 | 3 << 6 | 1 << 9 | 1 << 27 | 3u << 28;
        }
        assert(!hdz_n3_frame(&p, input, W, H));
        assert((p.m->flags & 9) == 9);
        g3h_unpack_params(p.m->flags, p.m->hud_meta, p.m->ant_sel, p.m->signal_db, 69, &hud);
        assert(hud.is_4_3 && hud.ant_sel == 1 && hud.hud_side == (known ? G3H_SIDE_RIGHT : G3H_SIDE_OFF));
    }
    assert(hud.hud_layout == G3H_LAY_SIDE_MID && hud.hud_size == 2 && hud.cvbs_ok && hud.bars == 3);
    assert(hud.sig_db == -62 && hud.bat_pct == 69 && !hud.recording && !hud.show_banner);
    char name[8];
    g3h_fmt_ch(hud.band_idx, hud.ch_idx, name);
    assert(!strcmp(name, "L4"));
    assert(!hdz_n3_close(&p));
}

// Something ended the writer between two of its stores. The next one goes on in
// the same file, with the last whole picture still on the panel.
static void successor(void) {
    memset(input + W * H, 128, W * H / 2);
    for (int stop = 0; stop < 4; ++stop) {
        hdz_n3_display_t old = {0}, next = {0};
        assert(hdz_n3_adopt(&next) == 4);
        for (int i = 1; i <= 5; ++i) {
            memset(input, 40 * i, W * H);
            assert(!hdz_n3_frame(&old, input, W, H));
        }
        sdr_shm3_t *m = old.m;
        struct stat before, after;
        assert(!stat(N3_ANALOG_VIDEO, &before));
        const unsigned slot = sdr_shm3_next_slot(old.active);
        if (stop) m->slot[slot].gen = stop > 1 ? 6 : 0;
        if (stop > 1) m->build_slot = slot;
        m->pixels[slot][0] = 0xff123456u;
        close(old.fd);
        m->source = SHM3_SOURCE_ANALOG;
        assert(hdz_n3_adopt(&next) == 4 && m->commit_seq == 5);
        m->source = SHM3_SOURCE_HDZERO;
        if (stop == 3) m->pub_seq = 4;
        assert(!hdz_n3_adopt(&next));
        assert(next.seq == 5 && m->commit_seq == 5 && m->pub_seq == 5 && shade(m, m->active_slot) == 200);
        memset(input, 17, W * H);
        assert(!hdz_n3_frame(&next, input, W, H));
        assert(m->commit_seq == 6 && m->slot[m->active_slot].gen == 6 && shade(m, m->active_slot) == 17);
        assert(!stat(N3_ANALOG_VIDEO, &after) && before.st_ino == after.st_ino);
        assert(!hdz_n3_close(&next) && access(N3_ANALOG_VIDEO, F_OK) && !m->magic);
        munmap(m, sizeof *m);
    }
    // Ended before its first picture: the next one starts afresh.
    for (int sized = 0; sized < 2; ++sized) {
        hdz_n3_display_t old, next = {0};
        assert(!hdz_n3_open(&old));
        if (!sized) assert(!truncate(N3_ANALOG_VIDEO, 0));
        assert(hdz_n3_adopt(&next) == 4 && access(N3_ANALOG_VIDEO, F_OK));
        assert(!hdz_n3_frame(&next, input, W, H) && !hdz_n3_close(&next));
        close(old.fd);
    }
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
    assert(s->gen && s->fmt == SHM3_FMT_NV12 && s->w == W && s->stride == W && s->h == H);
    assert(s->frame_h == H && s->rows_ready == H);
    const uint8_t *px = (const uint8_t *)m->pixels[slot], *uv = px + W * H;
    assert(px[W / 4] == 64 && px[(H - 1) * W + W / 4] == 192 && px[3 * W / 4] == 76);
    assert(uv[W / 4] == 128 && uv[3 * W / 4] == 85 && uv[3 * W / 4 + 1] == 255);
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
    card();
    successor();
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
