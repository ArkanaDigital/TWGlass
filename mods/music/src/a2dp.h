/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* SBC over A2DP: the format every Bluetooth headset has to take (A2DP 1.3, 4.3). */
#ifndef MUSIC_A2DP_H
#define MUSIC_A2DP_H

#include <stdint.h>
#include <string.h>

#define A2DP_HEAD 13                /* RTP header and the SBC payload's frame count */
#define A2DP_BLOCK 128              /* sound frames in an SBC frame: 16 blocks of 8 subbands */
#define A2DP_BITPOOL 53             /* "high quality" at 44.1 kHz, 328 kbit/s */

/* What we offer: 44.1 and 48 kHz, stereo and joint stereo, 16 blocks, 8 subbands, loudness */
static const uint8_t A2DP_OFFER[4] = { 0x33, 0x15, 2, A2DP_BITPOOL };

/* A configuration out of the headset's capabilities; -1 when it lacks what the standard asks of every headset. */
static inline int a2dp_pick(const uint8_t *cap, int n, uint8_t conf[4]) {
    if (n < 4 || !(cap[0] & 0x30) || !(cap[0] & 3) || (cap[1] & 0x15) != 0x15) return -1;
    conf[0] = (uint8_t)((cap[0] & 0x20 ? 0x20 : 0x10) | (cap[0] & 1 ? 1 : 2));
    conf[1] = 0x15;
    conf[2] = cap[2] > 2 ? cap[2] : 2;
    conf[3] = cap[3] < A2DP_BITPOOL ? cap[3] : A2DP_BITPOOL;
    return conf[3] < conf[2] ? -1 : 0;
}

static inline int a2dp_rate(const uint8_t conf[4]) { return conf[0] & 0x20 ? 44100 : 48000; }

/* bytes of an SBC frame at that configuration */
static inline int a2dp_frame(const uint8_t conf[4]) { return 4 + 8 + ((conf[0] & 1 ? 8 : 0) + 16 * conf[3] + 7) / 8; }

/* SBC frames that fit a packet: the count has four bits */
static inline int a2dp_fit(const uint8_t conf[4], int mtu) {
    const int k = (mtu - A2DP_HEAD) / a2dp_frame(conf);
    return k > 15 ? 15 : k;
}

static inline void a2dp_head(uint8_t h[A2DP_HEAD], uint16_t seq, uint32_t time, int frames) {
    memset(h, 0, A2DP_HEAD);
    h[0] = 0x80;                    /* RTP 2, payload type 96 */
    h[1] = 0x60;
    h[2] = (uint8_t)(seq >> 8);
    h[3] = (uint8_t)seq;
    for (int i = 0; i < 4; i++) h[4 + i] = (uint8_t)(time >> (24 - 8 * i));
    h[11] = 1;
    h[12] = (uint8_t)frames;
}
#endif
