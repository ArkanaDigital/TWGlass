/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MUSIC_USB_H
#define MUSIC_USB_H

#include <stdint.h>

#define USB_RATE 48000              /* what DJI's own sounds use */

/* Headphones in the USB-C socket. For the player's thread. */
int usb_open(void);                 /* -1: nothing plugged in */
int usb_write(const int16_t *stereo, int frames);           /* blocks at the pace heard; -1: unplugged */
void usb_close(void);
#endif
