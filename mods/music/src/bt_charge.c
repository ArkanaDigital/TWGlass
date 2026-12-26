// SPDX-License-Identifier: AGPL-3.0-or-later
/* The charge of AirPods and Beats (airpods.h). shortcut: no other make's. They tell it over the hands-free profile, and
 * DJI's kernel has no RFCOMM for that. */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#include "airpods.h"
#include "bt.h"

struct l2cap_address { uint16_t family, psm; uint8_t device[6]; uint16_t cid; uint8_t type; };

static int greeted;                 /* one headset at a time */

int bt_charge_open(const char *address) {
    struct l2cap_address a = { .family = AF_BLUETOOTH, .psm = AIRPODS_PSM };
    uint8_t *d = a.device;
    if (sscanf(address, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", d + 5, d + 4, d + 3, d + 2, d + 1, d) != 6) return -1;
    const int fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    greeted = 0;
    if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) { close(fd); return -1; }
    return fd;
}

int bt_charge_look(int fd, int percent[3]) {
    struct pollfd p = { fd, POLLIN | POLLOUT, 0 };
    uint8_t m[1024];
    ssize_t n;
    if (poll(&p, 1, 0) < 0 || p.revents & (POLLERR | POLLHUP)) return -1;
    if (!greeted && p.revents & POLLOUT) greeted = send(fd, AIRPODS_HELLO, sizeof AIRPODS_HELLO, MSG_NOSIGNAL) > 0;
    while ((n = recv(fd, m, sizeof m, 0)) > 0) {
        if (m[0] == 1) send(fd, AIRPODS_TELL, sizeof AIRPODS_TELL, MSG_NOSIGNAL);       /* greeted back: not heard before */
        else airpods_charge(m, (size_t)n, percent);
    }
    return n < 0 && (errno == EAGAIN || errno == ENOTCONN) ? 0 : -1;
}
