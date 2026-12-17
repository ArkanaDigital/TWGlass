// SPDX-License-Identifier: AGPL-3.0-or-later
/* Receive an already running stream as in LAP87/OpenDJI's
 * sdr/pigeon_sdr_daemon.c. usbfs requires O_RDWR even for bulk IN. */
#include "pigeon.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

_Static_assert(G2_PIGEON_EP & USB_DIR_IN, "Pigeon is receive only");
static int fd = -1;
static unsigned head;
static struct usbdevfs_urb urbs[G2_PIGEON_URBS];
static int8_t buffers[G2_PIGEON_URBS][G2_PIGEON_BYTES] __attribute__((aligned(4096)));
static enum { FREE, PENDING, READY, BORROWED } state[G2_PIGEON_URBS];

static int attribute(int dev, const char *name, int base) {
    int attr = openat(dev, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (attr < 0) return -1;
    char s[7];
    ssize_t n = read(attr, s, sizeof s - 1);
    close(attr);
    if (n <= 0) return -1;
    if (s[n-1] == '\n') --n;
    s[n] = 0;
    if (base == 16 ? n != 4 : n < 1 || n > 3) return -1;
    if (strspn(s, base == 16 ? "0123456789abcdefABCDEF" : "0123456789") != (size_t)n) return -1;
    return (int)strtol(s, NULL, base);
}

int pigeon_find(char *path, size_t size) {
    if (!path || !size) { errno = EINVAL; return -1; }
    path[0] = 0;
    if (size < sizeof(G2_USB_ROOT "/000/000")) { errno = ENAMETOOLONG; return -1; }
    DIR *devices = opendir(G2_USB_SYS);
    if (!devices) { if (errno == ENOENT) errno = ENODEV; return -1; }
    int bus = 0, addr = 0, error = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(devices);
        if (!entry) { error = errno; break; }
        /* USB device entries are symlinks. Skip interface entries (1-2:1.0). */
        if (entry->d_name[0] == '.' || strchr(entry->d_name, ':')) continue;
        int dev = openat(dirfd(devices), entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dev < 0) continue;
        if (attribute(dev, "idVendor", 16) == G2_PIGEON_VID &&
            attribute(dev, "idProduct", 16) == G2_PIGEON_PID) {
            int b = attribute(dev, "busnum", 10), a = attribute(dev, "devnum", 10);
            if (b > 0 && a > 0) {
                if (bus) error = EBUSY;
                bus = b;
                addr = a;
            }
        }
        close(dev);
        if (error) break;
    }
    closedir(devices);
    if (error || !bus) { errno = error ? error : ENODEV; return -1; }
    snprintf(path, size, G2_USB_ROOT "/%03d/%03d", bus, addr);
    return 0;
}

static int device_path(const char *path) {
    static const char prefix[] = G2_USB_ROOT "/";
    if (!path || strncmp(path, prefix, sizeof prefix - 1)) return 0;
    const char *p = path + sizeof prefix - 1;
    return strlen(p) == 7 && p[3] == '/' && strspn(p, "0123456789") == 3 &&
           strspn(p + 4, "0123456789") == 3 && strncmp(p, "000", 3) && strcmp(p + 4, "000");
}

static unsigned le16(const uint8_t *p) {
    return p[0] | (unsigned)p[1] << 8;
}

/* Check descriptors on the same open device we will claim. A bus address
 * may have been reassigned since the operator selected the stream. */
static int matches(void) {
    struct stat st;
    uint8_t d[4096];
    if (fstat(fd, &st) || !S_ISCHR(st.st_mode)) return 0;
    ssize_t n = pread(fd, d, sizeof d, 0);
    if (n < USB_DT_DEVICE_SIZE + USB_DT_CONFIG_SIZE || d[0] != USB_DT_DEVICE_SIZE ||
        d[1] != USB_DT_DEVICE || le16(d + 8) != G2_PIGEON_VID || le16(d + 10) != G2_PIGEON_PID)
        return 0;
    const uint8_t *cfg = d + USB_DT_DEVICE_SIZE;
    unsigned len = le16(cfg + 2);
    if (cfg[1] != USB_DT_CONFIG || cfg[0] < USB_DT_CONFIG_SIZE || len > (unsigned)n - USB_DT_DEVICE_SIZE)
        return 0;
    int ours = 0, found = 0;
    for (unsigned i = cfg[0]; i < len; i += cfg[i]) {
        const uint8_t *p = cfg + i;
        if (p[0] < 2 || p[0] > len - i) return 0;
        if (p[1] == USB_DT_INTERFACE)
            ours = p[0] >= USB_DT_INTERFACE_SIZE && p[2] == G2_PIGEON_IFACE && !p[3] && p[4];
        if (ours && p[1] == USB_DT_ENDPOINT && p[0] >= USB_DT_ENDPOINT_SIZE &&
            p[2] == G2_PIGEON_EP && (p[3] & USB_ENDPOINT_XFERTYPE_MASK) == USB_ENDPOINT_XFER_BULK)
            found = 1;
    }
    return found;
}

void pigeon_close(void) {
    if (fd < 0) return;
    int saved = errno;
    for (unsigned i = 0; i < G2_PIGEON_URBS; ++i) {
        if (state[i] == PENDING) ioctl(fd, USBDEVFS_DISCARDURB, &urbs[i]);
        state[i] = FREE;
    }
    unsigned iface = G2_PIGEON_IFACE;
    ioctl(fd, USBDEVFS_RELEASEINTERFACE, &iface);
    close(fd);
    fd = -1;
    errno = saved;
}

static int submit(unsigned i) {
    struct usbdevfs_urb *u = &urbs[i];
    memset(u, 0, sizeof *u);
    u->type = USBDEVFS_URB_TYPE_BULK;
    u->endpoint = G2_PIGEON_EP;
    u->buffer = buffers[i];
    u->buffer_length = G2_PIGEON_BYTES;
    if (ioctl(fd, USBDEVFS_SUBMITURB, u) < 0) return -1;
    state[i] = PENDING;
    return 0;
}

int pigeon_open(const char *path) {
    if (fd >= 0) { errno = EBUSY; return -1; }
    if (!device_path(path)) { errno = EINVAL; return -1; }
    fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    unsigned iface = G2_PIGEON_IFACE;
    if (!matches()) errno = ENODEV;
    else if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &iface) == 0) {
        head = 0;
        for (unsigned i = 0; i < G2_PIGEON_URBS; ++i)
            if (submit(i)) { pigeon_close(); return -1; }
        return 0;
    }
    int saved = errno;
    close(fd);
    fd = -1;
    errno = saved;
    return -1;
}

static int64_t monotonic_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

ssize_t pigeon_read(const int8_t **samples, int timeout_ms) {
    if (fd < 0 || !samples || timeout_ms < 0) { errno = EINVAL; return -1; }
    *samples = NULL;
    if (state[head] == BORROWED) {
        if (submit(head)) return -1;
        head = (head + 1) % G2_PIGEON_URBS;
    }
    /* Reap completions in any order, but the decoder must see submission
     * order. Only resubmit a slot once the decoder has consumed its bytes. */
    int64_t deadline = monotonic_ms() + timeout_ms;
    while (state[head] != READY) {
        struct usbdevfs_urb *u = NULL;
        if (ioctl(fd, USBDEVFS_REAPURBNDELAY, &u) == 0) {
            unsigned i = 0;
            while (i < G2_PIGEON_URBS && u != &urbs[i]) ++i;
            if (i == G2_PIGEON_URBS || state[i] != PENDING) { errno = EIO; return -1; }
            state[i] = FREE;
            if (u->status || u->actual_length < 0 || u->actual_length > G2_PIGEON_BYTES) {
                errno = EIO;
                return -1;
            }
            state[i] = READY;
            continue;
        }
        if (errno == EINTR) return 0;
        if (errno != EAGAIN) return -1;
        int64_t left = deadline - monotonic_ms();
        if (left <= 0) return 0;
        /* usbfs signals completed asynchronous transfers with POLLOUT. */
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int rc = poll(&p, 1, (int)left);
        if (!rc || (rc < 0 && errno == EINTR)) return 0;
        if (rc < 0) return -1;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) { errno = EIO; return -1; }
    }
    state[head] = BORROWED;
    *samples = buffers[head];
    return urbs[head].actual_length;
}
