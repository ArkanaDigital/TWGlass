/* Render with TWGlass's real fonts and drawing code, without a display or radio.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "ui_internal.h"
#include "../avatar_menu.c"

void ui_log(tg_ui *ui, char level, const char *fmt, ...) {}
void ui_state_pane(tg_ui *ui, const tg_ui_screen *s) {}
void ui_state_message(tg_ui *ui, const char *title, const char *text) {}
void ui_state_dropdown(tg_ui *ui, const char *title, const char *const *opts, int n, int current, int sel) {}
void ui_state_dialog(tg_ui *ui, const char *title, const char *text, const char *ok, const char *alt, int danger, int focus) {}
void ui_state_detail(tg_ui *ui, const char *title, const char *text, int first, int lines) {}
void ui_state_modal_end(tg_ui *ui) {}
uint32_t *tg_ui_pixels(tg_ui *ui) { return ui->px; }
int tg_ui_present(tg_ui *ui) { return 0; }
int tg_ui_key(tg_ui *ui, int timeout_ms) { return TG_UI_EXIT; }

static tg_ui ui = { .popup = 1, .pop_x = POP_X, .pop_y = POP_Y, .pop_w = POP_W, .pop_h = POP_H };
static av_menu M;
static av_live L = { .link = "video", .channel = MLC_CHP, .battery = 85, .ok = 99, .dist = 42, .tel = 1, .mv = 16100,
    .size = 1080, .cam = 60, .fps = 60, .kbps = 46700, .ms = 32, .bars = 4, .mod = 6, .wide = 1 };
static av_config C = { .feed = 1, .osd = 1, .ranging = 1, .quality = 3, .autoch = 1, .weak = 1, .takeoff = 1 };
static int binds, cancels, tunes, scans;
static int order(const char *text) {
    if (!strcmp(text, "bind")) return ++binds;
    assert(!strcmp(text, "cancel"));
    cancels++;
    return 100;
}
static void tune(int i) { assert(i == 4); tunes++; }
static void scan(int find) { assert(find); scans++; }
static av_host H = { .order = order, .channel = tune, .scan = scan, .data_dir = ".", .version = "test" };
static int64_t now = 10000;
static const char *out;

static void shot(const char *name) {
    const size_t n = (size_t)TG_UI_W * TG_UI_H;
    memset(ui.px, 0, n * sizeof *ui.px);
    av_draw(&M, &ui, &L, &C, &H, now);
    size_t drawn = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = ui.px[i];
        if (p >> 24) drawn++;
        assert(p != 0xff8f5cf0u && p != 0xff7a45d6u && p != 0xe0522a86u && p != 0xb82a1448u);
    }
    assert(drawn > 100000);
    assert(ui.px[(M.quick ? AV_BAR_Y + 100 : TG_UI_H / 2) * TG_UI_W + TG_UI_W / 2] >> 24);
    if (out) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.bgra", out, name);
        FILE *f = fopen(path, "wb");
        assert(f && fwrite(ui.px, sizeof *ui.px, n, f) == n);
        assert(fclose(f) == 0);
    }
}

static int key(int k) {
    now += 200;
    return av_key(&M, &H, &L, &C, k, now);
}

int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    out = argv[2];
    ui.px = calloc((size_t)TG_UI_W * TG_UI_H, sizeof *ui.px);
    assert(ui.px && ui_fonts_load(&ui, argv[1]) == 0);
#ifdef TG_AVATAR_N3
    C.osd = C.takeoff = 0;
    C.recdev = MLV_VTX;
    assert(count(RECEIVER) == 9 && count(RECORD) == 9 && count(DISPLAY) == 5);
    assert(!strcmp(pages[RECORD][0].name, "Record on VTX"));
#endif
    av_init(&M);
    av_open(&M, 0);
    M.known[AVS_POWER] = M.known[AVS_WB] = M.known[AVS_SHUTTER] = M.known[AVS_ISO] = 1;
    M.value[AVS_POWER] = 10;
    M.value[AVS_ISO] = 400;
    M.value[AVS_WB] = SET[AVS_WB].o[0].v;
    M.value[AVS_SHUTTER] = SET[AVS_SHUTTER].o[0].v;
    shot("menu");
    key(TG_UI_OK);
    assert(M.ask == ASK_BIND && !M.ask_sel && !binds);
    shot("confirm");
    key(TG_UI_OK);
    assert(!M.ask && !binds);
    key(TG_UI_OK);
    key(TG_UI_LEFT);
    L.armed = 1;
    key(TG_UI_OK);
    assert(!binds && !M.ask);
    L.armed = 0;
    key(TG_UI_OK);
    key(TG_UI_LEFT);
    key(TG_UI_OK);
    assert(binds == 1 && M.page == BIND);
    L.bind = AV_BIND_WAIT;
    shot("bind");
    key(TG_UI_BACK);
    assert(cancels == 1 && M.page == RECEIVER);
    key(TG_UI_OK);
    key(TG_UI_LEFT);
    key(TG_UI_OK);
    L.cmd_id = M.bind_id;
    L.cmd_state = AV_REFUSED;
    L.bind = 0;
    assert(av_bound(&M, &L, now) < 0 && bind_step(&M, &L) == AV_BIND_FAILED);
    key(TG_UI_OK);
    L.bind = AV_BIND_WAIT;
    assert(binds == 3 && av_bound(&M, &L, now) < 0);
    L.bind = AV_BIND_FAILED;
    shot("failed");
    key(TG_UI_OK);
    assert(binds == 4 && bind_step(&M, &L) == 0);
    key(TG_UI_OK);
    assert(binds == 4);
    L.bind = AV_BIND_OK;
    assert(av_bound(&M, &L, now) < 0);
    L.bind = AV_BIND_HEARD;
    assert(av_bound(&M, &L, now) < 0);
    av_parse(&L, "ml-status bind=5 new=00000001");
    assert(L.fresh && !L.bound[0] && av_bound(&M, &L, now) < 0);
    L.bind = AV_BIND_AGAIN;
    now += 1600;
    assert(av_bound(&M, &L, now) < 0 && !M.bound_at);
    av_parse(&L, "ml-status bind=6 new=00000001 mv=16100");
    assert(L.bound[0]);
    assert(av_bound(&M, &L, now) > 0);
    shot("bound");
    assert(av_bound(&M, &L, now + 1600) == 0);
    L.bind = 0;

    av_open(&M, 0);
    key(TG_UI_DOWN);
    key(TG_UI_OK);
    assert(M.page == GRID && M.row == L.channel);
    for (int i = 2; i < 6; i++) { L.scan[i].have = 1; L.scan[i].busy = i == 3 ? 45 : i == 4 ? 13 : 0; }
    shot("channels");
    key(TG_UI_LEFT);
    key(TG_UI_OK);
    key(TG_UI_LEFT);
    key(TG_UI_OK);
    assert(tunes == 1);
    key(TG_UI_BACK);
    key(TG_UI_BACK);
    key(TG_UI_DOWN);
    key(TG_UI_OK);
    assert(M.page == CAMERA && M.row == 0);
    shot("camera");
    av_open(&M, 1);
    shot("quick");
    key(TG_UI_LEFT);
    key(TG_UI_OK);
    assert(!scans);
    now += TG_AVATAR_CONFIRM_MS;
    key(TG_UI_OK);
    assert(!scans);
    key(TG_UI_OK);
    assert(scans == 1);
    key(TG_UI_LEFT);
    assert(key(TG_UI_OK) == AV_STAY && M.ask == ASK_EXIT);
    shot("exit");
    assert(key(TG_UI_OK) == AV_EXIT);
    ui_fonts_free(&ui);
    free(ui.px);
    return 0;
}
