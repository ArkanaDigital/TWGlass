// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef N3_PICTURE_H
#define N3_PICTURE_H
#include "cvbs.h"

enum { N3_CUSTOM, N3_AUTO, N3_SHARP, N3_RESCUE };

static inline int n3_click_width(int choice)
{
    return choice == 1 ? 0 : choice == 2 ? 3 : choice == 3 ? 5 : -1;
}

// Work on the decoder's copy. Switching back to Custom restores the saved filters.
// Auto follows the existing click-rate EMA, with hysteresis around the median-3 threshold.
static inline void n3_picture(cvbs_cfg_t *c, int preset, float clicks, int *rescue)
{
    if (preset == N3_CUSTOM) return;
    if (preset == N3_AUTO) {
        float rate = clicks * 10000.0f;
        if (rate > c->cm_t3) *rescue = 1;
        else if (rate < 0.5f * c->cm_t3) *rescue = 0;
    } else {
        *rescue = preset == N3_RESCUE;
    }
    c->no_tnr = c->no_nzhide = !*rescue;
    c->click_med = -1;
}
#endif
