/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Channel navigation is independent of the display backend. */
#ifndef TG_CHANNEL_NAV_H
#define TG_CHANNEL_NAV_H

#include <stdlib.h>
#include "tg_ui.h"

static const char *const TG_CHANNEL_BANDS[11] = { "A","B","E","F","R","L","D","U","O","H","X" };

/* Band and channel are zero-based. Unseen means no reading from the last search. */
typedef struct { int band, ch, freq, dbm, hit, rms, unseen; } tg_channel;

static inline int tg_channel_band(char letter)
{
    for (int i = 0; i < 11; i++) if (TG_CHANNEL_BANDS[i][0] == letter) return i;
    return -1;
}

/* Empty cells are not selectable. */
static inline int tg_grid_move(const tg_channel *rows, int n, int at, int key)
{
    const tg_channel *e = &rows[at];
    const int vertical = key == TG_UI_UP || key == TG_UI_DOWN;
    const int dir = key == TG_UI_UP || key == TG_UI_LEFT ? -1 : 1;
    int best = at, distance = 1000;
    for (int i = 0; i < n; i++) {
        const int db = rows[i].band - e->band, dc = rows[i].ch - e->ch;
        if (vertical ? db * dir <= 0 : db || dc * dir <= 0) continue;
        /* Prefer the same column on the adjacent populated band. */
        const int cost = abs(db) * 8 + abs(dc);
        if (cost < distance || (cost == distance && rows[i].ch < rows[best].ch)) {
            best = i;
            distance = cost;
        }
    }
    return best;
}

#endif
