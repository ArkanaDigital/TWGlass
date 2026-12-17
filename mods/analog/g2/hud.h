// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "tg_ui.h"

/* Draw into a cleared 240 px pillar of the full-size console canvas.
 * G2 sides are off / right / left. Color indicates chroma lock. */
void g2_hud_draw(tg_ui *ui, int side, int size, int height, int color, unsigned rate);
