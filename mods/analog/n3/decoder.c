// SPDX-License-Identifier: AGPL-3.0-or-later
/* One recording over ADB, or a bench preview from an existing V4L2 SDR
 * or SHM3 producer. Never set the radio's format, sample rate or channel. */
#include "../view/fm_cvbs_demod.h"
#include "../view/video.h"
#include "nv12.h"
#include "diversity.h"
#include <errno.h>
#include <fcntl.h>
#include "../view/sdr_read.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WINDOW ((N3_RATE / 1000u) * N3_CAPTURE_MS)
#define RECENT (N3_RATE / 40u)
_Static_assert(N3_AP_RATE > 0 && N3_AP_RATE < N3_RATE, "N3 AP window must fit the full capture");
static fm_cvbs_demod_t demod;
static int16_t samples[CVBS_PIECE * 2];
#ifdef N3_NOTICES
static const char notices[] __attribute__((used)) = N3_NOTICES;
#endif
_Static_assert(CVBS_OUT_W % 16 == 0 && CVBS_OUT_H_MAX % 2 == 0, "NV12 field dimensions");
static uint8_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX * 3 / 2];
static unsigned pos, lines, good, previous, height;

#ifdef N3_BUILD
#include "panel.h"
static int panel, live;
#endif

static int send_field(unsigned rows) {
#ifdef N3_BUILD
    if (panel) return panel_present(picture, rows, live);
#endif
    if (!rows) {
        if (fwrite("NONE", 1, 4, stdout) != 4) return 4;
    } else {
        size_t bytes = CVBS_OUT_W * rows * 3 / 2;
        if (fwrite(rows == 240 ? "NTSC" : "PAL ", 1, 4, stdout) != 4 ||
            fwrite(picture, 1, bytes, stdout) != bytes) return 4;
    }
    return fflush(stdout) ? 4 : 0;
}

#include "shm3.h"

/* Keep the PLL running between pictures. Only publish a recent, completed
 * field, never the one the demodulator is still drawing. */
static void field_done(int recent) {
    unsigned total = demod.line_ctr - lines;
    unsigned on_time = demod.hsync_on_time - good;
    unsigned current = total >= 200 && on_time * 100 >= total * LINES_VIDEO ? demod.out_h : 0;
    lines = demod.line_ctr;
    good = demod.hsync_on_time;
    if (recent) {
        // A short field or a standard change must not expose rows from an older capture.
        height = current == previous && demod.rendered_rows == current ? current : 0;
        if (height) n3_nv12(demod.fb, picture, CVBS_OUT_W, height);
    }
    previous = current;
    demod.rendered_rows = 0;
}

static int process(unsigned n, int iq) {
    // Publish in the final 25 ms. Render one full field earlier for either standard.
    demod.skip_pixels = pos + n + 2 * RECENT < WINDOW;
    int complete = iq ? fm_cvbs_process_i16(&demod, samples, n)
                      : fm_cvbs_process_phase8(&demod, (uint8_t *)samples, n);
    pos += n;
    if (complete) field_done(pos + RECENT >= WINDOW);
    if (pos < WINDOW) return 0;
    if (!height) {
        // A different video standard can appear after a dropout.
        if (iq) fm_cvbs_init(&demod, N3_RATE, 1);
        lines = good = previous = 0;
    }
    int rc = send_field(height);
    pos = height = 0;
    return rc;
}

// TamairNV/analog-n3 FM-S8: 127 signed codes per pi radians. Feed the
// discriminator output to the line decoder directly, avoiding a trip through phase8.
static void decode_fms8(const int8_t *data, unsigned rate) {
    const unsigned window = rate / 1000u * N3_CAPTURE_MS, recent = rate / 40u;
    fm_cvbs_init(&demod, rate, 1);
    lines = good = previous = height = 0;
    for (unsigned at = 0; at < window; at += CVBS_PIECE) {
        unsigned n = window - at < CVBS_PIECE ? window - at : CVBS_PIECE;
        demod.skip_pixels = at + n + 2 * recent < window;
        if (fm_cvbs_process_fms8(&demod, data + at, n)) field_done(at + n + recent >= window);
    }
}

static int fms8_recording(int short_window) {
    const unsigned count = short_window ? N3_AP_RATE / 1000u * N3_CAPTURE_MS : WINDOW;
    int8_t *data = malloc(count);
    if (!data) return 3;
    if (fread(data, 1, count, stdin) != count) { free(data); return 3; }
    // BBD1 marks missing samples with runs of at least 256 extreme values.
    // Preserve isolated peaks and the duration of each gap across piece boundaries.
    for (unsigned i = 0; i < count;) {
        unsigned start = i;
        while (i < count && (data[i] == INT8_MIN || data[i] == INT8_MAX)) ++i;
        if (i - start >= 256) memset(data + start, 0, i - start);
        if (i == start) ++i;
    }
    // The recording has no sample clock. Retry at the N3 AP rate only on
    // loss of sync, using the same bounded input and a fresh timing loop.
    if (!short_window) decode_fms8(data, N3_RATE);
    if (!height) decode_fms8(data, N3_AP_RATE);
    free(data);
    return send_field(height);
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
            sdr_unpack(samples, src, n, fmt->pixelformat);
            if (process(n, 1)) return 4;
            offset += n * stride;
        }
    }
}

/* A producer may write partial blocks. Never wait indefinitely for the rest,
 * or accept a truncated block as a clean shutdown. */
static int stream_block(int8_t *dst, size_t size) {
    struct pollfd in = { .fd = STDIN_FILENO, .events = POLLIN };
    for (size_t at = 0; at < size;) {
        if (poll(&in, 1, N3_TIMEOUT_MS) != 1 || !(in.revents & (POLLIN | POLLHUP))) return -1;
        ssize_t got = read(in.fd, dst + at, size - at);
        if (got < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (got <= 0) return !got && !at ? 0 : -1;
        at += (size_t)got;
    }
    return 1;
}

static void diversity_lock_reset(void) {
    fm_cvbs_init(&demod, N3_RATE, 1);
    demod.despike = CVBS_CLICK_IMPULSES;
    demod.steady_black = 1;
    lines = good = previous = height = 0;
}

/* Live sources deliver synchronized sample groups on stdin. They carry
 * no USB framing. Present each completed field without the replay window. */
static int diversity(int continuous) {
    static n3_diversity_t receiver;
    static int8_t iq[CVBS_PIECE * 8];
    uint8_t *phase = (uint8_t *)samples;
    unsigned quiet = 0, locked = 0, unlocked = 0;
    _Static_assert(CVBS_PIECE <= IQLP_MAX, "diversity block too large");
    n3_diversity_init(&receiver);
    diversity_lock_reset();
    do {
        unsigned n = continuous || WINDOW - pos >= CVBS_PIECE ? CVBS_PIECE : WINDOW - pos;
        if (continuous) {
            int rc = stream_block(iq, 8 * n);
            if (rc <= 0) return rc ? 3 : 0;
        } else if (fread(iq, 1, 8 * n, stdin) != 8 * n) return 3;
        unsigned mask = n3_diversity_phase(&receiver, iq, n, phase);
        if (!continuous) {
            int rc = process(n, 0);
            if (rc) return rc;
            continue;
        }
        // Noise can change on every lane without producing any valid sync.
        // Allow extra time for initial PAL/NTSC detection. Once locked, a
        // missing pair of fields invalidates the last displayed picture.
        unlocked += n;
        if (mask && fm_cvbs_process_phase8(&demod, phase, n)) {
            field_done(1);
            if (height) {
                locked = 1;
                quiet = unlocked = 0;
                if (send_field(height)) return 4;
            }
        }
        if (!mask || unlocked >= (locked ? 2 : 4) * RECENT) {
            if (!quiet && send_field(0)) return 4;
            if (!quiet || unlocked > n) diversity_lock_reset();
            quiet = 1;
            locked = unlocked = 0;
        }
    } while (continuous || pos);
    return 0;
}

static int decode(const char *mode) {
    if (!strcmp(mode, "probe-shared")) return shared_video(1);

    if (!strcmp(mode, "preview-shared")) return shared_video(0);
    if (!strcmp(mode, "fms8")) return fms8_recording(0);
    if (!strcmp(mode, "fms8-ap")) return fms8_recording(1);
    if (!strcmp(mode, "iq8x4")) return diversity(0);
    if (!strcmp(mode, "stream-iq8x4")) return diversity(1);
    fm_cvbs_init(&demod, N3_RATE, 1);
    int probe = !strcmp(mode, "probe");
    if (probe || !strcmp(mode, "preview")) {
        int fd = open(N3_SOURCE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        struct v4l2_sdr_format fmt = {0};
        unsigned rate = 0;
        const char *status = sdr_check(fd, &fmt, N3_MAX_BUFFER, &rate);
        if (rate && rate != N3_RATE) status = "RATE";
        int rc = probe ? puts(status) < 0 : strcmp(status, "READY") ? 3 : preview(fd, &fmt);
        if (fd >= 0) close(fd);
        return rc;
    }
    const int iq = !strcmp(mode, "cs16");
    if (!iq && strcmp(mode, "phase8")) return 2;
    // Raw ADB exec cannot half-close stdin. Read exactly one window.
    do {
        unsigned n = WINDOW - pos < CVBS_PIECE ? WINDOW - pos : CVBS_PIECE;
        if (fread(samples, iq ? 4 : 1, n, stdin) != n) return 3;
        if (process(n, iq)) return 4;
    } while (pos);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
#ifdef N3_BUILD
    if (!strncmp(argv[1], "panel-", 6)) {
        const char *mode = argv[1] + 6;
        if (!strncmp(mode, "probe", 5)) return 2;
        panel = 1;
        live = !strcmp(mode, "preview") || !strcmp(mode, "preview-shared") || !strcmp(mode, "stream-iq8x4");
        return panel_finish(decode(mode), live);
    }
#endif
    return decode(argv[1]);
}
