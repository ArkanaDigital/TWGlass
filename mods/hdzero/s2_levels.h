// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "hook/s2/s2_usb_proto.h"

// The RF front end uses one gain for both antennas. Report its actual sample
// peaks, before equalisation, in the first three symbols of each USB chunk.
typedef struct { int gain; uint32_t a2, a3, peak; } hdz_levels;

static inline void hdz_write_levels(volatile struct s2_hdz_sym_pkt *p, int gain, uint32_t a2, uint32_t a3) {
    p[0].reserved = (uint32_t)gain;
    p[1].reserved = a2;
    p[2].reserved = a3;
}

static inline void hdz_read_levels(hdz_levels *out, const struct s2_hdz_sym_pkt *p, size_t count, int two_ant) {
    if (count < 3) return;
    for (int i = 0; i < 3; i++) if (p[i].magic != S2_HDZ_SYM_PKT_MAGIC) return;
    const int gain = (int32_t)p[0].reserved;
    const uint32_t a2 = p[1].reserved, a3 = two_ant ? p[2].reserved : 0;
    if (gain < -128 || gain > 127 || a2 > 32768u || a3 > 32768u) return;
    *out = (hdz_levels){ gain, a2, a3, a2 > a3 ? a2 : a3 };
}
