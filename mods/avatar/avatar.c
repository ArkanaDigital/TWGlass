/*
 * avatar.c — the Walksnail Avatar page: what the menu opens. Start (the session takes the radio: avatar_session, in
 * place of this program once the page closes), Stop, and the session's log. The state comes from the session's Home
 * status; the settings (log on screen, antennas, session length) are on the mod's settings page.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tg_contract.h"
#include "tg_avatar_contract.h"
#include "tg_status.h"
#include "tg_ui.h"

#define STOP_WAIT_S 60

static char g_run[256], g_status[320], g_lock[320], g_leave[320], g_log[320];

static int lock_held(const char *path) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const int held = flock(fd, LOCK_SH | LOCK_NB) != 0;
    close(fd);
    return held;
}

/* 1 while a session runs. The status is kept between looks: tg_status_load() leaves it as it is when the file has not changed (a
 * cleared one read as alive, so Start asked for a stop, 2026-12-28) */
static int running(tg_status *s) {
    static struct stat last;
    static tg_status kept;
    if (tg_status_load(g_status, &last, &kept) < 0) memset(&kept, 0, sizeof kept);
    *s = kept;
    return lock_held(g_lock);
}

/* The log's last lines, for the detail view */
static void log_tail(char *out, size_t cap) {
    FILE *f = fopen(g_log, "re");
    out[0] = 0;
    if (!f) { snprintf(out, cap, "No log yet: start a session."); return; }
    static char buf[16384];
    fseek(f, 0, SEEK_END);
    const long n = ftell(f), take = n > (long)sizeof buf - 1 ? (long)sizeof buf - 1 : n;
    fseek(f, n - take, SEEK_SET);
    const size_t got = fread(buf, 1, (size_t)take, f);
    fclose(f);
    buf[got] = 0;
    const char *s = buf;
    if (take < n && (s = strchr(buf, '\n'))) s++;
    if (!s) s = buf;
    /* the newest at the end; keep what fits */
    const size_t len = strlen(s);
    snprintf(out, cap, "%s", len >= cap ? s + len - (cap - 1) : s);
}

static int stop_session(tg_ui *ui) {
    tg_status s;
    if (running(&s) != 1) return 0;
    FILE *f = fopen(g_leave, "we");
    if (!f) return -1;
    fputs("1\n", f);
    fclose(f);
    tg_ui_message(ui, "Stopping Open Avatar", "The radio goes back to DJI's firmware");
    tg_ui_present(ui);
    for (int i = 0; i < STOP_WAIT_S * 10; i++) {
        if (running(&s) != 1) return 0;
        if (tg_ui_key(ui, 100) == TG_UI_EXIT) return -1;
    }
    return -1;
}

enum { DO_NOTHING, DO_START };

static int page(tg_ui *ui) {
    int sel = 1;
    char note[96] = "";
    for (;;) {
        tg_status s;
        memset(&s, 0, sizeof s);
        const int r = running(&s);
        tg_ui_item it[8];
        int n = 0;
        memset(it, 0, sizeof it);
        it[n++] = (tg_ui_item){ .label = "Session", .kind = TG_ITEM_HEADER };
        const int i_start = n;
        it[n++] = (tg_ui_item){ .label = r == 1 ? "Stop" : "Start", .kind = TG_ITEM_ACTION,
                                .detail = r == 1 ? "DJI's radio firmware comes back" : "Bench only. Stops O4 and transmits on 5.8 GHz",
                                .danger = r == 1 };
        const int i_log = n;
        it[n++] = (tg_ui_item){ .label = "Session log", .kind = TG_ITEM_ACTION, .detail = "The last lines of avatar.log" };
        it[n++] = (tg_ui_item){ .label = "Settings: Mods, Open Avatar, Settings", .kind = TG_ITEM_NOTE };
        it[n++] = (tg_ui_item){ .label = "Plug the VTX in once the state says Beacon", .kind = TG_ITEM_NOTE };
        const uint32_t dot = r == 1 ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY;
        const tg_ui_tab tab = { .label = "Open Avatar", .icon = TG_ICON_PICTURE, .dot = r == 1 ? TG_UI_DOT_GREEN : 0 };
        const tg_ui_line live[2] = { { .label = "Mode", .value = r == 1 ? "Avatar" : "O4", .dot = dot },
                                     { .label = "State", .value = r == 1 && s.value[0] ? s.value : "Off", .dot = dot } };
        const tg_ui_screen sc = { .tabs = &tab, .ntabs = 1, .focus = 1,
                                  .head = { .title = "Open Avatar", .status = r == 1 ? s.detail : NULL, .note = note[0] ? note : NULL },
                                  .live = live, .nlive = 2, .items = it, .n = n, .sel = sel, .hint = "BACK  close" };
        tg_ui_pane(ui, &sc);
        tg_ui_present(ui);
        const int k = tg_ui_key(ui, 1000);
        if (k == TG_UI_BACK || k == TG_UI_EXIT) return DO_NOTHING;
        if (k == TG_UI_UP) sel = tg_ui_move(it, n, sel, -1);
        if (k == TG_UI_DOWN) sel = tg_ui_move(it, n, sel, 1);
        if (k != TG_UI_OK) continue;
        note[0] = 0;
        if (sel == i_start) {
            if (r == 1) { if (stop_session(ui) != 0) snprintf(note, sizeof note, "Did not stop"); continue; }
            return DO_START;
        }
        if (sel == i_log) {
            static char text[12000];
            log_tail(text, sizeof text);
            if (tg_ui_detail(ui, "Open Avatar session log", text, 0) < 0) return DO_NOTHING;
        }
    }
}

int main(int argc, char **argv) {
    const char *run = getenv("TG_RUN_DIR");
    snprintf(g_run, sizeof g_run, "%s", run && *run ? run : TG_PATH_RUN "/avatar");
    snprintf(g_status, sizeof g_status, "%s/" TG_HOME_STATUS, g_run);
    snprintf(g_leave, sizeof g_leave, "%s/" TG_FPVOS_LEAVE_FILE, g_run);
    snprintf(g_log, sizeof g_log, "%s/" TG_FPVOS_LOG_FILE, g_run);
    snprintf(g_lock, sizeof g_lock, "%s/" TG_AVATAR_SESSION_LOCK, g_run);
    if (argc > 1 && !strcmp(argv[1], "--start")) {   /* the AVATAR row in Select Aircraft: at once, no page */
        if (lock_held(g_lock)) return 0;
    } else {
        tg_ui *ui = tg_ui_open_popup("avatar");
        if (!ui) return 1;
        tg_ui_key_sounds(ui);
        const int what = page(ui);
        tg_ui_close(ui);
        if (what != DO_START) return 0;
    }
    execl(TG_PATH_CURRENT TG_AVATAR_SESSION, "avatar_session", (char *)NULL);
    return 127;
}
