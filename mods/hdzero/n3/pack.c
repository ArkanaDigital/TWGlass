// SPDX-License-Identifier: AGPL-3.0-or-later
/* Bench source for the N3 receiver. Convert one uninterrupted 15.36 MS/s CS16
 * capture on stdin into the radio's own packets. The last pairs that do not
 * fill a packet are dropped. */
#include <stdio.h>
#include "radio_iqp.h"

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error The IQP recording uses little-endian fields
#endif

int main(void) {
    static uint32_t src[HDZ_PAIRS], ring[4 * HDZ_PAIRS], packet[HDZ_PACKET_BYTES / 4];
    for (uint16_t seq = 0; fread(src, sizeof src, 1, stdin) == 1; ++seq) {
        for (unsigned i = 0; i < HDZ_PAIRS; ++i) ring[4*i] = src[i];
        hdz_radio_packet(packet, seq, ring, HDZ_PAIRS, NULL);
        if (fwrite(packet, sizeof packet, 1, stdout) != 1) return 1;
    }
    return ferror(stdin) || fflush(stdout) != 0;
}
