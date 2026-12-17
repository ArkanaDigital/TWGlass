// SPDX-License-Identifier: AGPL-3.0-or-later
/* The G3 drawer paints into our own canvas. G2 publishes a third of its
 * width and height, so cache the filtered drawer between key presses. */
#include "console.h"
#include "channels.h"
#include "hud.h"
#include "ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HOME, MODS, LOGS, SYSTEM, TABS };
static const tg_ui_tab tabs[TABS] = {
    [HOME]   = { .label = "Home",   .icon = TG_ICON_HOME },
    [MODS]   = { .label = "Mods",   .icon = TG_ICON_APPS },
    [LOGS]   = { .label = "Logs",   .icon = TG_ICON_LOGS },
    [SYSTEM] = { .label = "System", .icon = TG_ICON_SYSTEM },
};

enum {
    RIGHT = TG_UI_W - 128, LEFT = RIGHT - CONSOLE_W, TOP = CONSOLE_Y,
    EVENTS = 8
};
_Static_assert(TG_UI_W == 3 * 640 && TG_UI_H == 3 * 360, "G2 canvas scale");
static uint32_t overlay[360][640];
static tg_ui ui;
static const char *const sides[] = { "Off", "Right", "Left" };
static const char *const sizes[] = { "Small", "Medium", "Large", "Extra large" };
static struct {
    int analog, shown, dirty, tab, focus, page, row;
    int steady, flywheel, dim, side, size, color, channels;
    int height;
    unsigned rate;
    const char *events[EVENTS];
    char times[EVENTS][24];
    unsigned count, pending;
    uint64_t start;
} menu;

uint32_t *tg_ui_pixels(tg_ui *canvas) { return canvas->px; }

/* G2 has no G3 UI state service. The host renderer still emits TG_UI_TEXT. */
void ui_state_pane(tg_ui *canvas, const tg_ui_screen *screen) {
    (void)canvas;
    (void)screen;
}

static void record(const char *what) {
    menu.events[menu.count++ % EVENTS] = what;
    if (menu.pending < EVENTS) ++menu.pending;
    menu.dirty = 1;
}

void g2_console_close(void) {
    free(ui.px);
    ui = (tg_ui){0}; /* The font atlases belong to the executable. */
    memset(&menu, 0, sizeof menu);
}

int g2_console_open(int opened) {
    g2_console_close();
    ui = (tg_ui){ .console = 1, .pop_x = LEFT, .pop_y = TOP, .pop_w = CONSOLE_W, .pop_h = CONSOLE_H,
                  .px = calloc(TG_UI_W * TG_UI_H, sizeof(uint32_t)) };
    if (!ui.px || g2_fonts_load(&ui)) {
        g2_console_close();
        return -1;
    }
    menu.analog = !opened;
    menu.shown = !!opened;
    menu.flywheel = 1;
    menu.side = menu.size = 1;
    g2_channels_reset();
    menu.start = UINT64_MAX;
    record(opened ? "Console opened" : "Receiver started");
    return 0;
}

int g2_console_visible(void) { return menu.shown || menu.channels; }

int g2_console_tick(uint64_t now_ms) {
    if (!menu.channels || !g2_channels_tick(now_ms)) return 0;
    menu.dirty = 1;
    return 1;
}

void g2_console_apply(fm_cvbs_demod_t *video) {
    if (!menu.analog) return;
    video->steady_black = menu.steady;
    video->flywheel = menu.flywheel;
}

static void open_channels(int view) {
    g2_channels_open(view);
    menu.channels = 1;
}

static void page_key(int key) {
    if (key == TG_UI_BACK) { menu.page = 0; return; }
    if (key == TG_UI_UP || key == TG_UI_DOWN) {
        int n = menu.analog ? 6 : 5;
        menu.row = (menu.row + n + (key == TG_UI_UP ? -1 : 1)) % n;
        return;
    }
    /* The scanner demo is never offered over live video. */
    int item = menu.row + (menu.analog && menu.row > 0);
    int dir = key == TG_UI_LEFT ? -1 : 1;
    switch (item) {
    case 0: open_channels(G2_GRID); break;
    case 1: open_channels(G2_SCAN); break;
    case 2: open_channels(G2_QUICK); break;
    case 3: menu.side = (menu.side + dir + 3) % 3; break;
    case 4: menu.size = (menu.size + dir + 4) % 4; break;
    case 5:
        menu.steady ^= 1;
        record(menu.steady ? "Steady black on" : "Steady black off");
        break;
    case 6:
        menu.flywheel ^= 1;
        record(menu.flywheel ? "Sync flywheel on" : "Sync flywheel off");
        break;
    }
}

void g2_console_key(int key) {
    if (!ui.px || key < TG_UI_UP || key > TG_UI_EXIT) return;
    if (key == TG_UI_EXIT) {
        menu.shown = menu.focus = menu.page = menu.tab = menu.channels = 0;
    } else if (menu.channels) {
        menu.channels = g2_channels_key(key);
    } else if (!menu.shown) {
        if (key == TG_UI_LEFT) menu.shown = 1;
        else if (key == TG_UI_UP) open_channels(G2_QUICK);
        else if (key == TG_UI_OK) open_channels(G2_GRID);
        else return;
    } else if (key == TG_UI_BACK && !menu.focus) {
        menu.shown = menu.tab = 0;
    } else if (!menu.focus) {
        if (key == TG_UI_UP || key == TG_UI_DOWN)
            menu.tab = (menu.tab + (key == TG_UI_UP ? TABS - 1 : 1)) % TABS;
        else if (key == TG_UI_OK || key == TG_UI_LEFT || key == TG_UI_RIGHT) menu.focus = 1;
    } else if (menu.page) {
        page_key(key);
    } else if (key == TG_UI_BACK || key == TG_UI_RIGHT || (key == TG_UI_LEFT && menu.tab != MODS)) {
        menu.focus = 0;
    } else if (menu.tab == MODS && (key == TG_UI_LEFT || key == TG_UI_OK)) {
        menu.page = 1;
        menu.row = 0;
    } else if (menu.tab == SYSTEM && key == TG_UI_OK) {
        menu.dim ^= 1;
        record(menu.dim ? "Menu dimmed" : "Menu brightness restored");
    } else return;
    menu.dirty = 1;
}

static void render(void) {
    const char *mode = !menu.analog ? "Idle" : menu.height == 240 ? "NTSC" : menu.height == 288 ? "PAL" : "No signal";
    tg_ui_line live = { .label = "Video", .value = mode, .dot = menu.height ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY };
    tg_ui_item rows[EVENTS + 1];
    tg_ui_screen s = {
        .tabs = tabs, .ntabs = TABS, .tab = menu.tab, .focus = menu.focus, .dim_rail = menu.page,
        .head.title = menu.page ? "Analog FPV" : tabs[menu.tab].label,
        .live = &live, .nlive = 1, .items = rows, .sel = -1,
        .hint = menu.page ? "BACK  mods" : "BACK  categories"
    };
    char rate[32];
    if (menu.page) {
        s.sel = menu.row;
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_SUBMENU, .label = "Band and channel", .value = g2_channels_pick(),
            .detail = "Preview the grid. Tune in the browser." };
        if (!menu.analog)
            rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_SUBMENU, .label = "Scanner preview", .tag = "Demo",
                .detail = "Simulated spectrum and video results" };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_SUBMENU, .label = "Quick bar", .value = "Preview" };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_CHOICE, .label = "Reception HUD", .value = sides[menu.side] };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_CHOICE, .label = "HUD size", .value = sizes[menu.size] };
        if (menu.analog) {
            rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_TOGGLE, .label = "Steady black level",
                .detail = "Smooth the black level across lines", .value = menu.steady ? "1" : "0" };
            rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_TOGGLE, .label = "Sync flywheel",
                .detail = "Keep timing through short dropouts", .value = menu.flywheel ? "1" : "0" };
        }
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_NOTE, .label = "Changes last for this session." };
    } else if (menu.tab == HOME) {
        s.head.status = "Goggles 2";
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_HERO, .icon = TG_ICON_SIGNAL, .dot = live.dot,
            .label = "Analog FPV", .value = mode,
            .detail = menu.analog ? "Mods opens picture controls" : "Open Mods for channels and HUD" };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_LIVE, .icon = TG_ICON_SIGNAL, .dot = TG_UI_DOT_GREY,
            .label = "Signal", .value = "— dB" };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_LIVE, .icon = TG_ICON_THERMOMETER, .dot = TG_UI_DOT_GREY,
            .label = "CPU", .value = "— °C" };
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_LIVE, .icon = TG_ICON_DISPLAY, .label = "Reception HUD",
            .dot = menu.side ? TG_UI_DOT_BLUE : TG_UI_DOT_GREY, .value = sides[menu.side] };
        if (menu.rate) {
            snprintf(rate, sizeof rate, "%.2f MS/s", menu.rate / 1e6);
            rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_LIVE, .icon = TG_ICON_DISPLAY,
                .label = "Input rate", .value = rate, .dot = live.dot };
        }
    } else if (menu.tab == MODS) {
        s.sel = 0;
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_SUBMENU, .label = "Analog FPV",
            .detail = "Channels, quick bar and reception HUD", .value = mode };
    } else if (menu.tab == LOGS) {
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_HEADER, .label = "This session" };
        for (unsigned i = 0; i < menu.count && i < EVENTS; ++i) {
            unsigned j = (menu.count - i - 1) % EVENTS;
            rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_ROW, .icon = TG_ICON_LOGS, .dot = TG_UI_DOT_GREY,
                .label = menu.events[j], .value = menu.times[j] };
        }
    } else {
        s.sel = 0;
        rows[s.n++] = (tg_ui_item){ .kind = TG_ITEM_TOGGLE, .label = "Dim menu", .value = menu.dim ? "1" : "0",
            .detail = "Reduce menu brightness for this session" };
    }
    tg_ui_pane(&ui, &s);
}

/* Area filtering premultiplied pixels preserves thin strokes and transparency.
 * Skip the space to the left of the rail while its sheet is closed. */
static void cache(tg_popup_rect box) {
    for (int y = box.y0; y < box.y1; ++y) for (int x = box.x0; x < box.x1; ++x) {
        unsigned a = 0, r = 0, g = 0, b = 0;
        for (int j = 0; j < 3; ++j) {
            const uint32_t *p = ui.px + (3 * y + j) * TG_UI_W + 3 * x;
            for (int i = 0; i < 3; ++i) {
                a += p[i] >> 24;
                r += (p[i] >> 16) & 255;
                g += (p[i] >> 8) & 255;
                b += p[i] & 255;
            }
        }
        unsigned d = menu.dim ? 18 : 9;
        overlay[y][x] = ((a+4)/9 << 24) | ((r+4)/d << 16) | ((g+4)/d << 8) | ((b+4)/d);
    }
}

int g2_console_draw(uint32_t *argb, const fm_cvbs_demod_t *field, uint64_t now_ms) {
    if (!ui.px) return 0;
    g2_console_tick(now_ms);
    if (now_ms < menu.start) menu.start = now_ms;
    int height = field ? field->out_h : 0;
    if (height != menu.height) {
        menu.height = height;
        record(height == 240 ? "NTSC video" : height == 288 ? "PAL video" : "Lost video sync");
    }
    if (field && field->sample_rate_hz != menu.rate) {
        menu.rate = field->sample_rate_hz;
        menu.dirty = 1;
    }
    /* Without video there may be minutes between the last frame and a key. */
    while (menu.pending) {
        unsigned i = (menu.count - menu.pending--) % EVENTS;
        snprintf(menu.times[i], sizeof menu.times[i], "+%llus", (unsigned long long)((now_ms - menu.start) / 1000));
    }
    int color = field && field->color_locked;
    if (color != menu.color) { menu.color = color; menu.dirty = 1; }
    tg_popup_rect box;
    if (menu.channels) {
        box = (tg_popup_rect){0, 0, 640, 360};
    } else if (menu.shown) {
        box = (tg_popup_rect){ (menu.focus ? LEFT : RIGHT - CONSOLE_RAIL) / 3, TOP / 3,
                               (RIGHT + 2) / 3, (TOP + CONSOLE_H + 2) / 3 };
    } else if (menu.side) {
        int left = menu.side == 1 ? 560 : 0;
        box = (tg_popup_rect){left, 100, left + 80, 260};
    } else return 0;
    if (menu.dirty) {
        for (int y = 3 * box.y0; y < 3 * box.y1; y++)
            memset(ui.px + y * TG_UI_W + 3 * box.x0, 0, 3 * (box.x1 - box.x0) * sizeof *ui.px);
        if (menu.channels) g2_channels_draw(&ui);
        else if (menu.shown) render();
        else g2_hud_draw(&ui, menu.side, menu.size, menu.height, menu.color, menu.rate);
        cache(box);
        menu.dirty = 0;
    }
    for (int y = box.y0; y < box.y1; ++y) for (int x = box.x0; x < box.x1; ++x) {
        uint32_t src = overlay[y][x], dst = argb[y * 640 + x];
        if (!src) continue;
        unsigned inv = 255 - (src >> 24);
        unsigned r = (((dst >> 16) & 255) * inv + 127) / 255;
        unsigned g = (((dst >> 8) & 255) * inv + 127) / 255;
        unsigned b = ((dst & 255) * inv + 127) / 255;
        argb[y * 640 + x] = 0xff000000u | (src + (r << 16) + (g << 8) + b);
    }
    return 1;
}
