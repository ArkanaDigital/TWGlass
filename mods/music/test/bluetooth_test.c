// SPDX-License-Identifier: AGPL-3.0-or-later
/* What the mod agrees with a headset about the sound, what it reads of its charge, and the corrections to DJI's
 * bluetoothd. */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>

#include "../src/a2dp.h"
#include "../src/airpods.h"
#include "../src/bt_fix.h"

static uint8_t conf[4];
static int pick(uint8_t a, uint8_t b, uint8_t c, uint8_t d) { return a2dp_pick((const uint8_t[]){ a, b, c, d }, 4, conf); }

int main(void) {
    /* AirPods Pro, as they answered DJI's bluetoothd: everything allowed, bit pool up to 53 */
    assert(pick(0x3f, 0xff, 2, 53) == 0 && !memcmp(conf, (uint8_t[]){ 0x21, 0x15, 2, 53 }, 4));
    assert(a2dp_rate(conf) == 44100 && a2dp_frame(conf) == 119 && a2dp_fit(conf, 672) == 5 && a2dp_fit(conf, 4096) == 15);
    /* one that takes only 48 kHz stereo in small frames */
    assert(pick(0x12, 0x15, 2, 35) == 0 && !memcmp(conf, (uint8_t[]){ 0x12, 0x15, 2, 35 }, 4));
    assert(a2dp_rate(conf) == 48000 && a2dp_frame(conf) == 82);
    assert(pick(0x11, 0x15, 2, 80) == 0 && conf[3] == 53);
    /* what A2DP does not allow a headset to answer */
    assert(pick(0x21, 0x14, 2, 53) < 0 && pick(0x21, 0x11, 2, 53) < 0 && pick(0x0f, 0xff, 2, 53) < 0 && pick(0x30, 0xff, 2, 53) < 0);
    assert(pick(0x21, 0x15, 60, 70) < 0 && a2dp_pick((const uint8_t[]){ 0x3f, 0xff, 2 }, 3, conf) < 0);

    uint8_t head[A2DP_HEAD];
    a2dp_head(head, 0x1234, 0xdeadbeef, 8);
    assert(!memcmp(head, (uint8_t[]){ 0x80, 0x60, 0x12, 0x34, 0xde, 0xad, 0xbe, 0xef, 0, 0, 0, 1, 8 }, sizeof head));

    /* right 100 %, left 99 % and charging, case 17 %; then the case is closed and gone, and headphones in one piece */
    static const uint8_t three[] = { 4, 0, 4, 0, 4, 0, 3, 2, 1, 0x64, 2, 1, 4, 1, 0x63, 1, 1, 8, 1, 0x11, 2, 1 };
    static const uint8_t gone[] = { 4, 0, 4, 0, 4, 0, 1, 8, 1, 0, 4, 1 }, one[] = { 4, 0, 4, 0, 4, 0, 1, 1, 1, 60, 2, 1 };
    int percent[CHARGES] = { 0 };
    assert(airpods_charge(three, sizeof three, percent) && percent[CHARGE_LEFT] == 99 && percent[CHARGE_RIGHT] == 100 && percent[CHARGE_CASE] == 17);
    assert(airpods_charge(gone, sizeof gone, percent) && percent[CHARGE_LEFT] == 99 && percent[CHARGE_CASE] == 0);
    assert(airpods_charge(one, sizeof one, percent) && percent[CHARGE_LEFT] == 60 && percent[CHARGE_RIGHT] == 60);
    for (size_t k = 0; k < sizeof three; k++) assert(!airpods_charge(three, k, percent));       /* cut off anywhere */
    assert(!airpods_charge((const uint8_t[]){ 4, 0, 4, 0, 9, 0, 0 }, 7, percent) && percent[CHARGE_LEFT] == 60);

    enum { N = sizeof BT_FIX / sizeof *BT_FIX };
    const size_t n = 0x60000;
    uint8_t *elf = calloc(1, n), *was = malloc(n);
    assert(elf && was);
    for (int i = 0; i < N; i++) {
        memcpy(was, elf, n);
        assert(bt_fix(elf, n) < 0 && !memcmp(elf, was, n));     /* one of them is not there yet: nothing is changed */
        memcpy(elf + BT_FIX[i].at, &BT_FIX[i].was, 4);
    }
    assert(bt_fix(elf, BT_FIX[N - 1].at + 3) < 0 && bt_fix(elf, n) == 0 && bt_fix(elf, n) < 0);
    for (int i = 0; i < N; i++) assert(!memcmp(elf + BT_FIX[i].at, &BT_FIX[i].is, 4));
    free(elf);
    free(was);
    return 0;
}
