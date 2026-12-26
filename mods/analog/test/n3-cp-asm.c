// SPDX-License-Identifier: GPL-3.0-or-later
/* The N3 signal processor's two-antenna kernel (cp_demod_asm, mode 2) against the same arithmetic in plain C, and
 * against a rotation whose phase step is known. Built for ARM without a C library and run in qemu-arm: the exit
 * code is 0 when everything agrees. */
#include "../n3/analog-n3/sdr/s2_cp_hook_n3.c"

uint32_t __cp_bss_start, __cp_bss_end; // the linker script's, for the hook's entry, which never runs here
enum { N = 4096 };
static uint32_t ring[4 * N];
static uint8_t got[N + 4];

static uint32_t iq(int i, int q) { return (uint32_t)(uint16_t)i | (uint32_t)(uint16_t)q << 16; }
static int re(uint32_t w) { return (int16_t)w; }
static int im(uint32_t w) { return (int16_t)(w >> 16); }
static int mag(int v) { return v ^ v >> 31; }
/* two ring words of one antenna, less the offset that is in both */
static uint32_t pair(uint32_t a, uint32_t b, uint32_t dc) { return iq(re(a) + re(b) - 2 * re(dc), im(a) + im(b) - 2 * im(dc)); }

static int model(uint32_t *prev, const uint32_t *w, uint32_t dc_a, uint32_t dc_b)
{
    const uint32_t z[2] = { pair(w[0], w[2], dc_a), pair(w[1], w[3], dc_b) };
    int dot = 0, cross = 0;
    for (int k = 0; k < 2; ++k) {
        dot += re(z[k]) * re(prev[k]) + im(z[k]) * im(prev[k]);
        cross += im(z[k]) * re(prev[k]) - re(z[k]) * im(prev[k]);
        prev[k] = z[k];
    }
    const int shift = 27 - __builtin_clz((unsigned)(mag(dot) | mag(cross) | 16));
    return (uint8_t)g_lut64[(dot >> shift & 63) | (cross >> shift & 63) << 6];
}

int main(void)
{
    const uint32_t dc_a = iq(37, -250), dc_b = iq(-91, 14);
    uint32_t prev[2] = { iq(300, -20), iq(-7, 410) }, seed = 1, bad = 0;

    g_st.prev_za = prev[0];
    g_st.prev_zb = prev[1];
    g_st.dc_a = dc_a;
    g_st.dc_b = dc_b;

    for (int i = 0; i < 4 * N; ++i) {
        seed = seed * 1664525u + 1013904223u;
        ring[i] = iq((int)(seed >> 8 & 4095) - 2048, (int)(seed >> 20) - 2048);
    }
    for (int i = 0; i < 4; ++i) got[N + i] = 0x5a;
    /* in two calls, as the segments of the offset fit do */
    cp_demod_asm(ring, got, 100, &g_st, g_lut64, 2);
    cp_demod_asm(ring + 1600, got + 400, N / 4 - 100, &g_st, g_lut64, 2);
    for (int k = 0; k < N; ++k) bad += got[k] != model(prev, ring + 4 * k, dc_a, dc_b);
    for (int i = 0; i < 4; ++i) bad += got[N + i] != 0x5a;
    bad += g_st.prev_za != prev[0] || g_st.prev_zb != prev[1];

    /* pi/16 per ring sample, antenna B a quarter turn behind: pi/8 per output sample, 127 codes = pi */
    int i = 500 << 14, q = 0;
    for (int k = 0; k < 2 * N; ++k) {
        const int x = i >> 14, y = q >> 14;
        ring[2 * k] = iq(x + re(dc_a), y + im(dc_a));
        ring[2 * k + 1] = iq(y + re(dc_b), -x + im(dc_b));
        const int64_t c = 16069, s = 3196; // cos and sin of pi/16 in 1/16384
        const int next = (int)((c * i - s * q) >> 14);
        q = (int)((s * i + c * q) >> 14);
        i = next;
    }
    cp_demod_asm(ring, got, N / 4, &g_st, g_lut64, 2);
    for (int k = 1; k < N; ++k) bad += (int8_t)got[k] < 14 || (int8_t)got[k] > 18;
    return bad ? 1 : 0;
}

static void sys_exit(int code) { register int r0 __asm__("r0") = code; register int r7 __asm__("r7") = 1; __asm__ volatile("svc 0" :: "r"(r0), "r"(r7)); }
void sys_exit_from_main(int code) { sys_exit(code); for (;;) { } }
__attribute__((naked, noreturn)) void _start(void) { __asm__ volatile("bl main\n\tbl sys_exit_from_main\n\t"); }
