// SPDX-License-Identifier: AGPL-3.0-or-later
// The aircraft's OSD text in the picture: every character in its own cell, and nothing for a symbol that the font lacks.
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../view/osd.h"

int main(void) {
    static const hdz_mode_t sizes[] = { { .w = 720, .h = 536 }, { .w = 960, .h = 720 }, { .w = 1280, .h = 720 } };
    static uint8_t y[1280 * 720];
    static hdz_osd_t osd;
    for (unsigned s = 0; s < 3; s++) {
        const hdz_mode_t *m = &sizes[s];
        for (int wide = 0; wide < 2; wide++) {
            osd = (hdz_osd_t){ .cols = wide ? 53 : 50, .rows = wide ? 20 : 18 };
            const int cw = m->w / osd.cols, ch = m->h / osd.rows, right = osd.cols - 1, last = osd.rows - 1;
            osd.cell[0][0] = 'B';
            osd.cell[0][1] = 0x90;              /* Betaflight's battery */
            osd.cell[0][2] = 0x100 | 'A';       /* its second page of symbols */
            osd.cell[last][right] = '9';
            memset(y, 60, sizeof y);
            draw_osd(y, m->w, m, &osd);
            int first = 0, end = 0;
            for (int i = 0; i < m->w * m->h; i++) {
                const int c = i % m->w / cw, r = i / m->w / ch;
                if (y[i] == 60) continue;
                assert((!c && !r) || (c == right && r == last));
                if (r) end += y[i] == 235; else first += y[i] == 235;
            }
            assert(first > 40 && end > 40);
            osd.cols = 0;                       /* the stream begins again: no text until the aircraft sends it */
            memset(y, 60, sizeof y);
            draw_osd(y, m->w, m, &osd);
            for (int i = 0; i < m->w * m->h; i++) assert(y[i] == 60);
        }
    }
    assert(link_bars(-22) == 4 && link_bars(-15) == 3 && link_bars(-12) == 2 && link_bars(-6) == 1 && link_bars(0) == 1);
    return 0;
}
