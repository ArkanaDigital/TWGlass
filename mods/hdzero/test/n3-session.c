// SPDX-License-Identifier: AGPL-3.0-or-later
// Behind the N3 daemon (mods/analog/test/n3-radio.ts): one HDZero session per run, from the menu's request to the return
// to DJI. The decoder dies or hangs, the menu asks for channels, or the camera is too strong.
#define CHECK(x) do { if (!(x)) { err_str("failed: " #x "\n"); return 1; } } while (0)

#include "analog_bands.h"
#include "../n3/card.h"
/* The menu offers what the receiver takes, and the picture's card names it: the same channels, by the same names. */
static int menu_agrees(void)
{
    int n = 0;
    for (int b = 0; b < 11; b++) for (int c = 0; c < 8; c++) {
        if (!hdzero_channel(b, c)) continue;
        const char *name = hdz_ch_label(AM_BAND_FREQ[b][c]);
        const u32 meta = hdz_card_meta((unsigned)AM_BAND_FREQ[b][c], 4);
        const char hdz[] = { name[0], 0 };
        if ((meta >> 2 & 15u) != band_lbl_to_idx(hdz) || (meta >> 6 & 7u) != (u32)c || !(meta >> 9 & 1u) || meta >> 28 != 4u) return 0;
        if (hdz_ch_index(AM_BAND_FREQ[b][c]) < 0 || name[0] != (b == 6 ? 'L' : TG_CHANNEL_BANDS[b][0]) || name[1] != '1' + c) return 0;
        n++;
    }
    return n == HDZ_NUM_CH && !hdz_card_meta(1, 0);
}

static void number(const char *what, double v)
{
    char line[80], *p = buf_str(line, what);
    p = buf_str(p, " "); p = buf_s64(p, (s64)v); buf_str(p, "\n");
    out_str(line);
}

int main(int argc, char **argv)
{
    const char *what = argv[2];
    static const char start[] = "hdzero-start\n";
    struct hdz_stat st;
    (void)argc;
    CHECK(menu_agrees());
    g_hud_side = 2;
    g_hud_layout = 1;
    g_hud_size = 7;      /* out of range: medium */
    g_hud_color = 3;
    radio.dir = argv[1];
    for (int i = 0; i < 45; i++) radio.step[i] = i % 5 ? 1.5 : 5;
    radio.camera[0].mhz = 5473;
    radio.camera[0].db = 45;
    int wanted = 5473, saved = 0, sessions = 1;
    double end = 16e6;
    sys_unlink(PATH_HDZERO_CONF);
    s64 fd = sys_open(PATH_ANALOG_CMD, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    sys_write((int)fd, start, sizeof start - 1);
    sys_close((int)fd);
    sdr_cmd_cursor cursor = { sizeof start - 1, 0 };

    const int bench = streq(what, "bench"), menu = streq(what, "menu");
    int never = streq(what, "never");
    if (streq(what, "ends")) radio.lives = 1.7e6;
    if (streq(what, "hangs")) radio.hangs = 3e6;
    if (never) radio.lives = 1;
    if (menu) {
        radio.control[0].at = 6e6;
        radio.control[0].line = "hdzero-channel 5658\n";
        radio.control[1].at = 7e6;
        radio.control[1].line = "hdzero-search\n";
        radio.camera[1].mhz = 5800;   /* too strong for the gain a channel starts with, and heard on 5806 too */
        radio.camera[1].db = 80;
        saved = wanted = 5800;
    }
    if (streq(what, "cancel")) {
        radio.control[0].at = 6e6;
        radio.control[0].line = "hdzero-search\n";
        end = 6.1e6;
        saved = 5473;
    }
    if (streq(what, "nothing")) {     /* a search that finds no camera returns */
        radio.camera[0].db = 0;
        radio.camera[0].mhz = 0;
        radio.control[0].at = 6e6;
        radio.control[0].line = "hdzero-search\n";
        saved = 5473;
    }
    if (streq(what, "skipped")) {
        radio.skipped = 5800;
        radio.control[0].at = 6e6;
        radio.control[0].line = "hdzero-channel 5800\n";
        radio.control[1].at = 8e6;
        radio.control[1].line = "hdzero-search\n";
        radio.control[2].at = 7e6;
        radio.control[2].line = "camera 5658 45";
        saved = wanted = 5658;
    }
    if (streq(what, "near")) {
        radio.camera[0].db = 95;
        radio.control[0].at = 8e6;
        radio.control[0].line = "camera 5473 40";
        radio.control[1].at = 12e6;
        radio.control[1].line = "camera 5473 95";
    }
    if (streq(what, "busy")) {
        radio.stall = 10e3;
        radio.every = 97e3;
    }
    if (streq(what, "slow")) radio.slow = 1;
    if (streq(what, "narrow")) never = radio.slow = 99;
    if (streq(what, "broken")) never = radio.broken = 1;
    if (streq(what, "deaf")) {
        radio.deaf = 9e6;
        radio.camera[0].db = 70;
    }
    if (streq(what, "stuck")) {
        radio.stuck = 1;
        sessions = 2;
        radio.control[0].at = 8e6;
        radio.control[0].line = "set-mode digital\n";
    }
    radio.control[7].at = end;
    radio.control[7].line = "set-mode digital\n";
    int pid;
    if (bench) hdz_start_decoder(&pid, 5473);
    const double began = radio.time;
    for (int i = 0; i < sessions; i++) hdz_live(&cursor, now_us(), 0, !bench, !bench);

    number("session, ms", (radio.time - began) / 1e3);
    number("decoders", radio.decoders);
    number("packets", radio.packets);
    number("breaks in their sequence", radio.breaks);
    number("longest time without packets, ms", radio.dark / 1e3);
    number("samples lost between epochs", radio.lost);
    number("tunes", radio.tunes);
    if (radio.searching) number("searching on the screen, ms", radio.after / 1e3);
    number("level too high, ms", radio.loud / 1e3);
    number("level too low, ms", radio.faint / 1e3);
    number("gain index", g_ch0_idx);

    /* Whatever happened, DJI gets its radio and its screen back, and the next control is read. */
    CHECK(radio.setups == sessions && radio.reverts == sessions && radio.running == bench && !radio.pinned && g_hdz_fifo < 0);
    CHECK(sc6(SYS_newfstatat, (u64)AT_FDCWD, (u64)PATH_SHM_BIN, (u64)&st, 0, 0, 0) == -2);
    CHECK(!cursor.discard_line && g_ch0_max == CH0_AGC_MAX_IDX && !g_ch0_steady && !g_ch0_pending);
    if (never) {
        CHECK(radio.decoders <= 5 && radio.time < 7e6);
        return 0;
    }
    if (bench) {
        CHECK(radio.packets > 29000 && radio.time - began < 3.6e6 + N3_BENCH_MS * 1e3);
        return 0;
    }
    CHECK(radio.time > end && radio.time < end + 0.3e6);
    CHECK((radio.card & 0xffffffu) == (1u | 16u | 64u | 1u << 10 | 3u << 12 | 1u << 15 | 2u << 16));
    number("level on the card, dBm", (s32)radio.card >> 24);
    CHECK((s32)radio.card >> 24 < -20 && (s32)radio.card >> 24 > -111);
    CHECK((int)hdz_saved_channel() == (saved ? saved : 5473) && radio.mhz == wanted);
    CHECK(radio.gaps <= (radio.hangs > 0));   /* the end has to wait for a decoder that hangs */
    if (radio.lives) CHECK(radio.decoders >= 6 && radio.dark < 100e3 && radio.packets > 35000);
    else if (radio.hangs) CHECK(radio.decoders >= 3 && radio.dark < 2.6e6);
    else CHECK(radio.decoders == sessions);
    if (menu) CHECK(radio.said == 5800 && radio.searching == 1 && radio.dark < 1.5e6 && radio.after > 0.5e6);
    if (radio.deaf) CHECK(g_ch0_idx > 10);
    if (radio.stall) CHECK(!radio.breaks);
    if (streq(what, "near")) CHECK(radio.loud < 300e3 && radio.faint < 200e3);
    return 0;
}
