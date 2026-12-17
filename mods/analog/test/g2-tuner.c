// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../g2/tuner.h"
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

enum { FD = 42 };
static struct v4l2_tuner rf;
static uint32_t frequency;
static unsigned writes, fail_set, round_set, fail_read;
static int wrong_type;

int g2_test_ioctl(int fd, unsigned long request, ...) {
    assert(fd == FD);
    va_list args;
    va_start(args, request);
    void *data = va_arg(args, void *);
    va_end(args);
    if (request == VIDIOC_G_TUNER) {
        struct v4l2_tuner *t = data;
        assert(t->index == G2_RF_TUNER && t->index != 0);
        *t = rf;
        return 0;
    }
    struct v4l2_frequency *f = data;
    assert(f->tuner == G2_RF_TUNER && f->type == V4L2_TUNER_RF);
    if (request == VIDIOC_G_FREQUENCY) {
        if (fail_read && writes == fail_read) return -1;
        if (wrong_type) f->type = V4L2_TUNER_SDR;
        f->frequency = frequency;
        return 0;
    }
    assert(request == VIDIOC_S_FREQUENCY);
    assert(f->frequency >= rf.rangelow && f->frequency <= rf.rangehigh);
    if (++writes == fail_set) return -1;
    frequency = f->frequency + (writes == round_set);
    return 0;
}

static void setup(unsigned units) {
    rf = (struct v4l2_tuner){ .index = G2_RF_TUNER, .type = V4L2_TUNER_RF,
        .capability = units == 16000 ? V4L2_TUNER_CAP_LOW : 0,
        .rangelow = 5300 * units, .rangehigh = 6000 * units };
    frequency = 5800 * units + 3;
    writes = fail_set = round_set = fail_read = wrong_type = 0;
}

static void reject(void) {
    struct g2_tuner t;
    assert(g2_tuner_read(FD, &t) < 0);
    assert(g2_tune(FD, &t, 5804) < 0 && !g2_restore(FD, &t) && !writes);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    struct g2_tuner t = {0};
    assert(!g2_restore(FD, &t));
    setup(16);
    if (!strcmp(argv[1], "limits")) {
        assert(!g2_tuner_read(FD, &t));
        assert(t.min_mhz == G2_MIN_MHZ && t.max_mhz == G2_MAX_MHZ && !writes);
        assert(g2_tune(FD, &t, UINT32_MAX) < 0 && !writes);
        assert(!g2_tune(FD, &t, 5804) && frequency == 5804 * 16);
        assert(!g2_restore(FD, &t) && frequency == 5800 * 16 + 3);
        setup(16000);
        rf.rangelow = 5725 * 16000 + 1;
        rf.rangehigh = 5850 * 16000 - 1;
        assert(!g2_tuner_read(FD, &t) && t.min_mhz == 5726 && t.max_mhz == 5849);
        assert(g2_tune(FD, &t, 5725) < 0 && g2_tune(FD, &t, 5850) < 0 && !writes);
        assert(!g2_tune(FD, &t, 5849) && frequency == 5849 * 16000);
        assert(!g2_restore(FD, &t) && frequency == 5800 * 16000 + 3);
        assert(!g2_restore(FD, &t) && writes == 2);
    } else if (!strcmp(argv[1], "unsupported")) {
        rf.capability = V4L2_TUNER_CAP_1HZ;
        rf.rangehigh = UINT32_MAX;
        reject();
        rf.capability = V4L2_TUNER_CAP_FREQ_BANDS;
        reject();
        setup(16);
        rf.type = V4L2_TUNER_SDR;
        reject();
        setup(16);
        wrong_type = 1;
        reject();
        setup(16);
        frequency = rf.rangelow - 1;
        reject();
        rf.rangelow = rf.rangehigh = frequency = UINT32_MAX;
        reject();
    } else if (!strcmp(argv[1], "recovery")) {
        uint32_t prev = frequency;
        assert(!g2_tuner_read(FD, &t));
        fail_set = 1;
        assert(g2_tune(FD, &t, 5804) < 0 && !g2_restore(FD, &t) && writes == 1);
        round_set = 2;
        assert(g2_tune(FD, &t, 5804) < 0 && frequency == prev && writes == 3);
        fail_read = 4;
        fail_set = 5;
        assert(g2_tune(FD, &t, 5804) < 0 && writes == 5);
        round_set = 6;
        assert(g2_restore(FD, &t) < 0 && writes == 6);
        assert(!g2_restore(FD, &t) && frequency == prev && writes == 7);
    } else abort();
    return 0;
}
