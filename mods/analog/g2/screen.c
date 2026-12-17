// SPDX-License-Identifier: AGPL-3.0-or-later
#include "screen.h"
#include "nv12.h"
#include "../n3/panel.h"
#include <string.h>

static uint8_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX * 3 / 2];
static unsigned showing;

int screen_show(const fm_cvbs_demod_t *field) {
    if (!field && !showing) return 0;
    unsigned rows = field ? (unsigned)field->out_h : showing;
    if (rows != 240 && rows != 288) return 4;
    if (field) {
        g2_nv12(picture, field);
    } else {
        size_t pixels = CVBS_OUT_W * rows;
        memset(picture, 16, pixels);
        memset(picture + pixels, 128, pixels / 2);
    }
    if (panel_present(picture, rows, 1)) return 4;
    showing = field ? rows : 0;
    return 0;
}

int screen_close(int status) {
    if (screen_show(NULL)) status = 4;
    return panel_finish(status, 1);
}
