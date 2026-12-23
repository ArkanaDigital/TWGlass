// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../view/scale.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void check_plane(const uint8_t *src, int ss, int sw, int sh,
                        const uint8_t *dst, int ds, int dw, int dh, int unit)
{
    for (int y = 0; y < dh; ++y) {
        int row = (int)((y + 0.5) * sh / dh);
        for (int x = 0; x < dw / unit; ++x) {
            int col = (int)((x + 0.5) * sw / dw);
            for (int k = 0; k < unit; ++k)
                assert(dst[y * ds + unit * x + k] == src[row * ss + unit * col + k]);
        }
        for (int x = dw; x < ds; ++x) assert(dst[y * ds + x] == 0xcd);
    }
}

static void check_frame(int sw, int sh, int shape, int width, int height, int padded, int parts)
{
    int dw, dh;
    hdz_dimensions(sw, sh, shape, &dw, &dh);
    assert(dw == width && dh == height);
    int ss = padded ? (sw + 31) & ~31 : sw;
    int ds = padded ? (dw + 255) & ~255 : dw;
    uint8_t *src = malloc(ss * sh * 3 / 2);
    uint8_t *dst = malloc(ds * dh * 3 / 2);
    assert(src && dst);
    for (int y = 0; y < sh * 3 / 2; ++y)
        for (int x = 0; x < ss; ++x)
            src[ss * y + x] = (uint8_t)(x * 71 + y * 23);
    memset(dst, 0xcd, ds * dh * 3 / 2);
    uint8_t *suv = src + ss * sh, *duv = dst + ds * dh;
    for (int part = parts; part-- > 0;)
        hdz_scale_nv12(src, suv, ss, sw, sh, dst, duv, ds, dw, dh, part, parts);
    check_plane(src, ss, sw, sh, dst, ds, dw, dh, 1);
    check_plane(suv, ss, sw, sh / 2, duv, ds, dw, dh / 2, 2);
    free(src);
    free(dst);
}

int main(void)
{
    for (int pad = 0; pad <= 1; ++pad) for (int parts = 1; parts <= 7; parts += 3) {
        const int modes[][2] = { {720, 536}, {960, 720}, {1440, 1080} };
        for (int i = 0; i < 3; ++i) {
            int w = modes[i][0], h = modes[i][1];
            check_frame(w, h, HDZ_SHAPE_43, 1440, 1080, pad, parts);
            check_frame(w, h, HDZ_SHAPE_169, 1920, 1080, pad, parts);
            check_frame(w, h, HDZ_SHAPE_2X, 1440, h == 536 ? 1072 : 1080, pad, parts);
        }
    }
    return 0;
}
