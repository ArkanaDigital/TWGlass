// SPDX-License-Identifier: AGPL-3.0-or-later
// Host test only. Send a generated 15.36 MS/s 540p60 test card, never a radio.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "iq_pack.h"
#include "sdr_shm3.h"
#include "../n3/radio_iqp.h"

static uint64_t now_us(void) {
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int published_after(const char *video, uint64_t deadline) {
    int fd = open(video, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0; // Reacquiring after a rewind.
    uint64_t stamp;
    ssize_t n = pread(fd, &stamp, sizeof stamp, offsetof(sdr_shm3_t, frame_ts_us));
    close(fd);
    return n == sizeof stamp && stamp > deadline;
}

int main(int argc, char **argv) {
    enum { PAIRS = HDZ_PAIRS, HALF = 192 };
    uint32_t samples[PAIRS], antennas[2 * PAIRS] = {0}, packet[4 + PAIRS / 4];
    _Static_assert(sizeof packet == 8192 && HDZ_HEADER_BYTES == 16, "radio transfer size");
    assert(argc == 3 || argc == 5);
    int continuous = argc == 5, stopped = 0;
    int input = open(argv[1], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    int writer = open(argv[2], O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    assert(input >= 0 && !fstat(input, &st) && S_ISREG(st.st_mode));
    assert(writer >= 0 && !fstat(writer, &st) && S_ISFIFO(st.st_mode));
    // Open like the daemon, then let the decoder set the pace on slow CI hosts.
    assert(fcntl(writer, F_SETFL, 0) == 0);
    unsigned low = IQP_SHIFT_MAX_IQ44, high = 0;
    if (continuous) signal(SIGPIPE, SIG_IGN);
    uint64_t start = now_us();
    unsigned sent = 0;
    for (unsigned seq = 0; continuous || seq <= 2 * HALF; ++seq) {
        if (continuous) {
            // Spread each card over 300 ms to stay below the reset limit.
            // A skipped sequence keeps the decoder from joining two passes.
            if (sent && sent % (2 * HALF) == 0) {
                assert(lseek(input, 0, SEEK_SET) == 0);
                ++seq;
            }
            uint64_t due = start + sent * 300000ull / (2 * HALF), now = now_us();
            if (now < due) usleep(due - now);
            if (!stopped && sent >= 36 * (2 * HALF) && published_after(argv[3], start + 10500000)) {
                int stop = open(argv[4], O_CREAT | O_WRONLY | O_EXCL, 0600);
                assert(stop >= 0 && !close(stop));
                stopped = 1; // Keep feeding the FIFO until the controller closes it.
            }
        }
        assert(read(input, samples, sizeof samples) == sizeof samples);
        if (!continuous && seq == HALF) continue; // one missing packet, including its samples
        // ANT2 carries the test card. ANT3 stays silent.
        for (unsigned i = 0; i < PAIRS; ++i) antennas[2*i] = samples[i];
        // Exercise both a contiguous slot and one crossing the 512 KiB ring.
        unsigned offset = (seq * PAIRS) % 65536u;
        unsigned first = offset + PAIRS <= 65536u ? PAIRS : 65536u - offset;
        hdz_radio_packet(packet, seq, antennas, first, antennas + 2*first);
        unsigned shift = packet[1] >> 24;
        if (shift < low) low = shift;
        if (shift > high) high = shift;
        assert(packet[0] == IQP_MAGIC && packet[1] == ((shift << 24) | (0x22u << 16) | (uint16_t)seq));
        assert((uint16_t)packet[2] == PAIRS && !packet[3]);
        ssize_t n = write(writer, packet, sizeof packet);
        if (n != sizeof packet) {
            assert(stopped && (n > 0 || errno == EPIPE));
            break;
        }
        ++sent;
    }
    if (continuous) printf("%u\n", sent);
    else printf("%zu IQP bytes, shift %u..%u\n", 2 * HALF * sizeof packet, low, high);
    return close(writer) || close(input);
}
