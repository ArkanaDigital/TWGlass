// SPDX-License-Identifier: AGPL-3.0-or-later
/* What main.c starts, for a test without goggles: headphones in the USB-C socket while $TEST_USB is set, Bluetooth that
 * takes $TEST_OFF_MS to switch off, and screens that say which they are and close after a moment. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "../src/bt.h"
#include "../src/drive.h"
#include "../src/film.h"
#include "../src/screen.h"
#include "../src/usb.h"

int usb_open(void) { return getenv("TEST_USB") ? 0 : -1; }
void usb_close(void) {}
int usb_write(const int16_t *pcm, int n) { (void)pcm; usleep((useconds_t)n * 20); return 0; }
void bt_look(bt_view *v) { *v = (bt_view){ .volume = -1 }; }
void bt_volume(int percent) { (void)percent; }
void bt_reconnect(void) {}
void bt_on_key(void (*fn)(int key)) { (void)fn; }
int bt_rate(void) { return 44100; }
int bt_write(const int16_t *pcm, int n) { (void)pcm; (void)n; return -1; }
void bt_off(void) { const char *ms = getenv("TEST_OFF_MS"); usleep((useconds_t)(ms ? atoi(ms) : 0) * 1000); }

int drive_look(void) { return 0; }
void drive_off(void) {}

int film_main(int link, int64_t at, const char *path) { return dprintf(1, "film %d %lld %s\n", link, (long long)at, path) < 0; }
const char *film_shown(void) { return getenv("TEST_FILM"); }
void films_in(const char *const *folders, int n) { (void)folders; (void)n; }

int screen_show(int which, int place, int (*turn)(void)) {
    printf("screen %d at %d\n", which, place);
    fflush(stdout);
    for (int i = 0; i < 10; i++) {
        const int next = turn();
        if (next >= 0) return next;
        usleep(20000);
    }
    return SCREEN_NONE;
}
