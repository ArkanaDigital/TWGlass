// SPDX-License-Identifier: AGPL-3.0-or-later
/* G2 feasibility build. A compatible platform SDR must already be running.
 * No USB path, tuning, firmware operations, or stock display takeover. */
#include "../view/fm_cvbs_demod.h"
#include "../view/video.h"
#include "../view/sdr_read.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#ifdef G2_NOTICE
static const char notice[] __attribute__((used)) = G2_NOTICE;
#endif
#ifdef G2_SDL
#include "display.h"
#endif

static fm_cvbs_demod_t video;
static uint8_t raw[G2_MAX_BUFFER];
static int16_t iq[CVBS_PIECE * 2];
static unsigned lines, syncs, previous, visible;
static uint8_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX * 2];
static int picture_h;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int accepts(unsigned rate) {
    static const unsigned rates[] = { G2_RATES };
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        if (rate == rates[i]) return 1;
    return 0;
}

static void reset(unsigned rate) {
    fm_cvbs_init(&video, rate, 1);
    lines = syncs = previous = visible = 0;
    picture_h = 0;
}

/* Lock on two complete fields with matching line counts. The demodulator
 * can keep drawing through a dropout, so a field boundary alone isn't sync. */
static int field_ready(void) {
    unsigned n = video.line_ctr - lines, good = video.hsync_on_time - syncs;
    lines = video.line_ctr;
    syncs = video.hsync_on_time;
    unsigned height = n >= 255 && n <= 270 ? 240 : n >= 305 && n <= 320 ? 288 : 0;
    if (!video.hsync_locked || good * 100 < n * LINES_VIDEO || (int)height != video.out_h)
        height = 0;
    int ready = height && previous == height;
    previous = height;
    return ready;
}

/* Measure the local CPU even if there is no SDR driver. Generate one full
 * PAL frame before timing so the measurement includes unpacking and decoding
 * one second of CU8, without timing a simulated source or a display. */
static int bench(void) {
    const unsigned rates[] = { G2_RATES };
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        unsigned rate = rates[i], frame = rate / 25;
        uint8_t *pattern = malloc(2 * frame);
        if (!pattern) return 6;
        uint8_t sine[256];
        for (int k = 0; k < 256; k++) sine[k] = 128 + 100 * sin(k * M_PI / 128);
        double phase = 0;
        for (unsigned k = 0; k < frame; k++) {
            double us = k * 1e6 / rate;
            unsigned h = (unsigned)(us / 32), f = h % 625;
            double pulse = f >= 18 ? (h % 2 ? 0 : 4.7) : f >= 6 && f < 12 ? 27.1 : 2.3;
            double x = us - (h / 2) * 64;
            double mhz = us - h * 32 < pulse ? -2.69 : f >= 42 && x > 11 && x < 36 ? 1.1 : -1.59;
            phase += mhz * 256e6 / rate;
            unsigned a = (unsigned)(int)phase;
            pattern[2*k] = sine[(a + 64) & 255];
            pattern[2*k+1] = sine[a & 255];
        }
        reset(rate);
        unsigned fields = 0;
        uint64_t start = now_ms();
        for (unsigned j = 0; j < 25; j++) {
            for (unsigned at = 0; at < frame; at += CVBS_PIECE) {
                unsigned n = frame - at < CVBS_PIECE ? frame - at : CVBS_PIECE;
                sdr_unpack(iq, pattern + 2*at, n, V4L2_SDR_FMT_CU8);
                if (fm_cvbs_process_i16(&video, iq, n) && field_ready() && video.out_h == 288)
                    fields++;
            }
        }
        uint64_t elapsed = now_ms() - start;
        free(pattern);
        printf("SYNTHETIC rate=%u PAL=%u decode_ms=%llu input_ms=1000\n",
               rate, fields, (unsigned long long)elapsed);
        if (fields < 40 || video.out_y[144][160] < 180 || video.out_y[144][480] > 70) return 5;
    }
    return 0;
}

/* The demodulator draws the next field in place. Preserve the last complete
 * field near the end of a headless capture, without copying during live view. */
static void remember(void) {
    picture_h = video.out_h;
    size_t pixels = (size_t)CVBS_OUT_W * picture_h;
    memcpy(picture, video.out_y, pixels);
    memcpy(picture + pixels, video.out_c[0], pixels/2);
    memcpy(picture + pixels + pixels/2, video.out_c[1], pixels/2);
}

static int frame(void) {
    if (!picture_h) return 5;
    int ntsc = picture_h == 240;
    size_t bytes = (size_t)CVBS_OUT_W * picture_h * 2;
    if (printf("YUV4MPEG2 W%d H%d F%s Ip A%s C422\nFRAME\n",
               CVBS_OUT_W, picture_h, ntsc ? "60000:1001" : "50:1", ntsc ? "1:2" : "3:5") < 0 ||
        fwrite(picture, 1, bytes, stdout) != bytes || fflush(stdout)) return 6;
    return 0;
}

static int receive(int fd, const struct v4l2_sdr_format *fmt, unsigned rate, int view, int snapshot) {
    unsigned stride = fmt->pixelformat == V4L2_SDR_FMT_CU16LE ? 4 : 2;
    unsigned ntsc = 0, pal = 0;
    uint64_t count = 0, last_frame = 0, last_input = now_ms();
    struct pollfd p = { .fd = fd, .events = POLLIN };
    reset(rate);
    while (view || count < rate) {
#ifdef G2_SDL
        if (view && display_quit()) return 0;
#endif
        int ready = poll(&p, 1, 20);
        if (ready < 0 && errno == EINTR) continue;
        uint64_t now = now_ms();
        if (visible && now - last_frame >= G2_SIGNAL_MS) {
#ifdef G2_SDL
            if (view) display_clear();
#endif
            reset(rate);
        }
        if (ready < 0 || (ready && !(p.revents & POLLIN)) || now - last_input >= G2_TIMEOUT_MS)
            return 3;
        if (!ready) continue;
        ssize_t bytes = read(fd, raw, fmt->buffersize);
        if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (bytes <= 0 || bytes % stride) return 3;
        last_input = now;
        unsigned total = bytes / stride;
        if (!view && total > rate - count) total = rate - count;
        for (unsigned offset = 0; offset < total;) {
            unsigned n = total - offset;
            if (n > CVBS_PIECE) n = CVBS_PIECE;
            sdr_unpack(iq, raw + offset * stride, n, fmt->pixelformat);
            offset += n;
            count += n;
            if (!fm_cvbs_process_i16(&video, iq, n)) continue;
            if (!field_ready()) {
                if (visible) {
#ifdef G2_SDL
                    if (view) display_clear();
#endif
                    reset(rate);
                }
                continue;
            }
            if (video.out_h == 240) ntsc++;
            else pal++;
            visible = 1;
            last_frame = now_ms();
            if (snapshot && count + rate / 40u >= rate) remember();
#ifdef G2_SDL
            if (view && display_field(&video)) return 4;
#endif
        }
    }
    if (snapshot) return frame();
    printf("NTSC=%u PAL=%u final=%s\n", ntsc, pal,
           !visible ? "NONE" : video.out_h == 240 ? "NTSC" : "PAL");
    return visible ? 0 : 5;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "bench")) return bench();
    int probe = !strcmp(argv[1], "probe"), snapshot = !strcmp(argv[1], "frame"), view = 0;
#ifdef G2_SDL
    view = !strcmp(argv[1], "view");
#endif
    if (!probe && !view && !snapshot && strcmp(argv[1], "check")) return 2;
    int fd = open(G2_SOURCE, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    unsigned rate = 0;
    struct v4l2_sdr_format fmt = {0};
    const char *status = sdr_check(fd, &fmt, G2_MAX_BUFFER, &rate);
    if (rate && !accepts(rate)) status = "RATE";
    int rc = 1;
    if (strcmp(status, "READY")) fprintf(snapshot ? stderr : stdout, "%s\n", status);
    else if (probe) {
        printf("SDR_INPUT rate=%u\n", rate);
        rc = 0;
    } else {
#ifdef G2_SDL
        if (view && display_open()) rc = 4;
        else
#endif
        rc = receive(fd, &fmt, rate, view, snapshot);
#ifdef G2_SDL
        if (view) display_close();
#endif
        if (rc == 3) fputs("Input stalled, incomplete or disconnected.\n", stderr);
        if (rc == 4) fputs("Local display unavailable.\n", stderr);
    }
    if (fd >= 0) close(fd);
    return rc;
}
