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

    // Use the existing luma kernel and colour gain. Avoid sharpening FM
    // noise, without adding a pass over the picture or delaying a field.
    if (*rescue && c->cm_t3 > 0) {
        float onset = 0.5f * c->cm_t3;
        // At 20 MHz both medians begin at one rate, which would leave no room for a transition.
        float end = c->cm_t5 > c->cm_t3 ? (float)c->cm_t5 : c->cm_t3 * (10.0f / 3);
        float mix = (clicks * 10000.0f - onset) / (end - onset);
        if (mix > 0) {
            if (mix > 1) mix = 1;
            c->sharp_pct = (int)(c->sharp_pct * (1 - mix) + 0.5f);
            int sat = c->sat_pct > 0 ? c->sat_pct : 100;
            c->sat_pct = (int)(sat * (1 - 0.25f * mix) + 0.5f);
        }
    }
}
#endif
