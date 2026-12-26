/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef ANALOG_BANDS_H
#define ANALOG_BANDS_H

/* G3 and N3 use the same channel chart but have different tuner ranges. */
#include "tg_channel_nav.h"

static const unsigned short AM_BAND_FREQ[11][8] = {
    { 5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725 },
    { 5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866 },
    { 5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945 },
    { 5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880 },
    { 5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917 },
    { 5333, 5373, 5413, 5453, 5493, 5533, 5573, 5613 },
    { 5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621 },
    { 5325, 5348, 5371, 5394, 5417, 5440, 5463, 5486 },
    { 5474, 5492, 5510, 5528, 5546, 5564, 5582, 5600 },
    { 5653, 5703, 5753, 5803, 5853, 5903, 5953, 6003 },
    { 4990, 5020, 5050, 5080, 5110, 5140, 5170, 5200 },
};

/* HDZero's channels are all in this chart. It calls them the same, only row D is its L. */
static inline int hdzero_channel(int band, int ch)
{
    static const unsigned char has[11] = { [2] = 0x01, [3] = 0x0b, [4] = 0xff, [6] = 0xf8 };
    return has[band] >> ch & 1;
}

/* the next tunable channel of the band in that direction, wrapping; c itself if none */
static inline int analog_channel_step(int b, int c, int dir, int (*tunable)(int, int))
{
    for (int i = 1; i <= 8; i++) {
        const int n = ((c + dir * i) % 8 + 8) % 8;
        if (tunable(b, n)) return n;
    }
    return c;
}

/* the next band with a tunable channel; the channel kept where the radio takes it, else the nearest one */
static inline void analog_band_step(int *b, int *c, int dir, int (*tunable)(int, int))
{
    /* dir == 0 normalizes an old configuration, starting with the saved band. */
    for (int i = 0; i < 11; i++) {
        const int nb = (*b + (dir ? dir * (i + 1) : i) + 11) % 11;
        for (int d = 0; d < 8; d++) {
            if (*c >= d && tunable(nb, *c - d)) { *b = nb; *c -= d; return; }
            if (d && *c + d < 8 && tunable(nb, *c + d)) { *b = nb; *c += d; return; }
        }
    }
}

#endif
