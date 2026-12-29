// SPDX-License-Identifier: GPL-3.0-or-later
// The N3's signal card beside a 4:3 picture: the goggles' battery stands in it, and a digital link's own quality sets the bars.
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g3_analog_hud.h"

static g3h_cache_t c;

static unsigned drawn(const g3h_params_t *p, uint32_t *copy)
{
    const unsigned before = c.changes;
    g3h_update_cache(&c, p);
    assert(c.main_valid && c.main_w * c.main_h <= G3H_MAIN_CAP && c.main_y + c.main_h < 1080);
    memcpy(copy, c.main_px, sizeof c.main_px);
    return c.changes - before;
}

/* The first and last row in which two cards of one size differ. */
static void between(const uint32_t *a, const uint32_t *b, int *first, int *last)
{
    *first = -1;
    for (int i = 0; i < c.main_w * c.main_h; i++)
        if (a[i] != b[i]) { *last = i / c.main_w; if (*first < 0) *first = *last; }
}

int main(void)
{
    static uint32_t full[G3H_MAIN_CAP], low[G3H_MAIN_CAP], weak[G3H_MAIN_CAP];
    for (int side = G3H_SIDE_RIGHT; side <= G3H_SIDE_LEFT; side++)
        for (int size = 0; size < G3H_SIZE_COUNT; size++)
            for (int picture = 0; picture < 2; picture++) {
                g3h_params_t p = { .hud_side = side, .hud_layout = G3H_LAY_SIDE_MID, .hud_size = size, .is_4_3 = 1, .ant_sel = 1,
                                   .band_idx = 5, .ch_idx = 3, .sig_db = -50, .cvbs_ok = picture, .bars = 4 * picture, .bat_pct = 69 };
                int first, last = 0, red = 0;
                c.main_valid = 0;
                assert(drawn(&p, full) == 1 && !drawn(&p, full));
                p.bat_pct = 12;
                assert(drawn(&p, low) == 1);
                between(full, low, &first, &last);
                assert(first > c.main_h * 2 / 3 && last < c.main_h - 1);
                for (int i = first * c.main_w; i < last * c.main_w; i++) red += low[i] == 0xffff4d57u;
                assert(red > 20);
                p.bars = picture;                   /* as strong as before, but hardly a picture */
                assert(drawn(&p, weak) == (unsigned)picture);
                if (picture) between(low, weak, &first, &last);
                assert(!picture || first < c.main_h / 2);
                for (int layout = G3H_LAY_BAR; layout <= G3H_LAY_SIDE_MID; layout++) {
                    p.hud_layout = layout;
                    p.ant_sel = 5;
                    assert(drawn(&p, full) == 1);
                    const int dual_height = c.main_h;
                    p.ant_sel = 9;
                    assert(drawn(&p, low) == 1 && !drawn(&p, low));
                    /* One signal readout for four inputs. No extra rows or stale pixels on fallback. */
                    if (layout == G3H_LAY_SIDE_MID && picture) assert(c.main_h < dual_height);
                    else assert(c.main_h == dual_height);
                    assert(memcmp(full, low, c.main_h * c.main_w * sizeof *low));
                    p.ant_sel = 5;
                    assert(drawn(&p, weak) == 1 && c.main_h == dual_height);
                    assert(!memcmp(full, weak, c.main_h * c.main_w * sizeof *weak));
                }
            }
    return 0;
}
