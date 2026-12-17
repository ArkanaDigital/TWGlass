// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../g2/canvas.h"
#include <assert.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { W = 640, H = 360, BYTES = 64 + W * H * 4 };
static fm_cvbs_demod_t field;
static const volatile uint32_t *words;

static void check_black(uint32_t seq) {
    assert(words[0] == 0x5244534fu && words[1] == W && words[2] == H);
    assert(words[3] == seq && words[4] == 1 && words[5] == 5804 && !words[8] && words[9] == 1);
    for (int i = 16; i < BYTES / 4; i++) assert(words[i] == 0xff000000u);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "refuse")) {
        assert(canvas_open(5804) < 0);
        return 0;
    }
    int dir = canvas_open(5804);
    assert(dir >= 0);
    int fd = openat(dir, G2_CANVAS, O_RDONLY);
    struct stat st;
    assert(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == BYTES);
    words = mmap(NULL, BYTES, PROT_READ, MAP_SHARED, fd, 0);
    assert(words != MAP_FAILED);
    assert(flock(fd, LOCK_EX | LOCK_NB) != 0);
    check_black(2);

    memset(field.out_y, 235, sizeof field.out_y);
    memset(field.out_c, 128, sizeof field.out_c);
    field.out_h = 240;
    field.out_y[0][1] = 16;
    canvas_publish(&field);
    assert(words[3] == 4 && words[8] == 80);
    const volatile uint32_t *px = words + 16;
    assert((px[80] & 255) == 191 && (px[81] & 255) == 128 && px[82] == 0xffffffffu);
    for (int y = 0; y < H; y++) {
        const volatile uint32_t *row = px + y * W;
        for (int x = 0; x < 80; x++) assert(row[x] == 0xff000000u && row[x+560] == 0xff000000u);
        assert(row[559] == 0xffffffffu);
    }
    canvas_publish(NULL);
    check_black(6);
    field.out_h = 288;
    memset(field.out_y[287], 63, sizeof field.out_y[287]);
    memset(field.out_c[0][287], 102, sizeof field.out_c[0][287]);
    memset(field.out_c[1][287], 240, sizeof field.out_c[1][287]);
    canvas_publish(&field);
    assert(words[3] == 8 && px[359 * W + 559] == 0xffff0100u);
    canvas_close();
    check_black(10);

    assert(flock(fd, LOCK_EX | LOCK_NB) == 0);
    assert(canvas_open(5804) < 0);
    check_black(10);
    assert(flock(fd, LOCK_UN) == 0); /* the mapping keeps the file description alive */
    close(fd);
    assert(canvas_open(5804) >= 0);
    check_black(12); /* the reader still sees the original mapping */
    canvas_close();
    check_black(14);
    munmap((void *)words, BYTES);
    return 0;
}
