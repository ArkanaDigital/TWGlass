// SPDX-License-Identifier: AGPL-3.0-or-later
// Publish exactly one synthetic commit between polls, independent of host load.
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

static unsigned polls, headers;

int __wrap_usleep(useconds_t delay) {
    (void)delay;
    polls++;
    return 0;
}

ssize_t __real_pread(int fd, void *data, size_t n, off_t pos);
ssize_t __wrap_pread(int fd, void *data, size_t n, off_t pos) {
    ssize_t got = __real_pread(fd, data, n, pos);
    if (!pos && got == 512 && polls) {
        uint8_t *header = data;
        header[36]++;
        // The second header read in this poll follows the pixel copy.
        const char *torn = getenv("N3_TORN");
        if (++headers == 2 && torn && *torn) header[256]++;
    }
    return got;
}
