// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled behind the daemon by n3-radio.ts. Run one iteration at a time by
 * appending commands when the daemon checks its menu on each pass. */
#undef timespec
#define spawn_worker_thread(fn, stack, flags) ((fn) == demod_worker_main)
#define probe_hook_live(fd, ms) 0
#include "n3-main.inc"
#undef sc6
#define timespec host_timespec
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *scenario;
static int opened, locked, opens, retunes, closes, ready, failed;
static unsigned freq, mask;
static int width, hot;
static n3_four_sink samples;
static int is(const char *s) { return streq(scenario, s); }

int n3_four_open(unsigned mhz, int wide, n3_four_sink sink)
{
    assert(locked && !opened && !g_four_live && !g_bb_active);
    opens++;
    opened = 1;
    samples = sink;
    freq = mhz;
    width = wide;
    return is("open-error") ? -1 : 0;
}
int n3_four_retune(unsigned mhz, int wide)
{
    assert(locked && opened && !g_four_live && !g_bb_active);
    retunes++;
    freq = mhz;
    width = wide;
    return 0;
}
int n3_four_close(void)
{
    assert(locked && opened && !g_four_live && !g_bb_active);
    closes++;
    opened = mask = 0;
    return 0;
}
int n3_four_poll(void)
{
    assert(opened && locked);
    if (failed) return -1;
    if (!ready) return 0;
    mask = 15;
    return 1;
}
unsigned n3_four_mask(void) { return mask; }
unsigned n3_four_gaps(void) { return failed && opened; }

static void append(const char *line)
{
    FILE *f = fopen(PATH_ANALOG_CMD, "a");
    assert(f && fputs(line, f) >= 0 && !fclose(f));
}
static void status(int live, int fallback)
{
    /* Inject the same performance snapshot as the independent demod worker. */
    g_st_valid = 1;
    g_st_chain = 9;
    write_analog_status_now(live, -70, 30, 1);
    char text[1024];
    FILE *f = fopen(PATH_ANALOG_ST, "r");
    assert(f);
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f);
    assert(strstr(text, "four_capable=1\n"));
    assert(strstr(text, live ? "four_mask=15\n" : "four_mask=0\n"));
    assert(strstr(text, fallback ? "four_fallback=1\n" : "four_fallback=0\n"));
    assert(!!strstr(text, "ant_active=FOUR\n") == live);
    if (live) assert(strstr(text, width ? "rx_mhz=20\n" : "rx_mhz=10\n"));
}

static void step(void)
{
    static int tick;
    assert(locked == opened);
    FILE *marker = fopen(N3_RF_LOCK "/live", "r");
    assert(!!marker == !!g_four_live);
    if (marker) fclose(marker);
    switch (tick++) {
    case 0:
        append("set-antenna four\nset-rxbw 10\nset-mode analog band R ch 5 freq 5806\n");
        return;
    case 1:
        assert(opens == 1 && freq == 5806 && !width && !g_four_live);
        if (is("open-error")) break;
        assert(opened && !radio.setups && !g_bb_active);
        status(0, 0);
        ready = 1;
        return;
    case 2: {
        assert(g_four_live && g_bb_active && g_bb_ant == 9 && g_bb_chain == 9 && g_bb_cp);
        const u8 block[] = { 32, 7, 251, 11 };
        const u64 wr = g_bb_wr;
        const u64 arrival = now_us() - 200;
        const u32 pi = g_pt_i;
        samples(block, sizeof block, 456, -8, arrival);
        assert(g_pt_i == pi + 1 && g_pt_us[pi & (BB_PT_N - 1)] == arrival);
        assert(g_bb_wr == wr + sizeof block && !memcmp(g_bb_ring + wr, block, sizeof block));
        assert(g_bb_pk_iq == 456 && g_four_gain == -8);
        status(1, 0);
        g_dvr_recording = 1;
        append("set-antenna 5\nsearch common\nset-gain 5\nset-finetune 1\nset-vmode fast\n"
               "set-rxbw 20\nset-cp 0\nset-mode analog band R ch 6 freq 5843\n");
        return;
    }
    case 3:
        assert(g_four_live && !retunes && !closes && !radio.setups);
        assert(g_dvr_recording && !g_rf_gain_mode && !g_finetune_nf && !g_video_mode);
        assert(g_cp_want && !g_rx_bw20 && g_bb_freq == 5806);
        g_dvr_recording = 0;
        append("set-antenna 9\nset-rxbw 20\nset-mode analog band R ch 6 freq 5843\n");
        return;
    case 4:
        assert(retunes == 1 && freq == 5843 && width && opens == 1 && !radio.setups);
        status(1, 0);
        if (is("digital")) append("set-mode digital\n");
        else if (is("dual")) append("set-antenna 5\n");
        else if (is("cp-off")) append("set-cp 0\n");
        else if (is("manual")) append("set-gain 5\n");
        else if (is("trim")) append("set-finetune 1\n");
        else if (is("fast")) append("set-vmode fast\n");
        else if (is("hot")) {
            hot = 1;
            status(1, 0);
            assert(g_four_hot);
        } else failed = 1;
        return;
    case 5:
        if (is("digital")) {
            assert(!opened && !g_four_live && closes == 1 && !radio.setups && !radio.reverts);
            status(0, 0);
            exit(0);
        }
        break;
    default:
        assert(!opened && !g_four_live && opens == 1 && closes == 1);
        assert(radio.epochs && radio.setups == 1);
        exit(0);
    }
    assert(!opened && !g_four_live && closes == 1 && radio.setups == 1);
    status(0, !is("dual"));
    tick = 6;
}

s64 sc6(u64, u64, u64, u64, u64, u64, u64);
s64 test_syscall(u64 nr, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)
{
    if (nr == SYS_openat) {
        const char *path = (const char *)b;
        if (streq(path, PATH_MENU_CMD)) step();
        if (streq(path, "/sys/class/thermal/thermal_zone0/temp")) return 777;
        if (!starts_with(path, ODJI_DIR "/")) return -2;
    }
    if (nr == SYS_read && a == 777) return snprintf((char *)b, c, "%d\n", hot ? N3_HOT_C : 42);
    if (nr == SYS_close && a == 777) return 0;
    if (nr == SYS_mkdirat) {
        if (streq((const char *)b, N3_RF_LOCK)) { assert(!locked); locked = 1; }
        return 0;
    }
    if ((nr == SYS_unlinkat || nr == SYS_renameat) && !starts_with((const char *)b, ODJI_DIR "/")) return -2;
    if (nr == SYS_renameat && !starts_with((const char *)d, ODJI_DIR "/")) return -2;
    if (nr == SYS_unlinkat && c == 0x200) { assert(locked); locked = 0; return 0; }
    if (nr == SYS_mlockall || nr == 172) return 0;
    return sc6(nr, a, b, c, d, e, f);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    radio.dir = ODJI_DIR;
    return c_main(1, argv);
}
