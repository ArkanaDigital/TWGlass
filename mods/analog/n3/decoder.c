// SPDX-License-Identifier: AGPL-3.0-or-later
/* One recording over ADB, or a bench preview from an already configured
 * platform V4L2 SDR. Never set the radio's format, sample rate or channel. */
#include "../view/fm_cvbs_demod.h"
#include "../view/video.h"
#include "nv12.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define WINDOW ((N3_RATE / 1000u) * N3_CAPTURE_MS)
static fm_cvbs_demod_t demod;
static int16_t samples[CVBS_PIECE * 2];
#ifdef N3_NOTICES
static const char notices[] __attribute__((used)) = N3_NOTICES;
#endif
_Static_assert(CVBS_OUT_W % 16 == 0 && CVBS_OUT_H_MAX % 2 == 0, "NV12 field dimensions");
static uint8_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX * 3 / 2];
static unsigned pos, lines, good, locked, height;

/* Keep the PLL running between pictures. Only publish a recent, completed
 * field, never the one the demodulator is still drawing. */
static int process(unsigned n, int iq) {
    int complete = iq ? fm_cvbs_process_i16(&demod, samples, n)
                      : fm_cvbs_process_phase8(&demod, (uint8_t *)samples, n);
    pos += n;
    if (complete) {
        unsigned total = demod.line_ctr - lines;
        unsigned on_time = demod.hsync_on_time - good;
        locked = total >= 200 && on_time * 100 >= total * LINES_VIDEO ? locked + 1 : 0;
        lines = demod.line_ctr;
        good = demod.hsync_on_time;
        if (pos + N3_RATE / 40u >= WINDOW && locked >= 2 &&
            (demod.out_h == 240 || demod.out_h == 288)) {
            height = demod.out_h;
            n3_nv12(demod.fb, picture, CVBS_OUT_W, height);
        }
    }
    if (pos < WINDOW) return 0;
    if (locked < 2 || !height) {
        // A different video standard can appear after a dropout.
        if (iq) fm_cvbs_init(&demod, N3_RATE, 1);
        lines = good = locked = 0;
        if (fwrite("NONE", 1, 4, stdout) != 4) return 4;
    } else {
        size_t bytes = CVBS_OUT_W * height * 3 / 2;
        if (fwrite(height == 240 ? "NTSC" : "PAL ", 1, 4, stdout) != 4 ||
            fwrite(picture, 1, bytes, stdout) != bytes) return 4;
    }
    pos = height = 0;
    return fflush(stdout) ? 4 : 0;
}

static const char *check_input(int fd, struct v4l2_sdr_format *fmt) {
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
    if (!fmt->buffersize || fmt->buffersize > N3_MAX_BUFFER ||
        (fmt->pixelformat != V4L2_SDR_FMT_CS8 && fmt->pixelformat != V4L2_SDR_FMT_CU8 &&
         fmt->pixelformat != V4L2_SDR_FMT_CU16LE)) return "FORMAT";

    struct v4l2_tuner tuner = {0};
    struct v4l2_frequency freq = { .type = V4L2_TUNER_SDR };
    if (ioctl(fd, VIDIOC_G_TUNER, &tuner) || tuner.type != V4L2_TUNER_SDR ||
        ioctl(fd, VIDIOC_G_FREQUENCY, &freq)) return "UNSUPPORTED";
    /* Twice the Hz per unit: LOW uses 62.5 Hz. */
    uint64_t unit = tuner.capability & V4L2_TUNER_CAP_1HZ ? 2 :
                    tuner.capability & V4L2_TUNER_CAP_LOW ? 125 : 125000;
    return freq.frequency * unit == 2ull * N3_RATE ? "READY" : "RATE";
}

static int preview(int fd, const struct v4l2_sdr_format *fmt) {
    static uint8_t buf[N3_MAX_BUFFER];
    const int wide = fmt->pixelformat == V4L2_SDR_FMT_CU16LE;
    const unsigned stride = wide ? 4 : 2;
    struct pollfd input = { .fd = fd, .events = POLLIN };
    for (;;) {
        if (poll(&input, 1, N3_TIMEOUT_MS) != 1 || !(input.revents & POLLIN)) return 3;
        ssize_t size = read(fd, buf, fmt->buffersize);
        if (size < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (size <= 0 || size % stride) return 3;
        for (unsigned offset = 0; offset < (unsigned)size;) {
            unsigned n = (size - offset) / stride;
            if (n > CVBS_PIECE) n = CVBS_PIECE;
            if (n > WINDOW - pos) n = WINDOW - pos;
            const uint8_t *src = buf + offset;
            if (wide) {
                for (unsigned i = 0; i < 2*n; i++)
                    samples[i] = (src[2*i] + 256 * src[2*i+1] - 32768) / 2;
            } else {
                int bias = fmt->pixelformat == V4L2_SDR_FMT_CU8 ? 128 : 0;
                for (unsigned i = 0; i < 2*n; i++)
                    samples[i] = 128 * (bias ? src[i] - bias : (int8_t)src[i]);
            }
            if (process(n, 1)) return 4;
            offset += n * stride;
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    fm_cvbs_init(&demod, N3_RATE, 1);
    int probe = !strcmp(argv[1], "probe");
    if (probe || !strcmp(argv[1], "preview")) {
        int fd = open(N3_SOURCE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        struct v4l2_sdr_format fmt = {0};
        const char *status = check_input(fd, &fmt);
        int rc = probe ? puts(status) < 0 : strcmp(status, "READY") ? 3 : preview(fd, &fmt);
        if (fd >= 0) close(fd);
        return rc;
    }
    const int iq = !strcmp(argv[1], "cs16");
    if (!iq && strcmp(argv[1], "phase8")) return 2;
    // Raw ADB exec cannot half-close stdin. Read exactly one window.
    do {
        unsigned n = WINDOW - pos < CVBS_PIECE ? WINDOW - pos : CVBS_PIECE;
        if (fread(samples, iq ? 4 : 1, n, stdin) != n) return 3;
        if (process(n, iq)) return 4;
    } while (pos);
    return 0;
}
