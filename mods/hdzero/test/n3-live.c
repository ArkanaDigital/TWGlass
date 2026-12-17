// SPDX-License-Identifier: AGPL-3.0-or-later
// Host test only. Send a generated 15.36 MS/s 540p60 test card, never a radio.
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include "iq_pack.h"
#include "../n3/radio_iqp.h"

int main(int argc, char **argv) {
    enum { PAIRS = HDZ_PAIRS, HALF = 192 };
    uint32_t samples[PAIRS], antennas[2 * PAIRS] = {0}, packet[4 + PAIRS / 4];
    _Static_assert(sizeof packet == 8192 && HDZ_HEADER_BYTES == 16, "radio transfer size");
    assert(argc == 3);
    int input = open(argv[1], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    int writer = open(argv[2], O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    assert(input >= 0 && !fstat(input, &st) && S_ISREG(st.st_mode));
    assert(writer >= 0 && !fstat(writer, &st) && S_ISFIFO(st.st_mode));
    // Open like the daemon, then let the decoder set the pace on slow CI hosts.
    assert(fcntl(writer, F_SETFL, 0) == 0);
    unsigned low = IQP_SHIFT_MAX_IQ44, high = 0;
    for (unsigned seq = 0; seq <= 2 * HALF; ++seq) {
        assert(read(input, samples, sizeof samples) == sizeof samples);
        if (seq == HALF) continue; // one missing packet, including its samples
        // ANT2 carries the test card. ANT3 stays silent.
        for (unsigned i = 0; i < PAIRS; ++i) antennas[2*i] = samples[i];
        // Exercise both a contiguous slot and one crossing the 512 KiB ring.
        unsigned offset = (seq * PAIRS) % 65536u;
        unsigned first = offset + PAIRS <= 65536u ? PAIRS : 65536u - offset;
        hdz_radio_packet(packet, seq, antennas, first, antennas + 2*first);
        unsigned shift = packet[1] >> 24;
        if (shift < low) low = shift;
        if (shift > high) high = shift;
        assert(packet[0] == IQP_MAGIC && packet[1] == ((shift << 24) | (0x22u << 16) | seq));
        assert((uint16_t)packet[2] == PAIRS && !packet[3]);
        assert(write(writer, packet, sizeof packet) == sizeof packet);
    }
    printf("%zu IQP bytes, shift %u..%u\n", 2 * HALF * sizeof packet, low, high);
    return close(writer) || close(input);
}
