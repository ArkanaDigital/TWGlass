// SPDX-License-Identifier: AGPL-3.0-or-later
#define ODJI_ANALOG_TEST
#include "../n3/analog-n3/mods/mods/analog-menu/analog_menu.c"
#include <assert.h>

static am_settings_t settings;
static am_status_t status;
static am_ui_t ui;
static long ms;

static void focus(int cat, int id) {
    am_settings_defaults(&settings);
    am_status_defaults(&status);
    settings.mode = status.link = 1;
    ui = (am_ui_t){ .cat = cat, .depth = AM_DEPTH_SUB };
    int count;
    const int *rows = am_cat_rows(cat, &count);
    for (int i = 0; i < count; ++i)
        if (rows[i] == id) { ui.sub_row[cat] = i; return; }
    assert(0 && "Missing menu row");
}

static int press(int key) { return am_input(&ui, &settings, &status, key, ++ms, 3); }
#define KEY(k) press(TG_KEY_##k##_CODE)

static void navigation(int right) {
    int inward = right ? TG_KEY_LEFT_CODE : TG_KEY_RIGHT_CODE;
    int outward = right ? TG_KEY_RIGHT_CODE : TG_KEY_LEFT_CODE;
    focus(AM_CAT_MODS, R_OPEN_DISPLAY);
    settings.menu_side = right;
    ui.depth = AM_DEPTH_RAIL;
    press(inward); assert(ui.depth == AM_DEPTH_SUB);
    press(inward); assert(ui.cat == AM_CAT_DISPLAY);
    press(inward); assert(ui.depth == AM_DEPTH_PICK);
    assert(KEY(DOWN) == AM_RES_THEME_PREV && settings.theme_idx == 1);
    assert(press(outward) == AM_RES_THEME_PREV && settings.theme_idx == 0 && !ui.dirty);
    assert(ui.depth == AM_DEPTH_SUB);
    press(outward); assert(ui.cat == AM_CAT_MODS && ui.depth == AM_DEPTH_SUB);
    press(outward); assert(ui.depth == AM_DEPTH_RAIL);
    KEY(UP); assert(ui.cat == AM_CAT_HOME);
    KEY(UP); assert(ui.cat == AM_CAT_SYSTEM);
    KEY(UP); assert(ui.cat == AM_CAT_LOGS);
    assert(KEY(OK) == AM_RES_SCAN_LOGS && ui.depth == AM_DEPTH_SUB);
    KEY(BACK);
    assert(KEY(BACK) == AM_RES_CLOSE);
    focus(AM_CAT_ANALOG, R_MODE);
    settings.menu_side = right;
    press(inward); assert(!ui.confirm_until && settings.mode && !ui.action[0]);
}

static void channels(void) {
    focus(AM_CAT_ANALOG, R_QUICK);
    KEY(OK); assert(ui.quick && ui.quick_tile == Q_BAND);
    KEY(UP); assert(ui.chan_band == 5 && ui.chan_ch == 4); // R1 to L5, skipping L1–4.
    KEY(RIGHT); KEY(DOWN);
    assert(ui.quick_tile == Q_CHANNEL && ui.chan_ch == 7);
    KEY(BACK); assert(!ui.quick && settings.band == 4 && !settings.channel && !ui.dirty);
    KEY(OK); KEY(UP);
    ms = ui.quick_until - 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.quick && !ui.dirty && !ui.backend_dirty);
    KEY(OK); KEY(UP); KEY(RIGHT); KEY(UP);
    assert(KEY(OK) == AM_RES_APPLY && ui.dirty && ui.backend_dirty && !ui.quick);
    assert(settings.band == 5 && settings.channel == 5 && settings.freq_mhz == AM_BAND_FREQ[5][5]);

    focus(AM_CAT_ANALOG, R_CH_GRID);
    KEY(OK); KEY(DOWN);
    assert(KEY(OK) == AM_RES_NONE && ui.channel_panel && !ui.dirty && ui.toast[0]);
    KEY(UP); KEY(RIGHT);
    assert(KEY(OK) == AM_RES_APPLY && !ui.channel_panel && settings.channel == 1);
    focus(AM_CAT_ANALOG, R_QUICK);
    settings.mode = 0;
    KEY(OK); assert(ui.channel_panel && !ui.quick);
    KEY(BACK); assert(!ui.channel_panel && !ui.dirty);
}

static void confirmations(void) {
    focus(AM_CAT_ANALOG, R_QUICK);
    KEY(OK); KEY(LEFT); KEY(LEFT);
    KEY(LEFT); assert(ui.quick_tile == Q_EXIT);
    assert(ui.quick_tile == Q_EXIT && KEY(OK) == AM_RES_NONE && ui.confirm_until);
    KEY(BACK); assert(!ui.quick && !ui.confirm_until && settings.mode);
    KEY(OK); KEY(LEFT); KEY(LEFT); KEY(OK);
    KEY(RIGHT); assert(!ui.confirm_until && !ui.toast[0]);
    KEY(LEFT); KEY(OK);
    ms = ui.confirm_until - 1;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until > ms && settings.mode);
    status.armed = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.action[0] && settings.mode);
    status.armed = 0;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    assert(KEY(OK) == AM_RES_APPLY_CLOSE && !settings.mode && !ui.confirm_until);

    focus(AM_CAT_ANALOG, R_QUICK);
    KEY(OK); KEY(LEFT);
    assert(ui.quick_tile == Q_SEARCH && KEY(OK) == AM_RES_NONE && !ui.scan_running);
    status.armed = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.scan_running);
    status.armed = 0;
    assert(KEY(OK) == AM_RES_NONE && KEY(OK) == AM_RES_APPLY);
    assert(ui.scan_running && !ui.quick && !strcmp(ui.action, "search common"));
    assert(am_expire(&ui, ui.scan_start + 8000) && !ui.scan_running);
}

static void snapshots(void) {
    focus(AM_CAT_SYSTEM, R_STARTUP);
    assert(KEY(OK) == AM_RES_NONE && !ui.dirty && !settings.startup);
    focus(AM_CAT_ANALOG, R_QUICK);
    status.log_scanned = 1;
    am_status_parse("tuned_band=5\ntuned_ch=6\nrecording=1\narmed=1\nscan_mask=8000000000000000000001\n", &status);
    assert(am_scan_found(&status, 0, 0) && am_scan_found(&status, 10, 7));
    assert(!am_scan_found(&status, 10, 0) && !am_scan_found(&status, 0, 7));
    assert(am_adopt_channel(&settings, &status) && settings.band == 5 && settings.channel == 5);
    am_status_parse("tuned_ch=4\n", &status);
    assert(!am_adopt_channel(&settings, &status) && !status.recording && status.armed && status.log_scanned);
    am_status_parse("", &status);
    assert(!am_adopt_channel(&settings, &status));
    settings.channel = 0;
    KEY(OK); assert(ui.chan_ch == 4 && settings.channel == 0);
    KEY(BACK); assert(!ui.dirty);

    focus(AM_CAT_LOGS, R_CLEAN_LOGS);
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    am_toast(&ui, "Other action");
    assert(!ui.confirm_until && KEY(OK) == AM_RES_NONE);
    assert(KEY(OK) == AM_RES_CLEAN_LOGS);
}

static void picture(void) {
    focus(AM_CAT_ANALOG, R_PRESET);
    KEY(OK); KEY(DOWN); KEY(DOWN);
    assert(KEY(OK) == AM_RES_APPLY && settings.picture_preset == N3_SHARP);
    assert(!strcmp(ui.action, "set-preset 2") && !ui.backend_dirty);
    assert(am_row_meta(R_CLICK, &settings, &status).kind == AM_RK_INFO);
    KEY(OK); KEY(UP); KEY(UP); KEY(OK);
    assert(settings.picture_preset == N3_CUSTOM && settings.temporal_filter && settings.hold_lost_lines);
    assert(KEY(RIGHT) == AM_RES_APPLY && settings.picture_preset == N3_AUTO && ui.depth == AM_DEPTH_SUB);
    assert(KEY(LEFT) == AM_RES_APPLY && settings.picture_preset == N3_CUSTOM);
    focus(AM_CAT_ANALOG, R_TEMPORAL);
    assert(KEY(OK) == AM_RES_APPLY && !strcmp(ui.action, "set-tnr 0") && !ui.backend_dirty);
    focus(AM_CAT_ANALOG, R_HOLD);
    assert(KEY(OK) == AM_RES_APPLY && !strcmp(ui.action, "set-nzhide 0") && !ui.backend_dirty);
    focus(AM_CAT_ANALOG, R_BANDWIDTH);
    KEY(OK); KEY(UP); KEY(OK);
    assert(settings.rx_bw == 10 && !strcmp(ui.action, "set-rxbw 10"));
    settings.video_mode = 1;
    assert(KEY(OK) == AM_RES_NONE && ui.depth == AM_DEPTH_SUB);
    focus(AM_CAT_ANALOG, R_ASPECT);
    KEY(OK); KEY(UP); KEY(OK);
    assert(!settings.aspect && settings.scale_native && !ui.backend_dirty);
    assert(!strcmp(ui.action, "set-scale 1\nset-aspect 0"));
    KEY(OK); KEY(UP); KEY(OK);
    assert(settings.aspect && !settings.scale_native && !ui.backend_dirty);
    focus(AM_CAT_ANALOG, R_CLICK);
    KEY(OK); KEY(UP); KEY(OK);
    assert(!strcmp(ui.action, "set-clickmed 5"));
    am_settings_parse("ant_hud=0\nhud_color=4\n", &settings);
    assert(settings.hud_side == G3H_SIDE_OFF && settings.hud_color == 4);
    assert(settings.temporal_filter && settings.hold_lost_lines && settings.rx_bw == 20);
    am_settings_parse("picture_preset=3\nclick_filter=2\nhold_lost_lines=0\ntemporal_filter=0\nrx_bw=10\n", &settings);
    char buf[1536];
    assert(am_settings_format(buf, sizeof buf, &settings) < (int)sizeof buf);
    am_settings_parse(buf, &settings);
    assert(settings.picture_preset == N3_RESCUE && settings.click_filter == 2);
    assert(!settings.temporal_filter && !settings.hold_lost_lines && settings.rx_bw == 10);
    cvbs_cfg_t c = { .cm_t3 = 30, .click_med = n3_click_width(settings.click_filter), .no_tnr = 1 };
    int rescue = 0;
    n3_picture(&c, N3_CUSTOM, 0, &rescue);
    assert(c.click_med == 3 && c.no_tnr && !c.no_nzhide);
    n3_picture(&c, N3_AUTO, 0.004f, &rescue);
    assert(c.click_med == -1 && !c.no_tnr && !c.no_nzhide);
    n3_picture(&c, N3_AUTO, 0.002f, &rescue);
    assert(!c.no_tnr && !c.no_nzhide);
    n3_picture(&c, N3_AUTO, 0.001f, &rescue);
    assert(c.no_tnr && c.no_nzhide);
    n3_picture(&c, N3_RESCUE, 0, &rescue);
    assert(!c.no_tnr && !c.no_nzhide);
    n3_picture(&c, N3_SHARP, 0.1f, &rescue);
    assert(c.no_tnr && c.no_nzhide);
}

int main(void) {
    ms = am_now_ms();
    navigation(0); navigation(1); channels(); confirmations();
    snapshots(); picture();
    focus(AM_CAT_HUD, R_HUD_SIZE);
    assert(KEY(RIGHT) == AM_RES_APPLY && settings.hud_size == G3H_SIZE_LARGE);
    assert(!ui.backend_dirty && !strncmp(ui.action, "set-hud-cfg ", 12));
    assert(KEY(LEFT) == AM_RES_APPLY && settings.hud_size == G3H_SIZE_MEDIUM);
    focus(AM_CAT_AUDIO, R_VOL_SLIDER);
    assert(KEY(LEFT) == AM_RES_APPLY && settings.sound_vol == 90 && ui.preview_vol == 90);
    assert(KEY(RIGHT) == AM_RES_APPLY && settings.sound_vol == 100 && ui.qol_dirty);
    assert(!am_expire(&ui, ui.toast_until - 1) && am_expire(&ui, ui.toast_until) && !ui.toast[0]);

    am_theme_t t;
    am_theme_defaults(&t);
    char text[24];
    status.temp_c = TG_TEMP_CHIP_WARM - 1;
    assert(am_temperature(&status, &t, text, sizeof text) == t.data);
    status.temp_c++;
    assert(am_temperature(&status, &t, text, sizeof text) == t.accent);
    status.temp_c = TG_TEMP_CHIP_HOT;
    assert(am_temperature(&status, &t, text, sizeof text) == 0xFFFF6464u);
    am_status_parse("link=1\n", &status);
    assert(am_temperature(&status, &t, text, sizeof text) == t.quiet && !strcmp(text, "–"));
    return 0;
}
