// SPDX-License-Identifier: AGPL-3.0-or-later
/* Optional RF tuner on a locked, validated platform SDR. Leave the ADC alone. */
#pragma once
#include <linux/videodev2.h>
#include <stdint.h>
#include <sys/ioctl.h>

struct g2_tuner {
    unsigned min_mhz, max_mhz, units;
    uint32_t previous;
    int changed;
};

static inline uint32_t g2_frequency(int fd) {
    struct v4l2_frequency f = { .tuner = G2_RF_TUNER, .type = V4L2_TUNER_RF };
    if (ioctl(fd, VIDIOC_G_FREQUENCY, &f) || f.tuner != G2_RF_TUNER || f.type != V4L2_TUNER_RF)
        return 0;
    return f.frequency;
}

static inline int g2_tuner_read(int fd, struct g2_tuner *t) {
    *t = (struct g2_tuner){0};
    struct v4l2_tuner rf = { .index = G2_RF_TUNER };
    if (ioctl(fd, VIDIOC_G_TUNER, &rf) || rf.index != G2_RF_TUNER || rf.type != V4L2_TUNER_RF)
        return -1;
    /* A multi-band envelope can contain gaps. A 32-bit 1 Hz counter cannot
     * represent this band. LOW uses 62.5 Hz, otherwise 62.5 kHz. */
    if (rf.capability & (V4L2_TUNER_CAP_FREQ_BANDS | V4L2_TUNER_CAP_1HZ)) return -1;
    unsigned units = rf.capability & V4L2_TUNER_CAP_LOW ? 16000 : 16;
    unsigned lo = rf.rangelow / units + (rf.rangelow % units != 0), hi = rf.rangehigh / units;
    if (lo < G2_MIN_MHZ) lo = G2_MIN_MHZ;
    if (hi > G2_MAX_MHZ) hi = G2_MAX_MHZ;
    if (lo > hi) return -1;
    uint32_t prev = g2_frequency(fd);
    if (!prev || prev < rf.rangelow || prev > rf.rangehigh) return -1;
    *t = (struct g2_tuner){ .min_mhz = lo, .max_mhz = hi, .units = units, .previous = prev };
    return 0;
}

static inline int g2_set_frequency(int fd, uint32_t value) {
    struct v4l2_frequency f = { .tuner = G2_RF_TUNER, .type = V4L2_TUNER_RF, .frequency = value };
    return ioctl(fd, VIDIOC_S_FREQUENCY, &f);
}

static inline int g2_restore(int fd, struct g2_tuner *t) {
    if (!t->changed) return 0;
    if (g2_set_frequency(fd, t->previous) || g2_frequency(fd) != t->previous) return -1;
    t->changed = 0;
    return 0;
}

static inline int g2_tune(int fd, struct g2_tuner *t, unsigned mhz) {
    if (!t->units || mhz < t->min_mhz || mhz > t->max_mhz) return -1;
    uint32_t value = mhz * t->units; /* bounded by rangehigh / units */
    if (!t->changed && value == t->previous) return 0;
    if (g2_set_frequency(fd, value)) return -1;
    t->changed = 1;
    if (g2_frequency(fd) == value) return 0;
    /* Drivers may round silently. Keep the snapshot for cleanup if this fails. */
    g2_restore(fd, t);
    return -1;
}
