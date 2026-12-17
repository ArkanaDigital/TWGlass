// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "tg_ui.h"
#include "../view/fm_cvbs_demod.h"

/* One receiver loop owns the drawer. A standalone console opens immediately.
 * In an analog session it starts hidden and accepts picture changes. */
int g2_console_open(int opened);
void g2_console_close(void);
void g2_console_key(int key); /* enum tg_ui_key */
int g2_console_visible(void);
int g2_console_tick(uint64_t now_ms);
void g2_console_apply(fm_cvbs_demod_t *video);
/* Blend once per fresh opaque 640x360 ARGB frame. NULL field means no sync. */
int g2_console_draw(uint32_t *argb, const fm_cvbs_demod_t *field, uint64_t now_ms);

/* Generated from the same embedded font atlases as the G3 drawer. */
int g2_fonts_load(tg_ui *ui);
