/*
 * avatar.c — Open Avatar receiver page. Select Aircraft starts the same session directly.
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

/* Skip the first partial line when a session log exceeds the detail view. */
static void log_tail(char *out, size_t cap) {
    const int fd = tg_status_open(g_log);
    if (fd < 0) { snprintf(out, cap, "Start a session to see its log."); return; }
    const off_t n = lseek(fd, 0, SEEK_END);
    const off_t start = n >= (off_t)cap ? n - (off_t)cap + 1 : 0;
    const ssize_t got = pread(fd, out, cap - 1, start);
    close(fd);
    if (got <= 0) { snprintf(out, cap, "No session events yet."); return; }
    out[got] = 0;
    char *next = start ? strchr(out, '\n') : NULL;
    if (next && next[1]) memmove(out, next + 1, strlen(next + 1) + 1);
}

static int stop_session(tg_ui *ui) {
    if (!lock_held(g_lock)) return 0;
    FILE *f = fopen(g_leave, "we");
    if (!f) return -1;
    fputs("1\n", f);
    fclose(f);
    tg_ui_message(ui, "Stopping Open Avatar", "Restoring DJI O4");
    tg_ui_present(ui);
    for (int i = 0; i < STOP_WAIT_S * 10; i++) {
        if (!lock_held(g_lock)) return 0;
        if (tg_ui_key(ui, 100) == TG_UI_EXIT) return -1;
    }
    return -1;
}

enum { DO_NOTHING, DO_START };

static int page(tg_ui *ui) {
    static const uint32_t dots[] = { TG_UI_DOT_GREY, TG_UI_DOT_GREEN, TG_UI_DOT_AMBER, TG_UI_DOT_RED, TG_UI_DOT_BLUE };
    int sel = 0, failed = 0;
    struct stat last = {0};
    tg_status s = {0};
    for (;;) {
        const int active = lock_held(g_lock);
        const int live = active && tg_status_load(g_status, &last, &s) >= 0 && tg_status_writer_alive(&s) && s.value[0];
        const uint32_t dot = live ? dots[s.tone] : active ? TG_UI_DOT_AMBER : TG_UI_DOT_GREY;
        const char *state = live ? (s.shortv[0] ? s.shortv : s.value) : active ? "Starting" : "Off";
        if (!active) failed = 0;
        const tg_ui_tab tab = { .label = "Open Avatar", .icon = TG_ICON_PICTURE, .dot = active ? dot : 0 };
        const tg_ui_line lines[] = {
            { .label = "Band", .value = "5.8 GHz", .dot = TG_UI_DOT_GREY },
            { .label = "State", .value = state, .dot = dot },
        };
        const tg_ui_item items[] = {
            { .kind = TG_ITEM_ACTION, .label = active ? "Stop" : "Start", .danger = active,
              .detail = active ? "Return the radio to DJI O4" : "Bench only. Stops O4 and transmits on 5.8 GHz" },
            { .kind = TG_ITEM_SUBMENU, .label = "Session log" },
            { .kind = TG_ITEM_HEADER, .label = "BINDING" },
            { .kind = TG_ITEM_NOTE, .label = "Power only the VTX you want to bind." },
            { .kind = TG_ITEM_NOTE, .label = "Press OK in the viewer and choose Bind VTX." },
        };
        tg_ui_screen sc = { .tabs = &tab, .ntabs = 1, .focus = 1,
            .head = { .title = "Open Avatar", .status = failed ? NULL : live ? s.value : "Walksnail",
                      .note = failed ? "Could not stop" : NULL, .note_failed = failed },
            .live = lines, .nlive = 2, .items = items, .n = sizeof items / sizeof items[0], .sel = sel, .hint = "BACK  close" };
        tg_ui_pane(ui, &sc);
        tg_ui_present(ui);
        int k;
        for (;;) {
            k = tg_ui_key(ui, 1000);
            if (k == TG_UI_NONE && !active && !lock_held(g_lock)) continue;
            if (k != TG_UI_UP && k != TG_UI_DOWN) break;
            sel = tg_ui_move(items, sc.n, sel, k == TG_UI_UP ? -1 : 1);
            const int prev = sc.sel;
            sc.sel = sel;
            tg_ui_reselect(ui, &sc, prev);
            tg_ui_present(ui);
        }
        if (k == TG_UI_BACK || k == TG_UI_EXIT) return DO_NOTHING;
        if (k != TG_UI_OK) continue;
        if (!sel) {
            if (!active) return DO_START;
            failed = stop_session(ui) != 0;
        } else {
            static char text[12000];
            log_tail(text, sizeof text);
            if (tg_ui_detail(ui, "Session log", text, 0) < 0) return DO_NOTHING;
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
    if (argc > 1 && !strcmp(argv[1], "--start")) {   /* OPEN AVATAR in Select Aircraft skips this page. */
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
