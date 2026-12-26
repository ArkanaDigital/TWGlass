// SPDX-License-Identifier: AGPL-3.0-or-later
/* What main_n3.c starts, without audio hardware: a USB-C socket that takes sound while TEST_USB is set. */
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "../src/bt.h"
#include "../src/film.h"
#include "../src/film_notes.h"
#include "../src/screen.h"
#include "../src/usb.h"

int usb_open(void) { return getenv("TEST_USB") ? 0 : -1; }
void usb_close(void) {}
int usb_write(const int16_t *pcm, int frames) { (void)pcm; (void)frames; return 0; }
void bt_look(bt_view *v) { *v = (bt_view){ .phase = BT_OFF, .volume = -1 }; }
void bt_search(int on) { (void)on; }
void bt_choose(unsigned id) { (void)id; }
void bt_reconnect(void) {}
void bt_volume(int percent) { (void)percent; }
void bt_off(void) {}
void bt_on_key(void (*fn)(int)) { (void)fn; }
int bt_rate(void) { return 44100; }
int bt_write(const int16_t *pcm, int frames) { (void)pcm; (void)frames; return -1; }
int drive_look(void) { return 0; }
void drive_off(void) {}

int film_show(const char *path, int64_t at, int (*turn)(void), char why[128]) { (void)path; (void)at; (void)turn; why[0] = 0; return SCREEN_NONE; }
int film_main(int link, int64_t at, const char *path) { (void)link; (void)at; (void)path; return 1; }
const char *film_shown(void) { return NULL; }
int64_t film_left(const char *path, int *last) { (void)path; if (last) *last = 0; return 0; }
int screen_show(int which, int place, int (*turn)(void)) { (void)which; (void)place; (void)turn; return SCREEN_NONE; }
void films_in(const char *const *where, int n) { (void)where; (void)n; }
