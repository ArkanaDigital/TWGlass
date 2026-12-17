// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "tg_ui.h"

/* Only the standalone console's explicit scanner demo opens G2_SCAN. */
enum g2_channel_view { G2_GRID = 1, G2_SCAN, G2_QUICK };
void g2_channels_reset(void);
void g2_channels_open(int view);
int g2_channels_key(int key); /* 0 returns to the calling menu */
void g2_channels_draw(tg_ui *ui);
int g2_channels_tick(uint64_t now_ms);
const char *g2_channels_pick(void); /* Preview only, independent of the receiver. */
