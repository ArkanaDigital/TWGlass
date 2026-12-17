// SPDX-License-Identifier: AGPL-3.0-or-later
/* Bench source for the N3 receiver. Convert one uninterrupted CS16 capture
 * on stdin into the same IQP1 headers and IQ44 payloads used by the decoder. */
#include <stdio.h>
#include <stdlib.h>
#include "iq44.h"
#include "iq_pack.h"

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error The IQP recording uses little-endian fields
#endif

int main(void) {
    int16_t src[8192 * 2];
    uint8_t dst[8192];
    struct iqp_frame_hdr h = { .magic = IQP_MAGIC, .fmt = IQP_FMT_IQ44 };
    size_t bytes;
    while ((bytes = fread(src, 1, sizeof src, stdin))) {
        if (bytes % 4) return 1;
        h.n = bytes / 4;
        h.peak = 0;
        for (size_t i = 0; i < h.n; i += 16) {
            int a = abs(src[2*i]), b = abs(src[2*i + 1]);
            if (a > h.peak) h.peak = a;
            if (b > h.peak) h.peak = b;
        }
        // Reuse the G3 OFDM level target. The sample clock stays at 15.36 MS/s.
        h.shift = iqp_pick_shift(IQP_FMT_IQ44_20M, h.peak, h.shift);
        hdz_n3_pack_iq44(dst, src, h.n, 4, h.shift);
        if (fwrite(&h, sizeof h, 1, stdout) != 1 || fwrite(dst, 1, h.n, stdout) != h.n) return 1;
        ++h.seq;
    }
    return ferror(stdin) || fflush(stdout) != 0;
}
