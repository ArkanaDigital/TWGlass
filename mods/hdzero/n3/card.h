// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>
#include "hdz_channels.h"

// The presenter's signal card as the Analog daemon packs it into hud_meta
// (render_live_video_band): ANT2, the channel, and the picture's quality from
// 1 to 4, 0 without one. A search is on no channel: no card.
static inline uint32_t hdz_card_meta(unsigned mhz, unsigned bars) {
    static const char bands[] = "ABEFRL";
    const char *name = hdz_ch_label((int)mhz), *band = strchr(bands, name[0]);
    if (hdz_ch_index((int)mhz) < 0 || !band) return 0;
    return (uint32_t)(band - bands) << 2 | (uint32_t)(name[1] - '1') << 6 | (uint32_t)!!bars << 9 | 1u << 27 | (uint32_t)bars << 28;
}
