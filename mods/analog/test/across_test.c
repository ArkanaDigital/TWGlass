// SPDX-License-Identifier: AGPL-3.0-or-later
/* Compare the direct-source horizontal scaler with its padded-row scalar reference. */
#include "../view/picture.c"
#include <stdio.h>
#include <stdlib.h>

static void reference(const uint8_t *src, int in, uint8_t *dst, const group_t *g, int groups) {
    uint8_t line[FIELD_W + 2 * GROUP];
    memset(line, src[0], GROUP);
    memcpy(line + GROUP, src, (size_t)in);
    memset(line + GROUP + in, src[in - 1], GROUP);
    for (int i = 0; i < groups; i++, dst += GROUP) {
        const uint8_t *s = line + GROUP + g->base[i];
        for (int k = 0; k < GROUP; k++) {
            const uint8_t w[4] = { g->w[0][i][k], g->w[1][i][k], g->w[2][i][k], g->w[3][i][k] };
            dst[k] = tap4(s[g->idx[0][i][k]], s[g->idx[1][i][k]], s[g->idx[2][i][k]], s[g->idx[3][i][k]], w);
        }
    }
}

int main(void) {
    uint32_t seed = 1;
    picture_init();
    for (int chroma = 0; chroma < 2; chroma++) {
        const int in = FIELD_W >> chroma, width = PIC_W >> chroma;
        const group_t *g = chroma ? &g_chroma : &g_luma;
        uint8_t *src = malloc((size_t)in);
        uint8_t *got = malloc((size_t)width), *want = malloc((size_t)width);
        if (!src || !got || !want) return 2;
        for (int trial = 0; trial < 512; trial++) {
            for (int i = 0; i < in; i++) {
                seed = seed * 1664525u + 1013904223u;
                src[i] = trial < 256 ? (uint8_t)trial :
                         trial == 256 ? (uint8_t)(i & 1 ? 255 : 0) :
                         trial == 257 ? (uint8_t)(i == 0 || i == in - 1 ? 255 : 0) :
                         (uint8_t)(seed >> 24);
            }
            reference(src, in, want, g, width / GROUP);
            across(src, in, got, g, width / GROUP);
            if (memcmp(want, got, (size_t)width)) {
                fprintf(stderr, "horizontal mismatch: chroma=%d trial=%d\n", chroma, trial);
                return 1;
            }
        }
        free(src); free(got); free(want);
    }
    puts("across: ok");
    return 0;
}
