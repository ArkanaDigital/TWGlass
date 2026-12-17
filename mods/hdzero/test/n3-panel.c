// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "sdr_shm3.h"
#include "../n3/display.h"

enum { W = 720, H = 536 };
static uint8_t input[W * H * 3 / 2];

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

int main(void) {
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
