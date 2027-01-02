/* TWGlass controls for Open Avatar. SPDX-License-Identifier: AGPL-3.0-or-later */
#include "avatar_menu.h"
#include "tg_avatar_contract.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GOLD 0xffefc381u
#define WHITE  0xfff6f3ecu
#define SOFT   0xffb0bac9u
#define OFF    0xff8091a7u
#define GREEN TG_UI_DOT_GREEN
#define AMBER TG_UI_DOT_AMBER
#define RED TG_UI_DOT_RED

enum { K_PAGE, K_SET, K_CFG, K_CH, K_SCAN, K_BIND, K_RESET, K_MODE, K_REC, K_CARD, K_EXIT };
enum { ASK_NONE, ASK_CHANNEL, ASK_SCAN, ASK_BIND, ASK_RESET, ASK_FCC, ASK_EXIT };
typedef struct { const char *name; int kind, arg; } cell;

#include "avatar_controls.inc"

enum { RECEIVER, CAMERA, DISPLAY, RECORD, DEVICE, TABS, GRID = TABS, BIND, LOGS, INFO, HELP };
static const tg_ui_tab tabs[TABS] = {
    { .label = "Receiver", .icon = TG_ICON_SIGNAL },
    { .label = "Camera", .icon = TG_ICON_PICTURE },
    { .label = "Display", .icon = TG_ICON_DISPLAY },
    { .label = "Recording", .icon = TG_ICON_CAST },
    { .label = "Device", .icon = TG_ICON_SETTINGS },
};
#define ROWS 16
static const cell pages[TABS][ROWS] = {
    [RECEIVER] = {
        {"Bind VTX", K_BIND, 0}, {"Channel", K_PAGE, GRID}, {"Search channels", K_SCAN, 0},
        {"Automatic channel", K_CFG, C_AUTO}, {"Video rate", K_CFG, C_QUALITY},
        {"Transmit power", K_SET, AVS_POWER}, {"Standby mode", K_SET, AVS_STANDBY},
        {"Antennas", K_CFG, C_ANTENNAS},
#ifndef TG_AVATAR_N3
        {"FCC mode", K_CFG, C_FCC},
#endif
        {"Exit Avatar", K_EXIT, 0}
    },
    [CAMERA] = {
        {"Resolution", K_SET, AVS_SIZE}, {"Frame rate", K_SET, AVS_FPS},
        {"ISO mode", K_SET, AVS_ISOMODE}, {"ISO", K_SET, AVS_ISO}, {"Shutter", K_SET, AVS_SHUTTER},
        {"White balance", K_SET, AVS_WB}, {"Exposure", K_SET, AVS_EV}, {"Scene", K_SET, AVS_SCENE},
        {"Saturation", K_SET, AVS_SAT}, {"Sharpness", K_SET, AVS_SHARP}, {"Rotate", K_SET, AVS_ROTATE},
        {"Aspect ratio", K_SET, AVS_RATIO}, {"3D noise reduction", K_SET, AVS_DNR3},
        {"2D noise reduction", K_SET, AVS_DNR2}, {"Anti-flicker", K_SET, AVS_FLICKER}
    },
    [DISPLAY] = {
        {"Reception HUD", K_CFG, C_FEED},
#ifndef TG_AVATAR_N3
        {"Betaflight OSD", K_CFG, C_OSD},
#endif
        {"VTX battery warning", K_CFG, C_LOWBAT}, {"Weak signal warning", K_CFG, C_WEAK},
        {"Distance", K_CFG, C_RANGING}, {"Debug line", K_CFG, C_DEBUG},
#ifndef TG_AVATAR_N3
        {"Overlay logs", K_CFG, C_OVERLAY},
#endif
    },
    [RECORD] = {
#ifdef TG_AVATAR_N3
        {"Record on VTX", K_REC, 0},
#else
        {"Record", K_REC, 0}, {"Recording device", K_CFG, C_RECDEV}, {"Takeoff recording", K_CFG, C_TAKEOFF},
#endif
        {"VTX model", K_SET, AVS_TYPE}, {"VTX resolution", K_SET, AVS_RECSIZE}, {"Loop recording", K_SET, AVS_LOOP},
        {"Clip length", K_SET, AVS_RECTIME}, {"Stabilization", K_SET, AVS_EIS},
        {"Saturation", K_SET, AVS_RSAT}, {"Sharpness", K_SET, AVS_RSHARP}, {"VTX storage", K_CARD, 0}
    },
    [DEVICE] = {
        {"Device info", K_PAGE, INFO}, {"Session log", K_PAGE, LOGS}, {"Controls", K_PAGE, HELP},
        {"Reset settings", K_RESET, 0}
    }
};

#define TILES 8
static const cell TILE[TILES] = {
    {"Exit Avatar", K_EXIT, 0}, {"Search", K_SCAN, 0}, {"Channel", K_CH, 0}, {"Mode", K_MODE, 0},
    {"ISO", K_SET, AVS_ISO}, {"Shutter", K_SET, AVS_SHUTTER}, {"White balance", K_SET, AVS_WB}, {"Record", K_REC, 0}
};

static int count(int p) {
    int n = 0;
    while (n < ROWS && pages[p][n].name) n++;
    return n;
}

static const cell *chosen(const av_menu *m) {
    if (m->quick) return &TILE[m->tile];
    return m->page < TABS && m->row >= 0 ? &pages[m->page][m->row] : NULL;
}

static int trying(const av_menu *m, int s) {
    const cell *k = chosen(m);
    return m->edit && tried_cell(k) && k->arg == s;
}

void av_init(av_menu *m) { memset(m, 0, sizeof *m); }

void av_open(av_menu *m, int quick) {
    m->quick = quick;
    m->tile = 2;
    m->page = RECEIVER;
    m->row = m->edit = m->ask = m->scroll = 0;
    m->bind_ran = m->bound_at = 0;
    if (!m->sent_id && !m->big_id) m->note[0] = 0;
}

void av_leave(av_menu *m, int64_t now) {
    if (m->edit) try_undo(m, chosen(m), now);
    m->edit = m->ask = 0;
}

static int parent(int page) { return page == GRID || page == BIND ? RECEIVER : DEVICE; }

static void go(av_menu *m, int page) {
    if (m->page < TABS && m->row >= 0) m->back_row[m->page] = m->row;
    m->page = page;
    m->row = m->scroll = 0;
}

static void ask(av_menu *m, int what, int arg) { m->ask = what; m->ask_arg = arg; m->ask_sel = 0; }

static void start_binding(av_menu *m, const av_host *h) {
    m->bind_ran = 0;
    m->bound_at = 0;
    m->bind_id = h->order("bind");
}

static int bind_step(const av_menu *m, const av_live *l) {
    if (!m->bind_id) return AV_BIND_FAILED;
    if (!m->bind_ran || l->bind < AV_BIND_WAIT || l->bind > AV_BIND_FAILED) return 0;
    return l->bind;
}

static void answer(av_menu *m, const av_host *h, const av_live *l, int64_t now) {
    const int what = m->ask, arg = m->ask_arg;
    m->ask = ASK_NONE;
    switch (what) {
    case ASK_CHANNEL: h->channel(arg); note(m, "Changing channel", AMBER, now + 6000); break;
    case ASK_SCAN: h->scan(0); note(m, "Scanning\xe2\x80\xa6", AMBER, now + 9000); break;
    case ASK_BIND: go(m, BIND); start_binding(m, h); break;
    case ASK_RESET:
        for (int k = 0; k < C_COUNT; k++) {
            static const int dflt[C_COUNT] = { [C_FEED] = 1, [C_RANGING] = 1, [C_WEAK] = 1, [C_LOWBAT] = 3, [C_AUTO] = 1, [C_OSD] = 1, [C_QUALITY] = 3, [C_RECDEV] = MLV_BOTH, [C_TAKEOFF] = 1 };
            h->config(CFG[k].key, CFG[k].stored[dflt[k]], 0);
        }
        note(m, "Settings reset", GREEN, now + 3000);
        break;
    case ASK_FCC: h->config(CFG[C_FCC].key, "true", 1); note(m, "FCC on: 8 channels, up to 1200 mW", GREEN, now + 5000); break;
    default: break;
    }
}

static int quick_key(av_menu *m, const av_host *h, const av_live *l, const av_config *c, int key, int64_t now) {
    const cell *k = &TILE[m->tile];
    if (key != TG_UI_OK) m->ask = ASK_NONE;
    if (key == TG_UI_OK && (k->kind == K_EXIT || k->kind == K_SCAN)) {
        if (k->kind == K_SCAN && (l->hunt || l->scanning || flying(m, l, now))) return AV_STAY;
        const int confirm = k->kind == K_EXIT ? ASK_EXIT : ASK_SCAN;
        if (m->ask != confirm || now >= m->confirm_until) {
            m->ask = confirm;
            m->confirm_until = now + TG_AVATAR_CONFIRM_MS;
            return AV_STAY;
        }
        m->ask = ASK_NONE;
        if (confirm == ASK_EXIT) return AV_EXIT;
        h->scan(1);
        note(m, "Looking for the VTX", AMBER, now + 9000);
        return AV_STAY;
    }
    if (key == TG_UI_BACK) { if (m->edit) { av_leave(m, now); return 0; } return 1; }
    if (key == TG_UI_LEFT || key == TG_UI_RIGHT) { av_leave(m, now); m->tile = (m->tile + (key == TG_UI_RIGHT ? 1 : TILES - 1)) % TILES; m->edit = 0; return 0; }
    const int n = k->kind == K_CH ? AV_CHANNELS : k->kind == K_MODE ? MODES : value_n(l, k), at = k->kind == K_CH ? l->channel : k->kind == K_MODE ? mode_now(m, l) : value_at(m, l, c, k);
    if ((key == TG_UI_UP || key == TG_UI_DOWN) && n) {
        if (!m->edit) { m->edit = 1; try_begin(m, k, at); m->pick = at >= 0 ? at : k->kind == K_SET ? SET[k->arg].first : 0; if (at < 0) return 0; }
        m->pick += key == TG_UI_UP ? 1 : -1;
        if (m->pick < 0) m->pick = n - 1;
        if (m->pick >= n) m->pick = 0;
        while (k->kind == K_CH && !mlc_allowed(m->pick, l->fcc)) m->pick = (m->pick + (key == TG_UI_UP ? 1 : n - 1)) % n;
        try_pick(m, l, k, now);
        return 0;
    }
    if (key != TG_UI_OK) return 0;
    if (k->kind == K_REC) { rec_press(m, h, l, now); return 0; }
    if (!m->edit) return 0;
    m->edit = 0;
    if (k->kind == K_CH) { if (m->pick != l->channel && !flying(m, l, now)) { h->channel(m->pick); note(m, "Changing channel", AMBER, now + 6000); } }
    else if (k->kind == K_MODE) send_mode(m, h, l, c, m->pick, now);
    else apply(m, h, l, k, m->pick, now);
    return 0;
}

void av_clear(tg_ui *ui, int x, int y, int w, int h) {
    uint32_t *px = tg_ui_pixels(ui);
    for (int k = y; k < y + h; k++) memset(px + (size_t)k * TG_UI_W + x, 0, (size_t)w * 4);
}

#include "avatar_hud.inc"

static int toggle(const cell *k) {
    return k->kind == K_CFG && CFG[k->arg].n == 2;
}

static void adjust(av_menu *m, const av_live *l, const av_config *c, const cell *k, int by, int64_t now) {
    const int n = value_n(l, k);
    if (!m->edit) {
        const int at = value_at(m, l, c, k);
        m->edit = 1;
        try_begin(m, k, at);
        m->pick = at >= 0 ? at : k->kind == K_SET ? SET[k->arg].first : 0;
        if (at < 0) by = 0;
    }
    m->pick = next_may(m, l, k, (m->pick + n + by) % n, by < 0 ? -1 : 1, n);
    if (by) try_pick(m, l, k, now);
}

static int menu_key(av_menu *m, const av_host *h, const av_live *l, const av_config *c, int key, int64_t now) {
    if (m->ask) {
        if (key == TG_UI_BACK) m->ask = ASK_NONE;
        if (key == TG_UI_LEFT || key == TG_UI_RIGHT) m->ask_sel = key == TG_UI_LEFT;
        if (key == TG_UI_OK) {
            if (!m->ask_sel) m->ask = ASK_NONE;
            else if (m->ask == ASK_EXIT) return AV_EXIT;
            else if (flying(m, l, now)) m->ask = ASK_NONE;
            else if (m->ask == ASK_CHANNEL && !mlc_allowed(m->ask_arg, l->fcc)) m->ask = ASK_NONE;
            else answer(m, h, l, now);
        }
        return AV_STAY;
    }
    const cell *k = chosen(m);
    if (m->edit) {
        if (key == TG_UI_BACK) av_leave(m, now);
        else if (key == TG_UI_OK) {
            m->edit = 0;
            if (m->pick < value_n(l, k) && may(m, l, k, m->pick)) apply(m, h, l, k, m->pick, now);
        } else adjust(m, l, c, k, key == TG_UI_UP || key == TG_UI_RIGHT ? 1 : -1, now);
        return AV_STAY;
    }
    if (m->page >= TABS) {
        if (key == TG_UI_BACK || (key == TG_UI_LEFT && m->page != GRID)) {
            if (m->page == BIND && bind_step(m, l) < AV_BIND_OK) h->order("cancel");
            m->page = parent(m->page);
            m->row = m->back_row[m->page];
        } else if (m->page == GRID) {
            if (key == TG_UI_OK) {
                if (!mlc_allowed(m->row, l->fcc)) note(m, "Channel unavailable", AMBER, now + 2500);
                else if (m->row == l->channel) note(m, "Already tuned", SOFT, now + 2500);
                else if (!flying(m, l, now)) ask(m, ASK_CHANNEL, m->row);
            } else if (key == TG_UI_LEFT || key == TG_UI_RIGHT)
                m->row = (m->row + (key == TG_UI_RIGHT ? 1 : AV_CHANNELS - 1)) % AV_CHANNELS;
            else m->row = (m->row + 4) % AV_CHANNELS;
        } else if (m->page == BIND && key == TG_UI_OK && bind_step(m, l) == AV_BIND_FAILED && !flying(m, l, now)) {
            start_binding(m, h);
        } else if (m->page == LOGS) {
            if (key == TG_UI_UP) m->scroll++;
            if (key == TG_UI_DOWN && m->scroll) m->scroll--;
        }
        return AV_STAY;
    }
    if (m->row < 0) {
        if (key == TG_UI_BACK) return AV_CLOSE;
        if (key == TG_UI_UP || key == TG_UI_DOWN)
            m->page = (m->page + (key == TG_UI_UP ? TABS - 1 : 1)) % TABS;
        if (key == TG_UI_OK || key == TG_UI_RIGHT) m->row = m->back_row[m->page];
        return AV_STAY;
    }
    if (key == TG_UI_BACK || (key == TG_UI_LEFT && !value_n(l, k))) {
        m->back_row[m->page] = m->row;
        m->row = -1;
    } else if (key == TG_UI_UP || key == TG_UI_DOWN) {
        int next = m->row + (key == TG_UI_UP ? -1 : 1);
        if (next >= 0 && next < count(m->page) && pages[m->page][next].kind != K_CARD) m->row = next;
    } else if (key == TG_UI_OK || key == TG_UI_RIGHT || key == TG_UI_LEFT) {
        if (value_n(l, k) && !toggle(k)) {
            adjust(m, l, c, k, key == TG_UI_OK ? 0 : key == TG_UI_RIGHT ? 1 : -1, now);
        } else if (key == TG_UI_OK || (key == TG_UI_RIGHT && k->kind == K_PAGE)) {
            switch (k->kind) {
            case K_PAGE: go(m, k->arg); if (m->page == GRID) m->row = chan(l); break;
            case K_BIND:
                if (l->scanning || l->hunt) note(m, "Wait for search to finish", AMBER, now + 3000);
                else if (!flying(m, l, now)) ask(m, ASK_BIND, 0);
                break;
            case K_SCAN: if (!l->scanning && !l->hunt && !flying(m, l, now)) ask(m, ASK_SCAN, 0); break;
            case K_CFG:
                if (k->arg == C_FCC && !c->fcc) {
                    if (!flying(m, l, now)) ask(m, ASK_FCC, 0);
                } else apply(m, h, l, k, !cfg_at(c, k->arg), now);
                break;
            case K_RESET: if (!flying(m, l, now)) ask(m, ASK_RESET, 0); break;
            case K_REC: rec_press(m, h, l, now); break;
            case K_EXIT: ask(m, ASK_EXIT, 0); break;
            default: break;
            }
        }
    }
    return AV_STAY;
}

int av_key(av_menu *m, const av_host *h, const av_live *l, const av_config *c, int key, int64_t now) {
    if (m->quick) return quick_key(m, h, l, c, key, now);
    const int page = m->page;
    int result = menu_key(m, h, l, c, key, now);
    if (page != m->page && !m->sent_id && !m->big_id) m->note[0] = 0;
    return result;
}

int av_bound(av_menu *m, const av_live *l, int64_t now) {
    if (m->quick || m->page != BIND) return -1;
    /* Don't accept the previous attempt's success while the new request is in flight. */
    if (l->cmd_id == m->bind_id && l->cmd_state == AV_REFUSED) m->bind_id = 0;
    if (l->bind >= AV_BIND_WAIT && l->bind <= AV_BIND_LINK) m->bind_ran = 1;
    if (bind_step(m, l) != AV_BIND_OK) m->bound_at = 0;
    else if (!m->bound_at) m->bound_at = now;
    return !m->bound_at ? -1 : now - m->bound_at < 1500 ? 255 : 0;
}

unsigned av_osd_rows(const av_menu *m, int open) {
    return !open ? 0xfffffu : m->quick ? (1u << 14) - 1u : 0;
}

void av_hello(tg_ui *ui, int x, int y, int w, int h, int alpha, const char *text) {
    av_clear(ui, x, y, w, h);
    if (!alpha) return;
    tg_ui_rect(ui, x, y, w, h, 28, AV_BAR_BG);
    tg_ui_outline(ui, x, y, w, h, 28, 2, AV_BAR_EDGE);
    hud_text(ui, TG_FONT_STRONG, x + 26, w - 52, y + h / 2, text, WHITE);
}

static void confirmation(tg_ui *ui, const av_menu *m, const av_live *l) {
    char channel[72];
    const char *title, *detail, *ok;
    switch (m->ask) {
    case ASK_BIND:
        title = "Bind a Walksnail VTX?";
        detail = "Video will pause. Power only the VTX you want to bind. Keep the aircraft disarmed.";
        ok = "Bind"; break;
    case ASK_CHANNEL:
        snprintf(channel, sizeof channel, "Tune to %s at %d MHz?", ch_name(l, m->ask_arg), ml_channels[m->ask_arg].mhz);
        title = channel; detail = "The VTX will change channel too. Video may pause for up to 15 seconds.";
        ok = "Tune"; break;
    case ASK_SCAN:
        title = "Search channels?"; detail = "Checking every channel interrupts video for about 10 seconds.";
        ok = "Search"; break;
    case ASK_RESET:
        title = "Reset Avatar settings?"; detail = "Keeps your channel, VTX bindings and settings stored on the VTX.";
        ok = "Reset"; break;
    case ASK_FCC:
        title = "Enable FCC mode?"; detail = "Unlocks 8 channels and up to 1200 mW. Check local frequency and power limits.";
        ok = "Enable"; break;
    case ASK_EXIT:
        title = "Exit Avatar?"; detail = "Video will stop while the goggles restore the DJI O4 radio.";
        ok = "Exit"; break;
    default: return;
    }
    tg_ui_draw_dialog(ui, title, detail, ok, "Cancel", m->ask == ASK_RESET || m->ask == ASK_FCC, !m->ask_sel);
}

static void channels(tg_ui *ui, const av_menu *m, const av_live *l) {
    tg_ui_rect(ui, 340, 70, 1240, 940, 32, 0xff111924u);
    tg_ui_text(ui, TG_FONT_STRONG, 388, 112, "Open Avatar", WHITE);
    tg_ui_text(ui, TG_FONT_SMALL, 388, 173, "Channel    /    Green marks the current channel", SOFT);
    for (int i = 0; i < AV_CHANNELS; i++) {
        const int x = 388 + (i % 4) * 290, y = 244 + (i / 4) * 266;
        const int enabled = mlc_allowed(i, l->fcc), selected = i == m->row;
        const uint32_t ink = selected ? 0xff111924u : enabled ? WHITE : OFF;
        const int busy = crowded(l, i);
        char freq[24];
        snprintf(freq, sizeof freq, "%d MHz", ml_channels[i].mhz);
        tg_ui_rect(ui, x, y, 274, 248, 18, selected ? GOLD : i == chan(l) ? 0xff185137u : enabled ? 0xff263448u : 0xff151f30u);
        if (i == chan(l)) tg_ui_rect(ui, x + 24, y + 44, 15, 15, 8, GREEN);
        hud_text(ui, TG_FONT_STRONG, x, 274, y + 53, enabled ? ch_name(l, i) : "FCC only", ink);
        hud_text(ui, TG_FONT_BODY, x, 274, y + 115, freq, ink);
        if (enabled && l->scan[i].have)
            hud_text(ui, TG_FONT_SMALL, x, 274, y + 190, CROWD[busy], selected ? ink : crowd_tone(busy));
    }
    hud_text(ui, TG_FONT_BODY, 370, 1180, 846, m->note[0] ? m->note : l->scanning ? "Searching channels…" : "Choose a channel to tune the VTX and goggles", SOFT);
    hud_text(ui, TG_FONT_SMALL, 370, 1180, 954, "OK  tune     ·     BACK  receiver", WHITE);
}

static int bind_rows(tg_ui_item *rows, const av_menu *m, const av_live *l) {
    static const char *const steps[] = {"VTX button", "Detection", "Pairing", "VTX restart", "Video link"};
    static const char *const prompt[] = {
        "Starting binding…", "Press the VTX bind button", "VTX detected", "Pairing devices",
        "Restarting VTX", "Connecting video", "VTX bound", "Binding failed"
    };
    static const int icons[] = {TG_ICON_DEVICES, TG_ICON_SIGNAL, TG_ICON_ROUTER, TG_ICON_REBOOT, TG_ICON_PICTURE};
    const int step = bind_step(m, l);
    const int failed = step == AV_BIND_FAILED;
    rows[0] = (tg_ui_item){ .kind = TG_ITEM_HERO, .label = "Walksnail Avatar", .value = prompt[step],
        .icon = failed ? TG_ICON_FAULT : TG_ICON_SIGNAL, .level = 4, .dot = failed ? RED : m->bound_at ? GREEN : GOLD,
        .detail = m->bound_at ? "Returning to video…" : failed ? "Check the VTX and try again." :
            step == AV_BIND_LINK && l->fresh ? "Verifying video. Keep the VTX powered on." :
            step == AV_BIND_WAIT ? "Press once, then wait for the connection." : "Keep the VTX powered on." };
    for (int i = 0; i < 5; i++) {
        const int done = !failed && step > i + 1, current = step == i + 1;
        rows[i + 1] = (tg_ui_item){ .kind = TG_ITEM_LIVE, .label = steps[i], .icon = icons[i], .level = 4,
            .value = done ? "Done" : current ? "" : "—", .tag = current ? "In progress" : NULL,
            .dot = done ? GREEN : current ? GOLD : TG_UI_DOT_GREY };
    }
    if (failed) rows[6] = (tg_ui_item){ .kind = TG_ITEM_ACTION, .label = "Try again" };
    return failed ? 7 : 6;
}

static int log_rows(tg_ui_item *rows, av_menu *m, const av_host *h) {
    static char text[8192];
    int n = h->log_tail ? h->log_tail(text, sizeof text) : 0;
    if (n <= 0) { rows[0] = (tg_ui_item){ .kind = TG_ITEM_NOTE, .label = "No events yet" }; return 1; }
    char *last[128];
    int total = 0;
    for (char *s = text, *next; s && *s; s = next) {
        next = strchr(s, '\n');
        if (next) *next++ = 0;
        if (*s) last[total++ % 128] = s;
    }
    const int shown = total < 11 ? total : 11;
    if (m->scroll > (total < 128 ? total : 128) - shown) m->scroll = (total < 128 ? total : 128) - shown;
    for (int i = 0; i < shown; i++)
        rows[i] = (tg_ui_item){ .kind = TG_ITEM_LOG, .label = last[(total - m->scroll - shown + i) % 128], .value = "" };
    return shown;
}

static void receiver_pane(av_menu *m, tg_ui *ui, const av_live *l, const av_config *c, const av_host *h) {
    tg_ui_item rows[ROWS] = {0};
    char values[ROWS][64] = {{0}}, freq[20], status[96];
    const int video = !strcmp(l->link, "video");
    const int panel = m->page < TABS ? m->page : parent(m->page);
    const int rail = m->row < 0;
    uint32_t tone;
    const char *state = av_status(l, c, &tone, status, sizeof status);
    const char *title = panel == RECEIVER ? "Open Avatar" : tabs[panel].label;
    const char *hint = m->page >= TABS ? "BACK  return" : m->edit ? "OK  apply    BACK  cancel" : "BACK  categories";
    int n = 0, sel = -1;
    snprintf(freq, sizeof freq, "%d MHz", ml_channels[chan(l)].mhz);
    tg_ui_line live[] = {
        { .label = "VTX", .value = video ? "Video" : l->bind && l->bind < AV_BIND_OK ? "Binding" : "Waiting", .dot = video ? GREEN : AMBER },
        { .label = ch_name(l, chan(l)), .value = freq, .dot = TG_UI_DOT_GREY }
    };
    if (m->page == BIND) {
        title = "Bind VTX";
        const int failed = bind_step(m, l) == AV_BIND_FAILED;
        live[0].value = m->bound_at ? "Bound" : failed ? "Failed" : "Binding";
        if (tone != RED) {
            state = live[0].value;
            tone = m->bound_at ? GREEN : failed ? RED : AMBER;
        }
        live[0].dot = tone;
        hint = m->bound_at || failed ? "BACK  receiver" : "BACK  cancel";
        n = bind_rows(rows, m, l);
        if (failed) sel = n - 1;
    } else if (m->page == LOGS) {
        title = "Session log";
        hint = "UP DOWN  scroll    BACK  device";
        n = log_rows(rows, m, h);
    } else if (m->page == HELP) {
        title = "Controls";
        static const char *const help[] = {
            "On video, push Up for the quick bar.", "Press OK to open the receiver.",
            "Back opens the Exit tile. Hold Back to leave.",
            "Use Left and Right to adjust a setting.", "OK saves the change. Back cancels it.",
            "Camera settings show the last confirmed value.", "Distance is estimated from the link."
        };
        for (size_t i = 0; i < sizeof help / sizeof help[0]; i++)
            rows[n++] = (tg_ui_item){ .kind = TG_ITEM_NOTE, .label = help[i] };
    } else if (m->page == INFO) {
        title = "Device info";
#define READING(name, ...) do { \
    snprintf(values[n], sizeof values[n], __VA_ARGS__); \
    rows[n] = (tg_ui_item){ .kind = TG_ITEM_ROW, .label = name, .value = values[n], .icon = TG_ICON_SIGNAL, .level = 4, .dot = SOFT }; n++; \
} while (0)
        READING("Open Avatar", "%s", h->version);
        READING("Channel", "%s   %s", ch_name(l, chan(l)), freq);
        if (video) {
            READING("Video", "%dp   %d fps", l->size, l->cam);
            READING("Video rate", "Up to %d Mbps", rate_now(l, c));
            READING("Reception", "%d dB   %d%%", l->level, l->ok);
        }
        if (l->tel) {
            READING("VTX", "%.1f V   %d °C", l->mv / 1000.0, l->temp);
            READING("VTX signal", "%d dB SNR", l->snr);
        }
        if (l->rad) READING("Radio", "%d °C", l->hot);
        if (l->battery >= 0) READING("Goggles", "%d%%%s", l->battery, l->charging ? "   Charging" : "");
#undef READING
    } else {
        n = count(m->page);
        sel = m->row;
        for (int i = 0; i < n; i++) {
            const cell *k = &pages[m->page][i];
            const int edit = m->edit && i == sel;
            const int at = edit ? m->pick : value_at(m, l, c, k);
            value_text(m, l, c, k, at, values[i], sizeof values[i]);
            rows[i] = (tg_ui_item){ .label = k->name, .value = values[i], .kind = TG_ITEM_ACTION };
            if (k->kind == K_PAGE || k->kind == K_BIND) rows[i].kind = TG_ITEM_SUBMENU;
            if (k->kind == K_BIND) rows[i].detail = "Pair one Walksnail transmitter";
            if (k->kind == K_PAGE && k->arg == GRID) rows[i].value = freq;
            if (k->kind == K_SCAN) rows[i].detail = "Check channel traffic. Video pauses briefly.";
            if (k->kind == K_EXIT || k->kind == K_RESET) rows[i].danger = 1;
            if (k->kind == K_CARD) { rows[i].kind = TG_ITEM_ROW; rows[i].icon = TG_ICON_DEVICES; rows[i].dot = SOFT; }
            if (toggle(k)) { rows[i].kind = TG_ITEM_TOGGLE; rows[i].value = at ? "1" : "0"; }
            else if (value_n(l, k)) rows[i].kind = TG_ITEM_CHOICE;
            if (edit) rows[i].tag = "Editing";
        }
    }
    const char *note = tone == RED ? state : m->note[0] ? m->note : NULL;
    if (note) {
        state = NULL;
        if (tg_ui_text_width(ui, TG_FONT_STRONG, note) > 434) { state = note; note = NULL; }
    }
    const tg_ui_screen s = {
        .tabs = tabs, .ntabs = TABS, .tab = panel, .focus = !rail, .dim_rail = m->page >= TABS,
        .head = { .title = title, .status = state, .note = note, .note_failed = tone == RED || m->note_tone == RED },
        .live = live, .nlive = 2, .items = rows, .n = n, .sel = sel, .hint = hint, .pinned = m->page == RECORD
    };
    tg_ui_pane(ui, &s);
}

void av_draw(av_menu *m, tg_ui *ui, const av_live *l, const av_config *c, const av_host *h, int64_t now) {
    if (m->quick) {
        av_clear(ui, 0, AV_BAR_Y, TG_UI_W, AV_BAR_H);
        quick_draw(m, ui, l, c);
        if (c->feed) av_feed(ui, l, c);
        return;
    }
    if (m->edit && tried_cell(chosen(m))) {
        /* Preview camera changes without covering the subject. */
        const cell *k = chosen(m);
        char value[64], line[128];
        value_text(m, l, c, k, m->pick, value, sizeof value);
        snprintf(line, sizeof line, "%s     ‹  %s  ›", k->name, value);
        av_clear(ui, 340, 70, 1240, 940);
        tg_ui_rect(ui, 505, 801, 910, 168, 28, AV_BAR_BG);
        tg_ui_outline(ui, 505, 801, 910, 168, 28, 2, AV_BAR_EDGE);
        hud_text(ui, TG_FONT_STRONG, 525, 870, 855, line, GOLD);
        hud_text(ui, TG_FONT_SMALL, 525, 870, 919, m->note[0] ? m->note : "OK  keep    BACK  cancel", WHITE);
        return;
    }
    (void)av_bound(m, l, now);
    if (m->page == GRID) { av_clear(ui, 340, 70, 1240, 940); channels(ui, m, l); }
    else receiver_pane(m, ui, l, c, h);
    if (m->ask) confirmation(ui, m, l);
}
