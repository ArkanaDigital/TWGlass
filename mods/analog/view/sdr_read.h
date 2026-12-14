// SPDX-License-Identifier: AGPL-3.0-or-later
/* Standard Linux SDR capture, read only. A platform bus is necessary but
 * does not identify which antenna, if any, supplies the samples. */
#pragma once
#include <linux/videodev2.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

static inline const char *sdr_check(int fd, struct v4l2_sdr_format *fmt, unsigned max_buffer,
                                    unsigned *rate) {
    struct stat st;
    struct v4l2_capability cap = {0};
    if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode)) return "UNAVAILABLE";
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap)) return "UNSUPPORTED";
    unsigned caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
    unsigned need = V4L2_CAP_SDR_CAPTURE | V4L2_CAP_TUNER | V4L2_CAP_READWRITE;
    if ((caps & need) != need || memcmp(cap.bus_info, "platform:", 9)) return "UNSUPPORTED";

    struct v4l2_format f = { .type = V4L2_BUF_TYPE_SDR_CAPTURE };
    if (ioctl(fd, VIDIOC_G_FMT, &f)) return "UNSUPPORTED";
    *fmt = f.fmt.sdr;
    if (!fmt->buffersize || fmt->buffersize > max_buffer ||
        (fmt->pixelformat != V4L2_SDR_FMT_CS8 && fmt->pixelformat != V4L2_SDR_FMT_CU8 &&
         fmt->pixelformat != V4L2_SDR_FMT_CU16LE)) return "FORMAT";

    struct v4l2_tuner tuner = {0};
    struct v4l2_frequency freq = { .type = V4L2_TUNER_SDR };
    if (ioctl(fd, VIDIOC_G_TUNER, &tuner) || tuner.type != V4L2_TUNER_SDR ||
        ioctl(fd, VIDIOC_G_FREQUENCY, &freq)) return "UNSUPPORTED";
    /* Twice the Hz per unit: LOW uses 62.5 Hz. */
    uint64_t unit = tuner.capability & V4L2_TUNER_CAP_1HZ ? 2 :
                    tuner.capability & V4L2_TUNER_CAP_LOW ? 125 : 125000;
    uint64_t twice = freq.frequency * unit;
    if (!twice || twice % 2 || twice / 2 > UINT32_MAX) return "RATE";
    *rate = twice / 2;
    return "READY";
}

/* Convert n complete I/Q pairs, leaving headroom in the discriminator. */
static inline void sdr_unpack(int16_t *samples, const uint8_t *src, unsigned n, unsigned format) {
    if (format == V4L2_SDR_FMT_CU16LE) {
        for (unsigned i = 0; i < 2*n; i++)
            samples[i] = (src[2*i] + 256 * src[2*i+1] - 32768) / 2;
    } else {
        int bias = format == V4L2_SDR_FMT_CU8 ? 128 : 0;
        for (unsigned i = 0; i < 2*n; i++)
            samples[i] = 128 * (bias ? src[i] - bias : (int8_t)src[i]);
    }
}
