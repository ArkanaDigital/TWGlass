// SPDX-License-Identifier: AGPL-3.0-or-later
/* What both goggles show of the link beside and in the picture. */
#ifndef HDZ_OSD_H
#define HDZ_OSD_H
#include <string.h>
#include "hdz_datalink.h"
#include "hdz_hud.h"
#include "hdz_mode.h"

static inline int link_bars(double evm_db) {
    return evm_db < -16.5 ? 4 : evm_db < -13.5 ? 3 : evm_db < -10.5 ? 2 : 1;
}

/* The flight controller's OSD (MSP DisplayPort) in the 5x7 font: letters, digits and the few signs it has;
 * Betaflight's own symbols (arrows, battery, ...) are left out. */
static inline void draw_osd(uint8_t *y, int stride, const hdz_mode_t *mode, const hdz_osd_t *o) {
    if (o->cols <= 0 || o->rows <= 0) return;
    const int cw = mode->w / o->cols, chh = mode->h / o->rows;
    int scale = cw / 6 < chh / 8 ? cw / 6 : chh / 8;
    if (scale < 1) scale = 1;
    for (int r = 0; r < o->rows && r < HDZ_OSD_ROWS; r++) {
        for (int c = 0; c < o->cols && c < HDZ_OSD_COLS; c++) {
            const uint16_t v = o->cell[r][c];
            if (!((v >= '0' && v <= '9') || (v >= 'A' && v <= 'Z') || (v && strchr(".:-/%()+=", (int)v)))) continue;
            const char s[2] = { (char)v, 0 };
            hud_text_rim(y, mode->w, mode->h, stride, c * cw + (cw - 5 * scale) / 2,
                         r * chh + (chh - 7 * scale) / 2, scale, s, 235);
        }
    }
}
#endif
