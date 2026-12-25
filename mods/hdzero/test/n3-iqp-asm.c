// SPDX-License-Identifier: AGPL-3.0-or-later
/* The radio's packer (hdz_radio_pack, ARM assembly) against the same arithmetic in plain C: every 16-bit value
 * in both halves at every shift. Built for ARM without a C library and run in qemu-arm: exit code 0 when every
 * byte agrees and nothing outside the packet is written. */
#include <stdint.h>
#include "../n3/radio_iqp.h"

enum { PAIRS = 65536 };
#define GUARD 0xa55a1234u
static uint32_t src[4 * PAIRS], out[PAIRS / 2 + 2];

static int limit(int v, unsigned shift) { v >>= shift; return v < -128 ? -128 : v > 127 ? 127 : v; }
static void sys_exit(int code) { register int r0 __asm__("r0") = code; register int r7 __asm__("r7") = 1; __asm__ volatile("svc 0" :: "r"(r0), "r"(r7)); }
int main(void)
{
    uint32_t bad = 0;
    for (int i = 0; i < PAIRS; ++i) {
        src[4*i] = (uint32_t)(uint16_t)(32767 - i) << 16 | (uint16_t)(i - 32768);
        src[4*i + 1] = src[4*i + 2] = src[4*i + 3] = ~src[4*i]; // the other antenna and the sample between, never packed
    }
    for (unsigned shift = 0; shift <= 8; shift += 2) {
        out[0] = out[PAIRS / 2 + 1] = GUARD;
        hdz_radio_pack(out + 1, src, PAIRS, shift);
        const int8_t *b = (const int8_t *)(out + 1);
        for (int i = 0; i < PAIRS; ++i)
            bad += b[2*i] != limit((int16_t)src[4*i], shift) || b[2*i + 1] != limit((int16_t)(src[4*i] >> 16), shift);
        bad += out[0] != GUARD || out[PAIRS / 2 + 1] != GUARD;
    }
    return bad ? 1 : 0;
}
__attribute__((naked, noreturn)) void _start(void) { __asm__ volatile("bl main\n\tbl sys_exit_from_main\n\t"); }
void sys_exit_from_main(int code) { sys_exit(code); for (;;) { } }
