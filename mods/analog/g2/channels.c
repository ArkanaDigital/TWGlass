// SPDX-License-Identifier: AGPL-3.0-or-later
/* G2 channel previews share the G3 chart and layout. Choosing a cell never
 * changes the receiver, and demo samples never leave the scanner view. */
#include "channels.h"
#include "../analog_bands.h"
#include "tg_channel_grid.h"
#include "tg_quickbar.h"

static tg_channel rows[11 * 8];
static int count, selected, cursor, view, focus, sampled;
static uint64_t sweep_start;

static int in_range(int band, int ch) {
    int mhz = AM_BAND_FREQ[band][ch];
    return mhz >= G2_MIN_MHZ && mhz <= G2_MAX_MHZ;
}

void g2_channels_reset(void) {
    count = selected = view = 0;
    for (int b = 0; b < 11; b++) for (int c = 0; c < 8; c++) {
        if (!in_range(b, c)) continue;
        if (TG_CHANNEL_BANDS[b][0] == 'R' && c == 4) selected = count;
        rows[count++] = (tg_channel){ .band = b, .ch = c, .freq = AM_BAND_FREQ[b][c], .unseen = 1 };
    }
}

const char *g2_channels_pick(void) {
    static char label[3];
    label[0] = TG_CHANNEL_BANDS[rows[selected].band][0];
    label[1] = (char)('1' + rows[selected].ch);
    return label;
}

void g2_channels_open(int next) {
    view = next;
    cursor = selected;
    focus = T_BAND;
    sampled = 0;
    sweep_start = UINT64_MAX;
    for (int i = 0; i < count; i++) {
        rows[i].unseen = 1;
        rows[i].hit = rows[i].dbm = 0;
    }
}

int g2_channels_key(int key) {
    if (!view) return 0;
    if (key == TG_UI_BACK || key == TG_UI_EXIT) view = 0;
    else if (key == TG_UI_OK) {
        if (view == G2_QUICK && focus == T_SEARCH) view = G2_GRID;
        else {
            if (view != G2_QUICK || focus != T_EXIT) selected = cursor;
            view = 0;
        }
    } else if (key >= TG_UI_UP && key <= TG_UI_RIGHT) {
        if (view != G2_QUICK) cursor = tg_grid_move(rows, count, cursor, key);
        else if (key == TG_UI_LEFT) { if (focus > T_EXIT) focus--; }
        else if (key == TG_UI_RIGHT) { if (focus < T_CHANNEL) focus++; }
        else if (focus == T_BAND || focus == T_CHANNEL) {
            int b = rows[cursor].band, c = rows[cursor].ch;
            int dir = key == TG_UI_UP ? 1 : -1;
            if (focus == T_BAND) analog_band_step(&b, &c, dir, in_range);
            else c = analog_channel_step(b, c, dir, in_range);
            for (int i = 0; i < count; i++)
                if (rows[i].band == b && rows[i].ch == c) { cursor = i; break; }
        }
    }
    return view != 0;
}

/* A deterministic example sweep by frequency. Channels shared across bands
 * show the same sample and appear together as the sweep reaches them. */
int g2_channels_tick(uint64_t now_ms) {
    if (view != G2_SCAN || sampled == count) return 0;
    if (sweep_start > now_ms) sweep_start = now_ms;
    uint64_t elapsed = now_ms - sweep_start;
    int edge = elapsed >= 4000 ? G2_MAX_MHZ : G2_MIN_MHZ + (int)elapsed * (G2_MAX_MHZ - G2_MIN_MHZ) / 4000;
    int before = sampled;
    for (int i = 0; i < count; i++) {
        tg_channel *row = &rows[i];
        if (!row->unseen || row->freq > edge) continue;
        row->unseen = 0;
        row->dbm = -103 + ((row->freq * 31) ^ (row->freq >> 2)) % 14;
        static const struct { int band, channel, dbm; } peaks[] = {
            { 5, 6, -63 }, { 4, 4, -42 }, { 3, 7, -54 }
        };
        for (size_t j = 0; j < sizeof peaks / sizeof peaks[0]; j++) {
            int delta = abs(row->freq - AM_BAND_FREQ[peaks[j].band][peaks[j].channel]);
            int level = peaks[j].dbm - 4 * delta;
            if (level > row->dbm) row->dbm = level;
            if (!delta) row->hit = 1;
        }
        sampled++;
    }
    return sampled != before;
}

void g2_channels_draw(tg_ui *ui) {
    if (!view) return;
    if (view == G2_QUICK) {
        const tg_channel *row = &rows[cursor];
        tg_ui_rect(ui, BAR_X, BAR_Y - 72, BAR_W, 60, 18, C_BAR);
        tg_grid_centered(ui, TG_UI_W / 2, BAR_Y - 61,
                         "Channel preview     /     OK  select      BACK  cancel", C_VALUE);
        quickbar_paint(ui, focus, NULL, NULL, "CLOSE", TG_CHANNEL_BANDS[row->band][0],
                       row->ch + 1, row->freq, cursor != selected, 0, 0, 0, 0, "",
                       "Back", "Grid", "OK TO PICK");
        return;
    }
    char legend[96];
    if (view == G2_SCAN)
        snprintf(legend, sizeof legend, "Simulated signals    /    %d of %d channels    /    Green marks video", sampled, count);
    tg_grid_paint(ui, rows, count, cursor, view == G2_SCAN ? "Scanner demo" : "Channel grid",
                  view == G2_SCAN ? legend : "Channel preview    /    Radio unchanged",
                  "OK  select preview      BACK  cancel", 0);
}
