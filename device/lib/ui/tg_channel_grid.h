/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The channel picker grid and spectrum shared by Analog and HDZero. */
#ifndef TG_CHANNEL_GRID_H
#define TG_CHANNEL_GRID_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tg_channel_nav.h"

static void tg_grid_centered(tg_ui *ui, int x, int y, const char *s, uint32_t colour)
{
    tg_ui_text(ui, TG_FONT_SMALL, x - tg_ui_text_width(ui, TG_FONT_SMALL, s) / 2, y, s, colour);
}

/* was: the cell the grid on the canvas has selected, when nothing else changed since (-1: draw everything) */
static void tg_grid_repaint(tg_ui *ui, const tg_channel *rows, int n, int at, int was,
                            const char *title, const char *legend, const char *note, int failed)
{
    const uint32_t ink = 0xfff6f3ec, muted = 0xffb0bac9, focus = 0xffefc381, dark = 0xff111924;
    const tg_channel *pick = &rows[at];
    const tg_channel *old = was < 0 ? NULL : &rows[was];
    char text[96];
    if (old) {
        tg_ui_rect(ui, 800, 100, 740, 56, 0, dark);        /* the reading */
        tg_ui_rect(ui, 380, 788, 1160, 159, 0, dark);      /* the spectrum */
    } else {
        tg_ui_rect(ui, 340, 70, 1240, 940, 32, dark);
        tg_ui_text(ui, TG_FONT_STRONG, 388, 103, title, ink);
    }
    if (pick->unseen)
        snprintf(text, sizeof text, "%s%d    %d MHz", TG_CHANNEL_BANDS[pick->band], pick->ch + 1, pick->freq);
    else
        snprintf(text, sizeof text, "%s%d    %d MHz    %d dBm    %s", TG_CHANNEL_BANDS[pick->band], pick->ch + 1,
                 pick->freq, pick->dbm, pick->hit ? "Video" : "No video");
    tg_ui_text(ui, TG_FONT_SMALL, 1530 - tg_ui_text_width(ui, TG_FONT_SMALL, text), 109, text, focus);

    const tg_channel *cells[11][8] = { 0 };
    int lo = pick->freq, hi = lo, scanned = 0, bands = 0, used[11] = { 0 };
    for (int i = 0; i < n; i++) {
        const tg_channel *e = &rows[i];
        cells[e->band][e->ch] = e;
        if (!used[e->band]++) bands++;
        scanned |= !e->unseen;
        if (e->freq < lo) lo = e->freq;
        if (e->freq > hi) hi = e->freq;
    }
    for (int ch = 0; !old && ch < 8; ch++) {
        snprintf(text, sizeof text, "%d", ch + 1);
        tg_grid_centered(ui, 501 + ch * 136, 167, text, muted);
    }
    const int pitch = bands <= 5 ? 96 : 48;
    int y = 210;
    for (int band = 0; band < 11; band++) {
        if (!used[band]) continue;
        const int mid = y + pitch / 2;
        if (!old) tg_grid_centered(ui, 402, mid - 21, TG_CHANNEL_BANDS[band], ink);
        for (int ch = 0; ch < 8; ch++) {
            const tg_channel *e = cells[band][ch];
            int x = 501 + ch * 136;
            if (old && (!e || (e != pick && e != old))) continue;
            if (old) tg_ui_rect(ui, x - 64, y, 128, pitch - 5, 0, dark);     /* under the rounded corners */
            tg_ui_rect(ui, x - 64, y, 128, pitch - 5, 9, e == pick ? focus : !e ? 0xff151f30 : e->hit ? 0xff185137 : 0xff263448);
            if (!e) continue;
            snprintf(text, sizeof text, "%d", e->freq);
            tg_grid_centered(ui, x, mid - 21, text, e == pick ? dark : e->hit ? ink : muted);
            if (e->hit) tg_ui_rect(ui, x - 55, mid - 7, 9, 9, 4, e == pick ? dark : TG_UI_DOT_GREEN);
        }
        y += pitch;
    }
    /* A sampled spectrum, not an interpolation between channels. Draw the
     * selection last so shared frequencies keep their horizontal position. */
    if (!legend) legend = scanned ? "Last scan    /    Green marks video" : "Search from the list to see signal levels";
    if (!old) tg_ui_text(ui, TG_FONT_SMALL, 388, 750, legend, muted);
    tg_ui_rect(ui, 390, 894, 1140, 2, 0, 0xff435065);
    for (int i = 0; i <= n; i++) {
        const tg_channel *e = i == n ? pick : &rows[i];
        if (i < n && e == pick) continue;
        int x = hi == lo ? 960 : 396 + (e->freq - lo) * 1128 / (hi - lo);
        int h = e->unseen ? 4 : 4 + (120 + e->dbm) * 96 / 120;
        tg_ui_rect(ui, x - 5, 894 - h, 10, h, 3, e == pick ? focus : e->hit ? TG_UI_DOT_GREEN : 0xff7185a1);
        if (e == pick) tg_ui_rect(ui, x - 6, 898, 12, 5, 2, focus);
    }
    snprintf(text, sizeof text, "%d MHz", lo);
    tg_ui_text(ui, TG_FONT_SMALL, 388, 899, text, muted);
    if (hi != lo) {
        snprintf(text, sizeof text, "%d MHz", hi);
        tg_ui_text(ui, TG_FONT_SMALL, 1530 - tg_ui_text_width(ui, TG_FONT_SMALL, text), 899, text, muted);
    }
    if (!old) tg_grid_centered(ui, 960, 947, note ? note : "OK  tune      BACK  list", failed ? TG_UI_DOT_RED : ink);
}

/* Embedded views own the canvas clear and presentation. */
static inline void tg_grid_paint(tg_ui *ui, const tg_channel *rows, int n, int at,
                                 const char *title, const char *legend, const char *note, int failed)
{
    tg_grid_repaint(ui, rows, n, at, -1, title, legend, note, failed);
}

static inline void tg_grid_draw(tg_ui *ui, const tg_channel *rows, int n, int at, int was, const char *note, int failed)
{
    uint32_t *px = tg_ui_pixels(ui);
    if (was < 0) memset(px, 0, TG_UI_W * TG_UI_H * sizeof *px);
    tg_grid_repaint(ui, rows, n, at, was, "Channel grid", NULL, note, failed);
    tg_ui_present(ui);
}

#endif
