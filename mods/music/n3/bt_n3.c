// SPDX-License-Identifier: AGPL-3.0-or-later
/* Goggles N3 firmware 01.00.0900 has no Bluetooth daemon or adapter: no bluetoothd, no libsbc, no
 * HCI device. The player's Bluetooth calls stay quiet and say so; the USB-C socket and DJI's own
 * audio service are the sound on this model. */
#include <stdio.h>
#include <string.h>

#include "bt.h"

static void (*g_on_key)(int key);

void bt_look(bt_view *v) {
    memset(v, 0, sizeof *v);
    v->phase = BT_OFF;
    v->volume = -1;
    snprintf(v->why, sizeof v->why, "Bluetooth is not available on this Goggles N3. Use USB-C headphones.");
}
void bt_search(int on) { (void)on; }
void bt_choose(unsigned id) { (void)id; }
void bt_reconnect(void) {}
void bt_volume(int percent) { (void)percent; }
void bt_off(void) { g_on_key = NULL; }
void bt_on_key(void (*fn)(int key)) { g_on_key = fn; }
int bt_rate(void) { return 44100; }
int bt_write(const int16_t *stereo, int frames) { (void)stereo; (void)frames; return -1; }
int bt_stack_up(const char *store, char *why, size_t n) { (void)store; snprintf(why, n, "no Bluetooth on Goggles N3"); return -1; }
int bt_keys_open(const char *address) { (void)address; return -1; }
int bt_keys_read(int fd) { (void)fd; return -1; }
int bt_charge_open(const char *address) { (void)address; return -1; }
int bt_charge_look(int fd, int percent[3]) { (void)fd; (void)percent; return -1; }
