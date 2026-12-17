// SPDX-License-Identifier: AGPL-3.0-or-later
#include "hud.h"
#include "ui_internal.h"
#include "../view/g3_analog_hud.h"
#include <stdio.h>

static void label(tg_ui *ui, float cx, float top, const char *text, float height, uint32_t rgb) {
    float x = cx - g3h_measure_text(text, height) / 2;
    g3h_draw_text(ui->px, TG_UI_W, TG_UI_H, x, top, text, height, height * 0.10f, rgb, 1);
}

void g2_hud_draw(tg_ui *ui, int side, int size, int height, int color, unsigned rate) {
    /* Use G3's drawing primitives directly. Its complete sprite assumes
     * antenna selection and dB readings which G2 does not report. */
    (void)g3h_update_cache;
    if (side != 1 && side != 2) return;
    static const float scale[] = { 0.84f, 1.0f, 1.12f, 1.25f };
    const float k = scale[(unsigned)size < G3H_SIZE_COUNT ? size : G3H_SIZE_MEDIUM];
    const int mid = side == 1 ? TG_UI_W - 120 : 120;
    const int locked = height == 240 || height == 288;
    const uint32_t white = 0xffffffu, quiet = 0xb0bac9u, status = locked ? 0x38e0ffu : 0xff5252u;
    float y = TG_UI_H / 2 - (locked ? 177 : 161) * k;

    /* Heavier strokes survive the 3:1 reduction to the receiver's canvas. */
    g3h_draw_design4_goggles(ui->px, TG_UI_W, TG_UI_H, mid - 42*k, y, 84*k, 0, 0, status, white);
    label(ui, mid, y + 78*k, height == 240 ? "NTSC" : height == 288 ? "PAL" : "NO SIG", 23*k, status);
    if (locked) label(ui, mid, y + 112*k, color ? "COLOR" : "MONO", 18*k, white);
    else y -= 32*k;

    label(ui, mid - 36*k, y + 146*k, "ANT --", 18*k, quiet);
    g3h_draw_signal_bars(ui->px, TG_UI_W, TG_UI_H, mid + 13*k, y + 164*k, 10*k, 5*k, 22*k, 0, quiet, 1);
    label(ui, mid, y + 183*k, "CH --", 31*k, white);
    label(ui, mid, y + 227*k, "-- dB", 20*k, quiet);

    const int icon = (int)(54*k), left = mid - (int)(68*k), top = (int)(y + 263*k);
    for (int j = 0; j < icon; ++j) for (int i = 0; i < icon; ++i) {
        unsigned a = icon_coverage(TG_ICON_THERMOMETER, 0, i, j, icon);
        if (a) g3h_plot(ui->px, TG_UI_W, TG_UI_H, left + i, top + j, 0x54d9ffu, a / 255.0f);
    }
    label(ui, mid + 26*k, y + 265*k, "CPU", 16*k, 0x54d9ffu);
    label(ui, mid + 26*k, y + 291*k, "--^C", 21*k, white); /* ^ is the degree sign. */

    if (rate) {
        char value[24];
        snprintf(value, sizeof value, "%.2f MS/s", rate / 1e6);
        int font = size == G3H_SIZE_SMALL ? TG_FONT_SMALL : TG_FONT_BODY;
        if (tg_ui_text_width(ui, font, value) > 210) font = TG_FONT_SMALL;
        int width = tg_ui_text_width(ui, font, value);
        tg_ui_text(ui, font, mid - width / 2, (int)(y + 323*k), value, 0xffb0bac9u);
    }
}
