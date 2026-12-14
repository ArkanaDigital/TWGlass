// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../n3/nv12.h"
#include <stdio.h>

int main(void) {
    static uint32_t rgb[640 * 288];
    static uint8_t nv12[640 * 288 * 3 / 2];
    uint32_t seed = 7193;
    for (unsigned i = 0; i < 640 * 288; i++) {
        seed = 1664525u * seed + 1013904223u;
        rgb[i] = seed >> 8;
    }
    const uint32_t bars[] = {0, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff};
    for (unsigned i = 0; i < 10; i++) rgb[i] = rgb[640+i] = bars[i/2];
    n3_nv12(rgb, nv12, 640, 288);
    return fwrite(nv12, 1, sizeof(nv12), stdout) != sizeof(nv12);
}
