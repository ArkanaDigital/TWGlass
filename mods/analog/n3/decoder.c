// SPDX-License-Identifier: AGPL-3.0-or-later
/* Standalone ARM64 receiver backend. Input is baseband on stdin, never a
 * device node. The USB client supplies exactly one window: raw ADB exec
 * cannot half-close stdin while it waits for the decoded picture. */
#include "../view/fm_cvbs_demod.h"
#include "../view/video.h"
#include <stdio.h>
#include <string.h>

#define WINDOW ((N3_RATE / 1000u) * N3_CAPTURE_MS)
static fm_cvbs_demod_t demod;
static int16_t samples[CVBS_PIECE * 2];
static uint32_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX];

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const int iq = !strcmp(argv[1], "cs16");
    if (!iq && strcmp(argv[1], "phase8")) return 2;

    fm_cvbs_init(&demod, N3_RATE, 1);
    unsigned lines = 0, good = 0, locked = 0, height = 0;
    for (unsigned pos = 0; pos < WINDOW; pos += CVBS_PIECE) {
        const unsigned n = WINDOW - pos < CVBS_PIECE ? WINDOW - pos : CVBS_PIECE;
        if (fread(samples, iq ? 4 : 1, n, stdin) != n) return 3;
        int complete = iq ? fm_cvbs_process_i16(&demod, samples, n)
                          : fm_cvbs_process_phase8(&demod, (uint8_t *)samples, n);
        if (!complete) continue;
        unsigned total = demod.line_ctr - lines;
        unsigned on_time = demod.hsync_on_time - good;
        locked = total >= 200 && on_time * 100 >= total * LINES_VIDEO ? locked + 1 : 0;
        lines = demod.line_ctr;
        good = demod.hsync_on_time;
        // Freeze a complete field before the next one starts overwriting the framebuffer.
        if (pos + N3_RATE / 40u >= WINDOW && locked >= 2 &&
            (demod.out_h == 240 || demod.out_h == 288)) {
            height = demod.out_h;
            memcpy(picture, demod.fb, CVBS_OUT_W * height * sizeof(*picture));
        }
    }
    if (locked < 2 || !height)
        return fwrite("NONE", 1, 4, stdout) != 4;
    size_t pixels = CVBS_OUT_W * height;
    if (fwrite(height == 240 ? "NTSC" : "PAL ", 1, 4, stdout) != 4) return 4;
    return fwrite(picture, sizeof(*picture), pixels, stdout) != pixels || fflush(stdout);
}
