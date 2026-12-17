// SPDX-License-Identifier: AGPL-3.0-or-later
/* No real USB access. Fail on any unrecognised request, including OUT. */
#include "../g2/pigeon.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

#define DEVICE G2_USB_ROOT "/001/002"
enum { FD = 35, N = G2_PIGEON_URBS };
static struct usbdevfs_urb *pending[N];
static int discovering;
static int opened, claimed, claims, busy, submits, fail_at = -1, slot = -1, length = 4, hangup;
static uint8_t desc[] = {
    18, 1, 0, 3, 0, 0, 0, 9, G2_PIGEON_VID & 255, G2_PIGEON_VID >> 8,
    G2_PIGEON_PID & 255, G2_PIGEON_PID >> 8, 0, 0, 0, 0, 0, 1,
    9, 2, 25, 0, 1, 1, 0, 128, 0,
    9, 4, G2_PIGEON_IFACE, 0, 1, 255, 0, 0, 0,
    7, 5, G2_PIGEON_EP, 2, 0, 4, 0,
};

int __wrap_open(const char *path, int flags, ...) {
    assert(!opened && !strcmp(path, DEVICE));
    assert(flags == (O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    opened = 1;
    submits = 0;
    return FD;
}

int __wrap_fstat(int fd, struct stat *st) {
    assert(fd == FD && opened);
    st->st_mode = S_IFCHR;
    return 0;
}

ssize_t __wrap_pread(int fd, void *buf, size_t len, off_t off) {
    assert(fd == FD && opened && !claimed && len >= sizeof desc && !off);
    memcpy(buf, desc, sizeof desc);
    return sizeof desc;
}

int __wrap_ioctl(int fd, unsigned long cmd, ...) {
    assert(fd == FD && opened);
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (cmd == USBDEVFS_CLAIMINTERFACE) {
        assert(!claimed && *(unsigned *)arg == G2_PIGEON_IFACE);
        claims++;
        if (busy) { errno = EBUSY; return -1; }
        claimed = 1;
        return 0;
    }
    assert(claimed);
    switch (cmd) {
    case USBDEVFS_SUBMITURB: {
        struct usbdevfs_urb *u = arg;
        assert(u->type == USBDEVFS_URB_TYPE_BULK && u->endpoint == G2_PIGEON_EP);
        assert(u->buffer && u->buffer_length == G2_PIGEON_BYTES && !pending[submits % N]);
        if (submits == fail_at) { errno = EIO; return -1; }
        pending[submits++ % N] = u;
        return 0;
    }
    case USBDEVFS_REAPURBNDELAY: {
        if (slot < 0) { errno = EAGAIN; return -1; }
        struct usbdevfs_urb *u = pending[slot];
        assert(u);
        memset(u->buffer, slot + 1, u->buffer_length);
        u->actual_length = length;
        *(struct usbdevfs_urb **)arg = u;
        pending[slot] = NULL;
        slot = -1;
        return 0;
    }
    case USBDEVFS_DISCARDURB:
        for (int i = 0; i < N; ++i)
            if (pending[i] == arg) { pending[i] = NULL; return 0; }
        abort();
    case USBDEVFS_RELEASEINTERFACE:
        assert(*(unsigned *)arg == G2_PIGEON_IFACE);
        for (int i = 0; i < N; ++i) assert(!pending[i]);
        claimed = 0;
        return 0;
    default: abort();
    }
}

int __real_close(int fd);
int __wrap_close(int fd) {
    if (discovering) return __real_close(fd);
    assert(fd == FD && opened && !claimed);
    opened = 0;
    return 0;
}

int __wrap_poll(struct pollfd *p, nfds_t n, int ms) {
    assert(n == 1 && p->fd == FD && p->events == POLLOUT && ms > 0 && ms <= 100);
    p->revents = hangup ? POLLHUP : 0;
    return hangup;
}

int main(int argc, char **argv) {
    const int8_t *buf = NULL;
    assert(argc == 2);
    if (!strncmp(argv[1], "find-", 5)) {
        discovering = 1;
        char path[sizeof(DEVICE)] = "old";
        assert(pigeon_find(path, sizeof path - 1) == -1 && errno == ENAMETOOLONG && !path[0]);
        int rc = pigeon_find(path, sizeof path);
        if (!strcmp(argv[1], "find-one"))
            assert(!rc && !strcmp(path, G2_USB_ROOT "/002/123"));
        else
            assert(rc == -1 && !path[0] && errno == (!strcmp(argv[1], "find-many") ? EBUSY : ENODEV));
        assert(!opened && !claims);
    } else if (!strcmp(argv[1], "identify")) {
        assert(pigeon_open(G2_USB_ROOT "/../002") == -1);
        assert(pigeon_open(DEVICE "/extra") == -1);
        const unsigned bad[] = {8, 10, 20, 29, 30, 38, 39};
        for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            desc[bad[i]] ^= 1;  // ID, total length, interface, alt setting, endpoint or type
            assert(pigeon_open(DEVICE) == -1 && !opened && !claims);
            desc[bad[i]] ^= 1;
        }
        busy = 1;
        assert(pigeon_open(DEVICE) == -1 && errno == EBUSY && claims == 1);
    } else if (!strcmp(argv[1], "stream")) {
        assert(!pigeon_open(DEVICE) && submits == N);
        slot = 1;
        assert(pigeon_read(&buf, 100) == 0 && !buf);
        for (int i = 0; i < N + 2; ++i) {
            if (i != 1) slot = i % N;
            assert(pigeon_read(&buf, 100) == length && buf[0] == i % N + 1);
            assert(submits == N + i && !pending[i % N]);
        }
    } else if (!strcmp(argv[1], "errors")) {
        fail_at = N - 1;
        assert(pigeon_open(DEVICE) == -1 && !opened);
        fail_at = N;
        assert(!pigeon_open(DEVICE));
        slot = 0;
        assert(pigeon_read(&buf, 100) == length);
        assert(pigeon_read(&buf, 100) == -1);
        pigeon_close();
        fail_at = -1;
        assert(!pigeon_open(DEVICE));
        length = G2_PIGEON_BYTES + 1;
        slot = 0;
        assert(pigeon_read(&buf, 100) == -1);
        pigeon_close();
        assert(!pigeon_open(DEVICE));
        hangup = 1;
        assert(pigeon_read(&buf, 100) == -1);
    } else abort();
    pigeon_close();
    assert(!opened && !claimed);
    return 0;
}
