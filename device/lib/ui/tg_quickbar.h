// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef TG_QUICKBAR_H
#define TG_QUICKBAR_H

#include "tg_ui.h"
#include <stdio.h>
#include <string.h>

/* ---- the bar's place and look --------------------------------------------- */

enum { T_EXIT, T_SEARCH, T_BAND, T_CHANNEL,
#ifdef TG_QUICKBAR_REC
       T_REC,
#endif
       T_FREQ, T_SIGNAL, TILES };
#define TILE_W 210
#define TILE_H 132
#define GAP 14
#define SEP 34                          /* between what is chosen and what is shown */
#define PAD 18
/* the unit and the signal's bars stand on the digits' baseline (measured on the host render) */
#define UNIT_LIFT 12
#define BARS_LIFT 35
#define VALUE_DROP 10                   /* the values a little below the middle: the caption is above them */
#define BAR_W (TILES * TILE_W + (TILES - 1) * GAP + SEP + 2 * PAD)
#define BAR_H (TILE_H + 2 * PAD)
#define BAR_X ((TG_UI_W - BAR_W) / 2)
#define BAR_Y (TG_UI_H - BAR_H - 36)

#define C_BAR      0xe6090e16u
#define C_BAR_EDGE 0x40ffffffu
#define C_TILE     0xff162231u
#define C_TILE_ON  0xff473724u
#define C_FOCUS    0xffefc381u
#define C_CAPTION  0xffb0bac9u
#define C_VALUE    0xfff6f3ecu
#define C_DIM      0xff8091a7u
#define C_PENDING  0xffffb020u
#define C_GOOD     0xff3ec46du

/* ---- drawing ------------------------------------------------------------------ */

/* a small filled triangle, pointing up (dir -1) or down (1), centred on cx with its flat side at y */
static void triangle(tg_ui *ui, int cx, int y, int size, int dir, uint32_t argb)
{
    uint32_t *px = tg_ui_pixels(ui);
    for (int r = 0; r < size; r++) {
        int half = size - r, yy = y + dir * r;
        for (int x = cx - half; x <= cx + half; x++) px[(size_t)yy * TG_UI_W + x] = argb;
    }
}

static void bars(tg_ui *ui, int x, int y, int level, uint32_t on)
{
    for (int i = 0; i < 5; i++) {
        int h = 8 + i * 6;
        tg_ui_rect(ui, x + i * 9, y - h, 6, h, 2, i < level ? on : C_DIM);
    }
}

static int tile_x(int i) { return BAR_X + PAD + i * (TILE_W + GAP) + (i >= T_FREQ ? SEP : 0); }

static void tile(tg_ui *ui, int i, int focused, const char *caption, const char *value, const char *unit,
                 uint32_t value_color, int arrows, int shift, uint32_t fill)
{
    const int x = tile_x(i), y = BAR_Y + PAD;
    tg_ui_rect(ui, x, y, TILE_W, TILE_H, 18, fill ? fill : focused ? C_TILE_ON : C_TILE);
    if (focused) tg_ui_outline(ui, x, y, TILE_W, TILE_H, 18, 3, C_FOCUS);
    const int cw = tg_ui_text_width(ui, TG_FONT_SMALL, caption);
    tg_ui_text(ui, TG_FONT_SMALL, x + (TILE_W - cw) / 2, y + 14, caption, C_CAPTION);
    const int vw = tg_ui_text_width(ui, TG_FONT_TITLE, value);
    const int uw = unit ? tg_ui_text_width(ui, TG_FONT_SMALL, unit) + 8 : 0;
    const int vh = tg_ui_line_height(ui, TG_FONT_TITLE);
    const int vx = x + shift + (TILE_W - shift - vw - uw) / 2, vy = y + 16 + (TILE_H - 16 - vh) / 2 + VALUE_DROP;
    tg_ui_text(ui, TG_FONT_TITLE, vx, vy, value, value_color);
    if (unit) tg_ui_text(ui, TG_FONT_SMALL, vx + vw + 8, vy + vh - tg_ui_line_height(ui, TG_FONT_SMALL) - UNIT_LIFT, unit, C_CAPTION);
    if (arrows) {
        const int cx = x + TILE_W - 26;
        triangle(ui, cx, y + TILE_H / 2 - 10 + VALUE_DROP, 9, -1, C_VALUE);
        triangle(ui, cx, y + TILE_H / 2 + 10 + VALUE_DROP, 9, 1, C_VALUE);
    }
}

static void quickbar_paint(tg_ui *ui, int focus, const char *action_note, const char *apply_note,
                           const char *exit_caption, char letter, int channel, int mhz, int pending,
                           int link, int video, int level, int db, const char *standard,
                           const char *exit_value, const char *search_value, const char *pending_caption)
{
    uint32_t *px = tg_ui_pixels(ui);
    for (int y = BAR_Y; y < BAR_Y + BAR_H; y++) memset(px + (size_t)y * TG_UI_W + BAR_X, 0, BAR_W * 4);
    tg_ui_rect(ui, BAR_X, BAR_Y, BAR_W, BAR_H, 28, C_BAR);
    tg_ui_outline(ui, BAR_X, BAR_Y, BAR_W, BAR_H, 28, 1, C_BAR_EDGE);
    const int sep = tile_x(T_FREQ) - SEP / 2 - GAP / 2;
    tg_ui_rect(ui, sep - 1, BAR_Y + PAD + 18, 2, TILE_H - 36, 1, C_BAR_EDGE);

    char band[4], ch[12], fr[12];
    snprintf(band, sizeof band, "%c", letter);
    snprintf(ch, sizeof ch, "%d", channel);
    snprintf(fr, sizeof fr, "%d", mhz);
    const char *exit_note = focus == T_EXIT ? action_note : NULL;
    const char *search_note = focus == T_SEARCH ? action_note : NULL;
    tile(ui, T_EXIT, focus == T_EXIT, exit_caption, exit_note ? exit_note : exit_value, NULL,
         exit_note ? C_PENDING : C_VALUE, 0, 0, 0);
    tile(ui, T_SEARCH, focus == T_SEARCH, "SEARCH", search_note ? search_note : search_value, NULL,
         search_note ? C_PENDING : C_VALUE, 0, 0, 0);
    tile(ui, T_BAND, focus == T_BAND, "BAND", band, NULL, pending ? C_PENDING : C_VALUE, focus == T_BAND, 0, 0);
    tile(ui, T_CHANNEL, focus == T_CHANNEL, "CHANNEL", ch, NULL, pending ? C_PENDING : C_VALUE, focus == T_CHANNEL, 0, 0);
    /* what OK would tune, or what the last OK did */
    if (apply_note) tile(ui, T_FREQ, 0, "FREQUENCY", apply_note, NULL, C_PENDING, 0, 0, 0);
    else tile(ui, T_FREQ, 0, pending ? pending_caption : "FREQUENCY", fr, "MHz", pending ? C_PENDING : C_VALUE, 0, 0, 0);
    /* the signal: its level, and green with a picture, amber with a carrier only */
    char sig[16], cap[32];
    const uint32_t col = video ? C_GOOD : link ? C_PENDING : C_DIM;
    if (link) snprintf(sig, sizeof sig, "%d", db);
    else snprintf(sig, sizeof sig, "--");
    snprintf(cap, sizeof cap, link && standard[0] ? "SIGNAL · %s" : "SIGNAL", standard);
    tile(ui, T_SIGNAL, 0, cap, sig, link ? "dB" : NULL, link ? C_VALUE : C_DIM, 0, 56, 0);
    bars(ui, tile_x(T_SIGNAL) + 16, BAR_Y + PAD + TILE_H - BARS_LIFT, level, col);
}

static inline void quickbar_draw(tg_ui *ui, int focus, const char *action_note, const char *apply_note,
                                 const char *exit_caption, char letter, int channel, int mhz, int pending,
                                 int link, int video, int level, int db, const char *standard)
{
    quickbar_paint(ui, focus, action_note, apply_note, exit_caption, letter, channel, mhz, pending,
                   link, video, level, db, standard, "DJI", "Scan", "OK TO TUNE");
}

#endif
