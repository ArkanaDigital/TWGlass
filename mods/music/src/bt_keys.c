// SPDX-License-Identifier: AGPL-3.0-or-later
/* The headset's own buttons: BlueZ turns them into an input device named with the headset's address. */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "bt.h"

int bt_keys_open(const char *address) {
    for (int i = 0; i < 32; i++) {
        char path[32], name[64] = "";
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) > 0 && !strcasecmp(name, address) &&
            ioctl(fd, EVIOCGRAB, 1) == 0) return fd;    /* grabbed: DJI's interface would take them for its own */
        close(fd);
    }
    return -1;
}

int bt_keys_read(int fd) {
    struct input_event ev;
    ssize_t n;
    while ((n = read(fd, &ev, sizeof ev)) == (ssize_t)sizeof ev) {
        if (ev.type != EV_KEY || ev.value != 1) continue;
        switch (ev.code) {
        case KEY_PLAYCD: case KEY_PLAY: case KEY_PLAYPAUSE: return BT_KEY_PLAY;
        case KEY_PAUSECD: case KEY_PAUSE: case KEY_STOPCD: return BT_KEY_PAUSE;
        case KEY_NEXTSONG: return BT_KEY_NEXT;
        case KEY_PREVIOUSSONG: return BT_KEY_PREVIOUS;
        }
    }
    return n < 0 && errno != EAGAIN && errno != EINTR ? -1 : 0;
}
