// SPDX-License-Identifier: AGPL-3.0-or-later
// Host test only. Send a generated 15.36 MS/s 540p60 test card, never a radio.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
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

static unsigned channel; // MHz in every packet, as the daemon writes it. 0: not from the daemon
// Beside it, for the signal card: the HUD on the right at -62 dBm.
#define CARD (1u | 32u | 64u | 1u << 10 | 1u << 15 | 1u << 16 | (uint32_t)-62 << 24)

static void send_card(const char *card, int writer, const char *video, const char *stop_file) {
    enum { PAIRS = HDZ_PAIRS, HALF = 384 };
    uint32_t samples[PAIRS], ring[4 * PAIRS] = {0}, packet[4 + PAIRS / 2];
    _Static_assert(sizeof packet == 8192 && HDZ_HEADER_BYTES == 16, "radio transfer size");
    int continuous = video != NULL, stopped = 0;
    int input = open(card, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    assert(input >= 0 && !fstat(input, &st) && S_ISREG(st.st_mode));
    assert(writer >= 0 && !fstat(writer, &st) && S_ISFIFO(st.st_mode));
    unsigned low = IQP_SHIFT_MAX_IQ88, high = 0;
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
            if (!stopped && sent >= 36 * (2 * HALF) && published_after(video, start + 10500000)) {
                if (!stop_file) break; // Standalone stops solely by closing its private pipe.
                int stop = open(stop_file, O_CREAT | O_WRONLY | O_EXCL, 0600);
                assert(stop >= 0 && !close(stop));
                stopped = 1; // Keep feeding the FIFO until the controller closes it.
            }
        }
        assert(read(input, samples, sizeof samples) == sizeof samples);
        if (!continuous && seq == HALF) continue; // one missing packet, including its samples
        // ANT2 carries the test card. ANT3 and the samples between stay silent.
        for (unsigned i = 0; i < PAIRS; ++i) ring[4*i] = samples[i];
        // Exercise both a contiguous slot and one crossing the 512 KiB ring.
        unsigned offset = (seq * PAIRS) % 32768u;
        unsigned first = offset + PAIRS <= 32768u ? PAIRS : 32768u - offset;
        hdz_radio_packet(packet, seq, ring, first, ring + 4*first);
        unsigned shift = packet[1] >> 24;
        if (shift < low) low = shift;
        if (shift > high) high = shift;
        assert(packet[0] == IQP_MAGIC && packet[1] == ((shift << 24) | (0x28u << 16) | (uint16_t)seq));
        assert(packet[2] == PAIRS && !packet[3]);
        packet[2] |= channel << 16;
        if (channel) packet[3] = CARD;
        ssize_t n = write(writer, packet, sizeof packet);
        if (n != sizeof packet) {
            assert(stopped && (n > 0 || errno == EPIPE));
            break;
        }
        ++sent;
    }
    if (stop_file) printf("%u\n", sent);
    else if (!continuous) printf("%zu IQP bytes, shift %u..%u\n", 2 * HALF * sizeof packet, low, high);
    assert(close(input) == 0);
}

#ifdef N3_RECEIVER_EXE
int hdz_start_decoder(int *pid, unsigned mhz);
int hdz_finish_decoder(int pid);

// What a session on the goggles has to live through: packets lost one after
// the other, zeros from a receiver that stood still, a pause while the radio
// changes its channel, and the kernel's request for a stack dump. The
// pictures must come back in the same session.
static void rough_link(const char *card, int writer, int pid) {
    static uint32_t silence[4 * HDZ_PAIRS], packet[HDZ_PACKET_BYTES / 4];
    for (unsigned seq = 0; seq < 120; seq += 2) {
        hdz_radio_packet(packet, seq, silence, HDZ_PAIRS, NULL);
        assert(write(writer, packet, sizeof packet) == sizeof packet);
    }
    memset(packet, 0, sizeof packet);
    for (int i = 0; i < 3; ++i) assert(write(writer, packet, sizeof packet) == sizeof packet);
    usleep(700000);
    assert(!kill(pid, 37));
    send_card(card, writer, NULL, NULL);
}

// The kernel ends a decoder with its picture on the panel. The next goes on
// in the same file, on the channel that the daemon found meanwhile.
static int replaced(const char *card, int writer, int pid) {
    struct stat before, after;
    unsigned seq = 0, shown = 0;
    send_card(card, writer, NULL, NULL);
    int fd = -1;
    for (int i = 0; i < 400 && seq < 4; ++i, usleep(10000)) {
        if (fd < 0) fd = open(N3_ANALOG_VIDEO, O_RDONLY | O_NOFOLLOW);
        if (fd >= 0) assert(pread(fd, &seq, sizeof seq, offsetof(sdr_shm3_t, commit_seq)) == sizeof seq);
    }
    assert(seq >= 4 && !fstat(fd, &before) && !kill(pid, SIGKILL) && !close(writer));
    assert(hdz_finish_decoder(pid) == -1);
    assert(pread(fd, &seq, sizeof seq, offsetof(sdr_shm3_t, commit_seq)) == sizeof seq);

    writer = hdz_start_decoder(&pid, 5473);
    assert(pid > 0 && writer >= 0 && fcntl(writer, F_SETFL, 0) == 0);
    static uint32_t packet[HDZ_PACKET_BYTES / 4] = { IQP_MAGIC, 0x28u << 16, HDZ_PAIRS | 1u << 16 };
    assert(write(writer, packet, sizeof packet) == sizeof packet); // the search
    channel = 5658;
    send_card(card, writer, NULL, NULL);
    for (int i = 0; i < 400 && shown < seq + 5; ++i, usleep(10000))
        assert(pread(fd, &shown, sizeof shown, offsetof(sdr_shm3_t, commit_seq)) == sizeof shown);
    unsigned flags, meta;
    int db;
    assert(pread(fd, &flags, 4, offsetof(sdr_shm3_t, flags)) == 4 && pread(fd, &meta, 4, offsetof(sdr_shm3_t, hud_meta)) == 4);
    assert(pread(fd, &db, 4, offsetof(sdr_shm3_t, signal_db)) == 4 && db == -62 && flags == ((CARD & 0xffffffu) | 9));
    assert(meta == (4u << 2 | 0u << 6 | 1u << 9 | 1u << 27 | 4u << 28)); // R1, a clean picture
    assert(shown >= seq + 5 && !stat(N3_ANALOG_VIDEO, &after) && before.st_ino == after.st_ino);
    assert(!close(writer) && !close(fd));
    return hdz_finish_decoder(pid);
}

// Only the daemon entry point is synthetic. The installed receiver's normal
// main, spawn actions, --hdzero-input reader and child reaping all run here.
int c_main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    int pid = -1, writer = hdz_start_decoder(&pid, 5473);
    assert(pid > 0 && writer >= 0);
    assert((fcntl(writer, F_GETFD) & FD_CLOEXEC) && (fcntl(writer, F_GETFL) & O_NONBLOCK));
    assert(fcntl(writer, F_SETFL, 0) == 0); // Let the decoder set the pace on slow CI hosts.
    if (argc == 3 && !strcmp(argv[1], "--replaced")) return replaced(argv[2], writer, pid);
    if (argc == 3) {
        rough_link(argv[2], writer, pid);
    } else if (argv[1][0] != '-') {
        send_card(argv[1], writer, N3_ANALOG_VIDEO, NULL);
    } else if (strcmp(argv[1], "--empty")) {
        static uint32_t silence[4 * HDZ_PAIRS], packet[HDZ_PACKET_BYTES / 4];
        hdz_radio_packet(packet, 0, silence, HDZ_PAIRS, NULL);
        if (!strcmp(argv[1], "--malformed")) packet[0] = 0;
        assert(write(writer, packet, sizeof packet) == sizeof packet);
        if (!strcmp(argv[1], "--stall")) {
            // A reader that never times out would keep the producer blocked.
            struct pollfd out = { .fd = writer };
            assert(poll(&out, 1, 8000) == 1 && (out.revents & POLLERR));
        }
    }
    assert(close(writer) == 0);
    int rc = hdz_finish_decoder(pid);
    assert(waitpid(pid, NULL, WNOHANG) == -1 && errno == ECHILD);
    return rc;
}
#else
int main(int argc, char **argv) {
    assert(argc == 3 || argc == 5);
    int writer = open(argv[2], O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
    assert(writer >= 0 && fcntl(writer, F_SETFL, 0) == 0);
    send_card(argv[1], writer, argc == 5 ? argv[3] : NULL, argc == 5 ? argv[4] : NULL);
    return close(writer);
}
#endif
