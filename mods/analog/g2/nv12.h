// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../view/fm_cvbs_demod.h"
#include <string.h>

/* G2 already emits limited-range BT.709 4:2:2. Keep its luma and average
 * each pair of chroma rows while interleaving Cb and Cr. */
static inline void g2_nv12(uint8_t *dst, const fm_cvbs_demod_t *field) {
    size_t pixels = CVBS_OUT_W * field->out_h;
    memcpy(dst, field->out_y, pixels);
    uint8_t *uv = dst + pixels;
    for (int y = 0; y < field->out_h; y += 2) {
        for (int x = 0; x < CVBS_OUT_W / 2; ++x) {
            *uv++ = (field->out_c[0][y][x] + field->out_c[0][y+1][x] + 1) / 2;
            *uv++ = (field->out_c[1][y][x] + field->out_c[1][y+1][x] + 1) / 2;
        }
    }
}
