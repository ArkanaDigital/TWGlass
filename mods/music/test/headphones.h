/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Stand-in headphones for the drivers that run a film in real time: they take sound at its own pace, as far ahead as
 * bt.c is, and note where it gets loud after some quiet: a click. */
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "../src/bt.h"
#include "../src/music.h"
#include "../src/usb.h"
#include "tgc.h"

static atomic_int phase = BT_OFF, usb_in;
static _Atomic int64_t click, loud; /* when the last one is heard, and the end of what is loud from there on */

int usb_open(void) { return usb_in ? 0 : -1; }
void usb_close(void) {}
void bt_look(bt_view *v) { *v = (bt_view){ .phase = phase, .volume = -1, .charge = { 87, 86, 0 }, .name = "Ann's AirPods Pro" }; }
void bt_volume(int percent) { (void)percent; }
int bt_rate(void) { return 44100; }
void say(const char *fmt, ...) { (void)fmt; }

static void take(const int16_t *pcm, int n, int rate) {
    static int64_t begun, sent;
    const int64_t now = tgc_mono_ms();
    for (int i = 0; i < n; i++) {
        if (abs(pcm[2 * i]) <= 1500) continue;
        const int64_t at = now + 300 + i * 1000 / rate;
        if (at > loud + 100) click = at;
        loud = at;
    }
    if (now - begun - sent * 1000 / rate > 100) { begun = now; sent = 0; }
    sent += n;
    const int64_t due = begun + sent * 1000 / rate - 150;
    if (due > now) usleep((useconds_t)(due - now) * 1000);
}
int bt_write(const int16_t *pcm, int n) { take(pcm, n, 44100); return phase == BT_CONNECTED ? 0 : -1; }
int usb_write(const int16_t *pcm, int n) { take(pcm, n, USB_RATE); return usb_in ? 0 : -1; }
