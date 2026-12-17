// SPDX-License-Identifier: AGPL-3.0-or-later
/* Compile against the pinned receiver. Compare all NV12 bytes, including
 * stride padding and short final macroblock rows, with its serial decoder. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../view/decode.h"

int main(void) {
    hdz_blocks_init();
    uint8_t *cells = malloc(HDZ_MAX_STREAM);
    assert(cells);
    for (size_t i = 0; i < HDZ_MAX_STREAM; ++i) cells[i] = (uint8_t)(i * 31 + i / 41);
    decoder d = {0};
    decoder_start(&d);
    assert(d.running);
    for (int i = 0; i < HDZ_NUM_MODES; ++i) {
        const hdz_mode_t *m = HDZ_MODES[i];
        int stride = (m->w + 63) & ~63;
        size_t y = (size_t)stride * m->h, size = y + y / 2;
        uint8_t *a = malloc(size), *b = malloc(size);
        assert(a && b);
        for (int pass = 0; pass < 3; ++pass) {
            size_t n = hdz_mode_stream(m) - (size_t)pass * 47;
            memset(a, 0xcd, size);
            memset(b, 0xcd, size);
            hdz_decode_frame_nv12(m, cells, n, a, a + y, stride);
            decode_picture(&d, m, cells, n, b, b + y, stride);
            assert(!memcmp(a, b, size));
        }
        free(a);
        free(b);
    }
    decoder_stop(&d);
    free(cells);
    return 0;
}
