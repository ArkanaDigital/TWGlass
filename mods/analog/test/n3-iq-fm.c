// SPDX-License-Identifier: AGPL-3.0-or-later
/* Compare the fused streaming path with separate G3 filtering, phase and
 * conversion, including changes of CP precision at arbitrary packet edges. */
#include "../n3/analog-n3/sdr/n3_iq_fm.h"
#include "../view/iqlp.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static n3_iq_fm_t radio;
static iqlp_t reference;
static uint8_t phase[IQLP_MAX], previous;
static int8_t iq[IQLP_MAX*2], out[IQLP_MAX+1];
static unsigned seed = 277;

static void compare(unsigned n, unsigned up)
{
    for (unsigned k = 0; k < n; k++) {
        iqlp_i(&reference)[k] = (int16_t)(iq[2*k] * (128 >> up));
        iqlp_q(&reference)[k] = (int16_t)(iq[2*k+1] * (128 >> up));
    }
    const int first = !reference.have;
    out[n] = -128;
    iqlp_phase(&reference, (int)n, radio.lut, phase);
    assert(!n3_iq_fm_process(&radio, iq, n, up, out));
    assert(out[n] == -128);
    for (unsigned k = 0; k < n; k++) {
        const int delta = ((phase[k] - previous + 384) % 256) - 128;
        const int expected = first && !k ? 0 : (delta * 127 + 64) >> 7;
        assert(out[k] == expected && out[k] != -128);
        previous = phase[k];
    }
}

int main(void)
{
    assert(!n3_iq_fm_process(&radio, NULL, 0, 0, NULL));
    assert(n3_iq_fm_process(&radio, iq, 1, 4, out) < 0);
    assert(n3_iq_fm_process(&radio, iq, UINT32_MAX, 0, out) < 0);
    assert(n3_iq_fm_process(&radio, NULL, 1, 0, out) < 0);
    assert(n3_iq_fm_process(&radio, iq, 1, 0, NULL) < 0);
    assert(n3_iq_fm_process(NULL, iq, 1, 0, out) < 0);

    /* A carrier rotating by 45 degrees per sample crosses the wrap at both polarities. */
    static const int8_t tone[] = { 96,0, 68,68, 0,96, -68,68, -96,0, -68,-68, 0,-96, 68,-68 };
    for (int sign = -1; sign <= 1; sign += 2) {
        n3_iq_fm_reset(&radio);
        for (int k = 0; k < 2016; k++) {
            iq[2*k] = tone[k*2 % 16];
            iq[2*k+1] = (int8_t)(sign * tone[k*2 % 16 + 1]);
        }
        assert(!n3_iq_fm_process(&radio, iq, 2016, 2, iq));
        assert(!iq[0]);
        for (int k = 8; k < 2016; k++) assert(sign * iq[k] >= 30 && sign * iq[k] <= 34);
    }

    n3_iq_fm_init(&radio);
    for (unsigned round = 0; round < 64; round++) {
        if (round % 7 == 0) {
            n3_iq_fm_reset(&radio);
            iqlp_reset(&reference);
        }
        for (unsigned k = 0; k < sizeof iq; k++) {
            seed = seed * 1664525u + 1013904223u;
            iq[k] = (int8_t)(seed >> 24);
        }
        iq[0] = -128;
        iq[1] = 127;
        compare(1 + round % 33, round % 4);
        compare(2016, (round + 1) % 4);
        compare(IQLP_MAX, (round + 2) % 4);
        /* Same checksum bytes for native scalar and emulated NEON. */
        assert(fwrite(out, 1, IQLP_MAX, stdout) == IQLP_MAX);
    }
    return 0;
}
