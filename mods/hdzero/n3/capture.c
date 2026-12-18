// SPDX-License-Identifier: AGPL-3.0-or-later
// Bench only. Record the start of one eight-second N3 HDZero sample stream to
// a file, asking the receiver for it the way the test decoder does: make the
// stream FIFO, append the request to the receiver's command file, read whole
// packets. Keeps reading to the end of the stream so the session ends normally.
// usage: capture <fifo> <command file> <packets to keep> <out file>
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { PACKET = 8192, SETUP_MS = 105000, IDLE_MS = 2000 };

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    const char *fifo = argv[1], *commands = argv[2], *out = argv[4];
    const size_t keep = (size_t)atoi(argv[3]);
    uint8_t *buf = malloc(keep * PACKET);
    static uint8_t rest[PACKET];
    if (!buf || !keep) return 2;
    struct stat made, st;
    if (mkfifo(fifo, 0600) || lstat(fifo, &made) || !S_ISFIFO(made.st_mode)) { perror("capture: fifo"); return 1; }
    int rc = 1, fd = open(fifo, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    int cmd = fd < 0 ? -1 : open(commands, O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    static const char request[] = "hdzero-live\n";
    size_t packets = 0, total = 0, part = 0;
    if (cmd < 0 || fstat(cmd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        write(cmd, request, sizeof request - 1) != (ssize_t)(sizeof request - 1)) { perror("capture: request"); goto done; }
    close(cmd);
    cmd = -1;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    uint64_t start = now_ms(), first = 0;
    if (poll(&p, 1, SETUP_MS) <= 0 || !(p.revents & POLLIN)) { fprintf(stderr, "capture: no stream within the setup time\n"); goto done; }
    first = now_ms();
    for (;;) {
        if (poll(&p, 1, IDLE_MS) <= 0) break;
        uint8_t *dst = packets < keep ? buf + packets * PACKET : rest;
        ssize_t n = read(fd, dst + part, PACKET - part);
        if (n == 0) break;
        if (n < 0) { if (errno == EAGAIN || errno == EINTR) continue; break; }
        part += (size_t)n;
        if (part == PACKET) { part = 0; ++total; if (packets < keep) ++packets; }
    }
    FILE *f = fopen(out, "wb");
    if (f && fwrite(buf, PACKET, packets, f) == packets && !fclose(f)) rc = 0;
    fprintf(stderr, "capture: first sample after %llu ms, %zu packets seen in %llu ms, %zu kept\n",
            (unsigned long long)(first - start), total, (unsigned long long)(now_ms() - first), packets);
done:
    if (cmd >= 0) close(cmd);
    if (fd >= 0) close(fd);
    if (!lstat(fifo, &st) && S_ISFIFO(st.st_mode) && st.st_dev == made.st_dev && st.st_ino == made.st_ino) unlink(fifo);
    return rc;
}
