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
    KEY(OK); KEY(DOWN); // R1 -> L5, as on the quick bar
    assert(ui.chan_band == 5 && ui.chan_ch == 4);
    KEY(LEFT); assert(ui.chan_ch == 4); // no wrap onto an unavailable cell
    status.armed = 1;
    assert(KEY(OK) == AM_RES_NONE && ui.channel_panel && !ui.dirty && ui.toast[0]);
    status.armed = 0;
    KEY(UP); KEY(RIGHT);
    assert(KEY(OK) == AM_RES_APPLY && !ui.channel_panel && settings.band == 4 && settings.channel == 5);

    focus(AM_CAT_ANALOG, R_QUICK);
    settings.band = 0; // A1
    KEY(OK); KEY(DOWN);
    assert(ui.chan_band == 10 && ui.chan_ch == 5); // N3 also tunes X6–8
    KEY(DOWN); KEY(RIGHT); KEY(UP); // H6 -> H7
    assert(ui.chan_band == 9 && ui.chan_ch == 6);
    KEY(UP); assert(!ui.chan_ch); // H8 out of range
    KEY(BACK);
    settings.band = 5;
    settings.channel = 7;
    KEY(OK); KEY(UP); KEY(UP); KEY(UP); KEY(UP);
    assert(ui.chan_band == 9 && ui.chan_ch == 6); // O8 -> H7, not H1
    KEY(BACK);
    focus(AM_CAT_ANALOG, R_QUICK);
    settings.mode = 0;
    KEY(OK); assert(ui.channel_panel && !ui.quick);
    KEY(BACK); assert(!ui.channel_panel && !ui.dirty);
}

static void four_antennas(void) {
    char text[1536];
    focus(AM_CAT_ANALOG, R_ANTENNA);
    assert(!settings.antenna && am_pick_count(R_ANTENNA, 0) == 5);
    KEY(OK); KEY(UP);
    assert(ui.depth == AM_DEPTH_PICK && am_ant_pick_val(ui.pick_idx) == 9);
    am_pick_label(R_ANTENNA, ui.pick_idx, &settings, &status, text, sizeof text, NULL);
    assert(!strcmp(text, "All four (bench)"));
    am_status_parse("die=Sparrow2-Analog-RX\narmed=0\nlink=1\nrecording=0\n", &status);
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.dirty);  /* older receiver */
    am_status_parse("die=Sparrow2-Analog-RX\narmed=0\nlink=1\nrecording=0\nfour_capable=1\n", &status);
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until && !settings.antenna && !ui.action[0]);
    assert(strstr(ui.toast, "Video stops"));
    KEY(DOWN); KEY(UP);
    assert(!ui.confirm_until && KEY(OK) == AM_RES_NONE && ui.confirm_until);
    status.recording = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.dirty);
    status.recording = 0;
    status.temp_c = TG_TEMP_CHIP_HOT;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.dirty);
    status.temp_c = 0;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    assert(KEY(OK) == AM_RES_APPLY && ui.dirty && settings.antenna == 9);
    assert(!strcmp(ui.action, "set-antenna 9") && !ui.backend_dirty);
    assert(am_settings_format(text, sizeof text, &settings) < (int)sizeof text);
    am_settings_parse(text, &settings);
    assert(settings.antenna == 9 && am_pick_current(R_ANTENNA, &settings, &status) == 4);
    settings.mode = 1;
    am_status_parse("die=Sparrow2-Analog-RX\nlink=1\nfour_capable=1\nant_active=FOUR\nfour_fallback=0\nfour_mask=3\n", &status);
    am_row_value(R_ANTENNA, &settings, &status, &ui, text, sizeof text);
    assert(!strcmp(text, "4 requested"));
    am_status_parse("die=Sparrow2-Analog-RX\nlink=1\nfour_capable=1\nant_active=FOUR\nfour_fallback=0\nfour_mask=15\n", &status);
    am_row_value(R_ANTENNA, &settings, &status, &ui, text, sizeof text);
    assert(!strcmp(text, "All four"));
    status.recording = 1;
    KEY(OK); KEY(DOWN);
    assert(KEY(OK) == AM_RES_NONE && settings.antenna == 9 && !ui.action[0] && strstr(ui.toast, "DVR"));
    KEY(BACK);
    status.recording = 0;
    settings.video_mode = 1;
    settings.gain = 5;
    settings.fine_tune = -1;
    assert(am_pick_current(R_VIDEO_MODE, &settings, &status) == 0);
    assert(am_pick_current(R_GAIN, &settings, &status) == 0);
    assert(am_pick_current(R_FINE, &settings, &status) == 4);
    assert(am_apply_pick(R_GAIN, 6, &ui, &settings, 1) == AM_RES_APPLY && !ui.backend_dirty);
    assert(!strcmp(ui.action, "set-gain 6") && settings.video_mode == 1 && settings.fine_tune == -1);
    assert(am_apply_pick(R_FINE, 6, &ui, &settings, 1) == AM_RES_APPLY && !ui.backend_dirty);
    assert(!strcmp(ui.action, "set-finetune 2"));
    assert(am_apply_pick(R_VIDEO_MODE, 1, &ui, &settings, 1) == AM_RES_APPLY && !ui.backend_dirty);
    assert(!strcmp(ui.action, "set-vmode 1"));
    am_status_parse("die=Sparrow2-Analog-RX\nlink=1\nfour_capable=1\nant_active=DUAL2+3\nfour_fallback=1\n", &status);
    am_row_value(R_ANTENNA, &settings, &status, &ui, text, sizeof text);
    assert(status.four_fallback && !strcmp(text, "4 > DUAL2+3"));
    assert(am_pick_current(R_VIDEO_MODE, &settings, &status) == 1);
    assert(am_pick_current(R_GAIN, &settings, &status) == 6);
    assert(am_pick_current(R_FINE, &settings, &status) == 6);
    for (int i = 6; i <= 8; i++) {
        snprintf(text, sizeof text, "antenna=%d\n", i);
        am_settings_parse(text, &settings);
        assert(settings.antenna == 5 && am_pick_current(R_ANTENNA, &settings, &status) == 1);
    }
    am_settings_parse("antenna=9extra\n", &settings);
    assert(settings.antenna == 5);
    g_has_oled_100hz = 1;
    am_settings_parse("antenna=9\n", &settings);
    assert(settings.antenna == 5 && am_pick_count(R_ANTENNA, 0) == 6 && am_ant_pick_val(4) == 3);
    g_has_oled_100hz = 0;
}

static void spectrum_and_start(void) {
    const char *idle = "die=Stock-O4-Digital\narmed=0\nlink=0\nrecording=0\n";
    const char *analog = "die=Sparrow2-Analog-RX\narmed=0\nlink=1\nrecording=0\n";
    focus(AM_CAT_ANALOG, R_AUTO_SEARCH);
    assert(!settings.search_start && KEY(OK) == AM_RES_APPLY && settings.search_start);
    assert(!ui.action[0] && !ui.backend_dirty);
    char conf[1536];
    assert(am_settings_format(conf, sizeof conf, &settings) < (int)sizeof conf);
    am_settings_parse("search_start=10\n", &settings);
    assert(!settings.search_start);

    focus(AM_CAT_HOME, R_MODE);
    am_settings_parse(conf, &settings);
    settings.mode = 0;
    assert(settings.search_start && KEY(OK) == AM_RES_NONE && !ui.confirm_until);
    am_status_parse(idle, &status);
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until && !ui.action[0]);
    status.link = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until);
    status.link = 0;
    assert(KEY(OK) == AM_RES_NONE && KEY(OK) == AM_RES_APPLY_CLOSE);
    assert(!strcmp(ui.action, "find-start common") && !ui.backend_dirty);

    focus(AM_CAT_ANALOG, R_SPECTRUM);
    am_status_parse("die=Sparrow2-Analog-RX\narmed=0\nlink=1\n", &status);
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until);
    am_status_parse(analog, &status);
    status.temp_c = TG_TEMP_CHIP_HOT;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && strstr(ui.toast, "hot"));
    status.temp_c = TG_TEMP_CHIP_WARM;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until && !ui.action[0]);
    status.recording = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && !ui.spectrum);
    status.recording = 0;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    status.armed = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until);
    status.armed = 0;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    ms = ui.confirm_until;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    assert(KEY(OK) == AM_RES_APPLY_CLOSE && ui.spectrum && !ui.scan_running);
    assert(!strcmp(ui.action, "spectrum common") && !ui.backend_dirty);
    am_open_session(&ui, &settings, &status, ODJI_SCAN_BACK, ms);
    assert(!ui.spectrum && !ui.quick && !ui.channel_panel && ui.cat == AM_CAT_ANALOG);
}

static void shortcuts(void) {
    focus(AM_CAT_ANALOG, R_QUICK);
    am_open_session(&ui, &settings, &status, TG_KEY_LEFT_CODE, ms);
    assert(ui.cat == AM_CAT_HOME && ui.depth == AM_DEPTH_RAIL && !ui.quick);
    assert(!am_accept_key(&ui, TG_KEY_LEFT_CODE, 2)); // held opener
    assert(!am_accept_key(&ui, TG_KEY_UP_CODE, 2));
    assert(am_accept_key(&ui, TG_KEY_UP_CODE, 1)); // no fixed cooldown on first navigation
    assert(am_accept_key(&ui, TG_KEY_UP_CODE, 2));
    assert(!am_accept_key(&ui, TG_KEY_UP_CODE, 0));
    assert(!am_accept_key(&ui, TG_KEY_UP_CODE, 2));
    assert(!am_accept_key(&ui, TG_KEY_OK_CODE, 2));
    assert(KEY(BACK) == AM_RES_CLOSE);
    am_open_session(&ui, &settings, &status, TG_KEY_OK_CODE, ms);
    assert(ui.cat == AM_CAT_ANALOG && ui.depth == AM_DEPTH_SUB && !ui.quick);
    KEY(OK);
    assert(ui.quick && !ui.direct && KEY(BACK) == AM_RES_NONE && !ui.quick);

    am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
    assert(ui.direct && ui.quick && ui.quick_tile == Q_BAND);
    KEY(RIGHT); KEY(UP);
    assert(KEY(OK) == AM_RES_APPLY && settings.channel == 1 && ui.quick);
    KEY(UP);
    assert(KEY(BACK) == AM_RES_CLOSE && settings.channel == 1);
    am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
    KEY(UP);
    ms = ui.quick_until - 1;
    assert(KEY(OK) == AM_RES_CLOSE && settings.band == 4 && !ui.quick);

    focus(AM_CAT_ANALOG, R_QUICK);
    am_open_session(&ui, &settings, &status, TG_KEY_BACK_CODE, ms);
    assert(ui.direct && ui.quick_tile == Q_EXIT && !ui.confirm_until);
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until && settings.mode);
    assert(KEY(BACK) == AM_RES_CLOSE && !ui.confirm_until && settings.mode && !ui.dirty);
    am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
    KEY(LEFT); KEY(OK);
    assert(KEY(OK) == AM_RES_APPLY && ui.channel_panel && ui.scan_running && !ui.quick);
    assert(KEY(OK) == AM_RES_NONE && !ui.backend_dirty);
    am_open_session(&ui, &settings, &status, 0, ms); // card closed, first picture is live
    assert(ui.channel_panel && ui.direct && !ui.quick && !ui.scan_running);
    status.tuned_band = 5;
    status.tuned_ch = 6;
    assert(am_scan_result(&ui, &settings, &status) && !ui.scan_running);
    assert(ui.chan_band == 5 && ui.chan_ch == 5 && settings.channel == 5);
    KEY(RIGHT);
    status.tuned_ch = 8;
    assert(am_scan_result(&ui, &settings, &status) && settings.channel == 7);
    assert(ui.chan_ch == 6); // a manual selection remains pending
    assert(KEY(BACK) == AM_RES_CLOSE && settings.mode);
    settings.mode = 0;
    am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
    assert(!ui.quick && ui.cat == AM_CAT_HOME && ui.depth == AM_DEPTH_RAIL);
}

static void hdzero(void) {
    const int openers[] = {TG_KEY_BACK_CODE, TG_KEY_UP_CODE, TG_KEY_LEFT_CODE, TG_KEY_OK_CODE};
    for (int live = 0; live <= 1; live++) {
        focus(AM_CAT_ANALOG, R_QUICK);
        settings.mode = live; // Searching has no video surface yet.
        const char *l4 = "hdz_continuous=1\ndie=Sparrow2-HDZero-RX\nhdz_mhz=5473\n";
        am_status_parse(l4, &status);
        am_settings_t saved = settings;
        for (size_t i = 0; i < sizeof openers / sizeof *openers; ++i) {
            am_open_session(&ui, &settings, &status, openers[i], ms);
            assert(ui.hdzero && ui.quick && ui.direct && ui.quick_tile == (i ? Q_BAND : Q_EXIT));
            assert(ui.chan_band == 6 && ui.chan_ch == 3 && KEY(BACK) == AM_RES_CLOSE);
        }

        // Every channel of HDZero, and no other: L4 to L8, and up to E1, F1.
        am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
        assert(KEY(OK) == AM_RES_NONE && !ui.action[0]); // It is on that channel.
        KEY(RIGHT); KEY(DOWN); assert(ui.chan_band == 6 && ui.chan_ch == 7);
        KEY(UP); KEY(LEFT); KEY(UP); assert(ui.chan_band == 2 && ui.chan_ch == 0);
        KEY(UP); assert(ui.chan_band == 3 && ui.chan_ch == 0);
        KEY(RIGHT); KEY(DOWN); assert(ui.chan_ch == 3); // F4, not F8
        assert(am_pending(&ui, &settings, &status) && KEY(OK) == AM_RES_HDZERO);
        assert(!strcmp(ui.action, "hdzero-channel 5800") && ui.quick && !am_pending(&ui, &settings, &status));
        assert(KEY(OK) == AM_RES_NONE && !ui.action[0]);
        KEY(UP); status.armed = 1;
        assert(KEY(OK) == AM_RES_NONE && !ui.action[0] && strstr(ui.toast, "armed"));
        status.armed = 0;

        // Search asks first and runs once.
        KEY(LEFT); KEY(LEFT);
        assert(ui.quick_tile == Q_SEARCH && KEY(OK) == AM_RES_NONE && strstr(ui.toast, "Search"));
        assert(KEY(OK) == AM_RES_HDZERO && !strcmp(ui.action, "hdzero-search") && status.hdz_search);
        assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until && ui.quick && !ui.scan_running && !ui.channel_panel);
        am_hdzero_select(&ui, 0); // from a receiver that names no channel
        assert(ui.chan_band == 3 && ui.chan_ch == 0);
        am_hdzero_select(&ui, 5621);
        assert(ui.chan_band == 6 && ui.chan_ch == 7);
        KEY(LEFT);
        assert(ui.quick_tile == Q_EXIT && KEY(OK) == AM_RES_NONE && strstr(ui.toast, "exit HDZero"));
        am_status_parse(l4, &status);
        am_open_session(&ui, &settings, &status, TG_KEY_BACK_CODE, ms);
        assert(KEY(OK) == AM_RES_NONE);
        ms = ui.confirm_until;
        assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
        status.armed = 1;
        assert(KEY(OK) == AM_RES_NONE && !ui.confirm_until);
        status.armed = 0;
        assert(KEY(OK) == AM_RES_NONE && KEY(OK) == AM_RES_EXIT_HDZERO);
        assert(!ui.dirty && !ui.backend_dirty && !ui.action[0] && !memcmp(&settings, &saved, sizeof saved));

        am_open_session(&ui, &settings, &status, TG_KEY_BACK_CODE, ms);
        assert(KEY(OK) == AM_RES_NONE);
        am_status_parse("hdz_continuous=1\ndie=Sparrow2-Analog-RX\n", &status);
        assert(KEY(OK) == AM_RES_CLOSE); // Web stopped HDZero while the dialog was open.
        am_open_session(&ui, &settings, &status, TG_KEY_UP_CODE, ms);
        assert(!ui.hdzero && ui.quick == live);
    }
}

static void hdzero_start(void) {
    const char *idle = "die=Stock-O4-Digital\nhdz_standalone=1\nlink=0\narmed=0\nrecording=0\n";
    const char *blocked[] = {
        "die=Stock-O4-Digital\nhdz_continuous=1\nlink=0\narmed=0\nrecording=0\n",
        "die=Stock-O4-Digital\nhdz_standalone=10\nlink=0\narmed=0\nrecording=0\n",
        "die=Stock-O4-Digital\nhdz_standalone=1\nlink=0\narmed=0\n",
        "die=Stock-O4-Digital\nhdz_standalone=1\nlink=0\narmed=0\nrecording=1\n",
        "die=Stock-O4-Digital\nhdz_standalone=1\nlink=1\narmed=0\nrecording=0\n",
        "die=Stock-O4-Digital\nhdz_standalone=1\nlink=0\narmed=1\nrecording=0\n",
        "die=Sparrow2-Analog-RX\nhdz_standalone=1\nlink=0\narmed=0\nrecording=0\n",
        ""
    };
    focus(AM_CAT_ANALOG, R_QUICK);
    am_status_parse(idle, &status);
    assert(!am_can_start_hdzero(&settings, &status)); // Analog still owns the screen.
    settings.mode = 0;
    am_settings_t saved = settings;
    int n;
    for (size_t i = 0; i < sizeof blocked / sizeof *blocked; ++i) {
        am_status_parse(blocked[i], &status);
        const int *rows = am_visible_rows(AM_CAT_MODS, &settings, &status, &n);
        assert(rows[n-1] == R_SCREENCAST);
    }
    am_status_parse(idle, &status);
    am_open_session(&ui, &settings, &status, TG_KEY_LEFT_CODE, ms);
    KEY(DOWN); KEY(OK); KEY(UP); // Mods, then wrap to the final row.
    const int *rows = am_visible_rows(AM_CAT_MODS, &settings, &status, &n);
    assert(ui.cat == AM_CAT_MODS && ui.sub_row[ui.cat] == n-1 && rows[n-1] == R_START_HDZERO);
    int inward = settings.menu_side ? TG_KEY_LEFT_CODE : TG_KEY_RIGHT_CODE;
    assert(press(inward) == AM_RES_NONE && !ui.confirm_until);
    assert(KEY(OK) == AM_RES_NONE && strstr(ui.toast, "Bench") && strstr(ui.toast, "Disarmed"));
    assert(!am_accept_key(&ui, TG_KEY_OK_CODE, 2));
    assert(press(inward) == AM_RES_NONE && !ui.confirm_until);
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    ms = ui.confirm_until;
    assert(KEY(OK) == AM_RES_NONE && ui.confirm_until);
    status.recording = 1;
    assert(KEY(OK) == AM_RES_CLOSE);
    am_status_parse(idle, &status);
    am_open_session(&ui, &settings, &status, TG_KEY_LEFT_CODE, ms);
    KEY(DOWN); KEY(OK);
    assert(KEY(OK) == AM_RES_NONE && KEY(OK) == AM_RES_START_HDZERO);
    assert(!ui.action[0] && !ui.dirty && !ui.backend_dirty && !memcmp(&settings, &saved, sizeof saved));
}

static void avatar_start(void) {
    const char *idle = "die=Stock-O4-Digital\navatar_available=1\nlink=0\narmed=0\nrecording=0\n";
    const char *blocked[] = {
        "die=Stock-O4-Digital\navatar_available=10\nlink=0\narmed=0\nrecording=0\n",
        "die=Stock-O4-Digital\navatar_available=1\nlink=0\narmed=0\n",
        "die=Stock-O4-Digital\navatar_available=1\nlink=1\narmed=0\nrecording=0\n",
        "die=Stock-O4-Digital\navatar_available=1\nlink=0\narmed=1\nrecording=0\n",
        "die=Stock-O4-Digital\navatar_available=1\nlink=0\narmed=0\nrecording=1\n",
        "die=Sparrow2-Analog-RX\navatar_available=1\nlink=0\narmed=0\nrecording=0\n",
        "die=Sparrow2-HDZero-RX\navatar_available=1\nlink=0\narmed=0\nrecording=0\n",
        ""
    };
    focus(AM_CAT_MODS, R_START_AVATAR);
    am_status_parse(idle, &status);
    assert(!am_can_start_avatar(&settings, &status));
    settings.mode = 0;
    status.dji_recording = 1;
    assert(!am_can_start_avatar(&settings, &status));
    int n;
    for (size_t i = 0; i < sizeof blocked / sizeof *blocked; ++i) {
        am_status_parse(blocked[i], &status);
        const int *rows = am_visible_rows(AM_CAT_MODS, &settings, &status, &n);
        assert(rows[n-1] == R_SCREENCAST && KEY(OK) == AM_RES_CLOSE);
    }
    for (int hdzero = 0; hdzero <= 1; hdzero++) {
        char text[160];
        snprintf(text, sizeof text, "%shdz_standalone=%d\n", idle, hdzero);
        am_status_parse(text, &status);
        const int *rows = am_visible_rows(AM_CAT_MODS, &settings, &status, &n);
        assert(rows[n-1] == R_START_AVATAR && rows[n-2] == (hdzero ? R_START_HDZERO : R_SCREENCAST));
        assert(!strcmp(am_row_meta(rows[n-1], &settings, &status).label, "Open Avatar"));
        ui.sub_row[ui.cat] = n-1;
        assert(press(settings.menu_side ? TG_KEY_LEFT_CODE : TG_KEY_RIGHT_CODE) == AM_RES_NONE);
        assert(KEY(OK) == AM_RES_START_AVATAR && !ui.confirm_until && !ui.dirty && !ui.backend_dirty);
    }
    am_status_parse("die=Sparrow2-Avatar\navatar_available=1\n", &status);
    assert(KEY(OK) == AM_RES_CLOSE);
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

static void music_entries(void) {
    focus(AM_CAT_MODS, R_MUSIC_PLAYER);
    assert(KEY(OK) == AM_RES_MUSIC && !strcmp(ui.action, "show"));
    focus(AM_CAT_MODS, R_MUSIC_SONGS);
    assert(KEY(OK) == AM_RES_MUSIC && !strcmp(ui.action, "songs"));
    focus(AM_CAT_MODS, R_MUSIC_FILMS);
    assert(KEY(OK) == AM_RES_MUSIC && !strcmp(ui.action, "films"));
    assert(am_row_meta(R_MUSIC_PLAYER, &settings, &status).kind == AM_RK_ACTION);
    assert(!strcmp(am_row_meta(R_MUSIC_PLAYER, &settings, &status).label, "Music"));
    assert(!strcmp(am_row_meta(R_MUSIC_SONGS, &settings, &status).label, "Songs"));
    assert(!strcmp(am_row_meta(R_MUSIC_FILMS, &settings, &status).label, "Movies"));
}

static void screencast_entry(void) {
    g_cast_on = 0;
    focus(AM_CAT_MODS, R_SCREENCAST);
    am_row_meta_t m = am_row_meta(R_SCREENCAST, &settings, &status);
    assert(m.kind == AM_RK_TOGGLE && !strcmp(m.label, "Screen Cast"));
    assert(KEY(OK) == AM_RES_SCREENCAST && g_cast_on && !strcmp(ui.action, "start"));
    assert(strstr(ui.toast, "ON"));
    assert(g_cast_on && am_row_toggle_state(R_SCREENCAST, &settings));
    assert(KEY(OK) == AM_RES_SCREENCAST && !g_cast_on && !strcmp(ui.action, "stop"));
    assert(strstr(ui.toast, "OFF"));
    assert(!g_cast_on && !am_row_toggle_state(R_SCREENCAST, &settings));
    focus(AM_CAT_MODS, R_SCREENCAST);
    assert(KEY(RIGHT) == AM_RES_SCREENCAST && g_cast_on && !strcmp(ui.action, "start"));
    g_cast_on = 0;
}

static void backgrounds(void) {
    am_settings_t s;
    am_settings_defaults(&s);
    assert(!strcmp(s.home_bg, "bromo.jpg") && !strcmp(s.idle_bg, "stock") && s.bg_rev == 2);
    am_settings_parse("home_bg=stock\nidle_bg=stock\nbg_rev=1\n", &s);
    assert(!strcmp(s.home_bg, "bromo.jpg") && !strcmp(s.idle_bg, "stock") && s.bg_rev == 2);
    am_settings_parse("home_bg=stock\nidle_bg=stock\nbg_rev=2\n", &s);
    assert(!strcmp(s.home_bg, "stock") && !strcmp(s.idle_bg, "stock"));
    am_settings_parse("home_bg=aurora.jpg\nidle_bg=stars.jpg\nbg_rev=2\n", &s);
    assert(!strcmp(s.home_bg, "aurora.jpg") && !strcmp(s.idle_bg, "stars.jpg"));
    char b[64];
    am_bg_label("bromo.jpg", b, sizeof b); assert(!strcmp(b, "BROMO"));
    am_bg_label("stock", b, sizeof b); assert(!strcmp(b, "STOCK DJI"));
    am_bg_label("my_photo.jpg", b, sizeof b); assert(!strcmp(b, "my_photo.jpg"));
    char rows[4][64] = { "stars.jpg", "custom.jpg", "contours.jpg", "bromo.jpg" };
    qsort(rows, 4, sizeof rows[0], am_bg_cmp);
    assert(!strcmp(rows[0], "bromo.jpg") && !strcmp(rows[1], "stars.jpg") &&
           !strcmp(rows[2], "contours.jpg") && !strcmp(rows[3], "custom.jpg"));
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
    assert(am_accept_key(&ui, TG_KEY_RIGHT_CODE, 1));
    assert(KEY(RIGHT) == AM_RES_APPLY && !strcmp(ui.action, "set-nzhide 0") && !ui.backend_dirty);
    assert(!am_accept_key(&ui, TG_KEY_RIGHT_CODE, 2));
    assert(KEY(LEFT) == AM_RES_APPLY && !strcmp(ui.action, "set-nzhide 1"));
    assert(KEY(OK) == AM_RES_APPLY && !strcmp(ui.action, "set-nzhide 0"));
    focus(AM_CAT_ANALOG, R_BAND);
    KEY(RIGHT);
    assert(ui.depth == AM_DEPTH_PICK && ui.pick_idx == 5 && settings.band == 4 && !ui.dirty);
    KEY(BACK);
    assert(ui.depth == AM_DEPTH_SUB && !ui.backend_dirty && settings.band == 4);
    KEY(RIGHT);
    status.armed = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.backend_dirty && settings.band == 4);
    status.armed = 0;
    KEY(RIGHT);
    assert(KEY(OK) == AM_RES_APPLY && settings.band == 5 && settings.channel == 4);
    focus(AM_CAT_ANALOG, R_CHANNEL);
    settings.band = 5;
    settings.channel = 4;
    KEY(LEFT);
    assert(ui.depth == AM_DEPTH_PICK && ui.pick_idx == 7 && !ui.dirty);
    assert(KEY(OK) == AM_RES_APPLY && settings.channel == 7);
    focus(AM_CAT_ANALOG, R_BANDWIDTH);
    KEY(OK); KEY(UP); KEY(OK);
    assert(settings.rx_bw == 10 && !strcmp(ui.action, "set-rxbw 10"));
    char value[32];
    settings.mode = 1;
    settings.rx_bw = 20;
    am_status_parse("rx_mhz=10\n", &status);
    am_row_value(R_BANDWIDTH, &settings, &status, &ui, value, sizeof value);
    assert(!strcmp(value, "20 > 10 MHz"));
    am_status_parse("rx_mhz=20\n", &status);
    am_row_value(R_BANDWIDTH, &settings, &status, &ui, value, sizeof value);
    assert(!strcmp(value, "20 MHz"));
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

/* One recorder at a time: DJI's, started from its own bar, first has to be stopped there. */
static void recorders(void) {
    focus(AM_CAT_ANALOG, R_DVR_REC);
    status.dji_recording = 1;
    assert(KEY(OK) == AM_RES_NONE && !ui.action[0] && strstr(ui.toast, "DJI"));
    status.dji_recording = 0;
    assert(KEY(OK) == AM_RES_APPLY_CLOSE && !strcmp(ui.action, "record-toggle"));
    focus(AM_CAT_ANALOG, R_DVR_REC);
    status.dji_recording = status.recording = 1;       /* ours can always be stopped */
    assert(KEY(OK) == AM_RES_APPLY_CLOSE && !strcmp(ui.action, "record-toggle"));
}

int main(void) {
    ms = am_now_ms();
    recorders();
    navigation(0); navigation(1); channels(); four_antennas(); spectrum_and_start(); shortcuts(); hdzero(); hdzero_start(); avatar_start(); music_entries();
    screencast_entry(); backgrounds(); confirmations(); snapshots(); picture();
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
