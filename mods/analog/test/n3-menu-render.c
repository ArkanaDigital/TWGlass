// SPDX-License-Identifier: AGPL-3.0-or-later
// Run from the repo root. A named scene emits one 1920x1080 ARGB frame.
#define ODJI_ANALOG_TEST
#include "../n3/analog-n3/mods/mods/analog-menu/analog_menu.c"
#include <assert.h>

static uint32_t frame[AM_FRAME_W * AM_FRAME_H];
static am_theme_t theme;
static am_settings_t settings;
static am_status_t status;

static const char *const scenes[] = {
    "rail", "mods", "analog", "picker", "hud", "audio", "display", "grid", "stats", "quick", "hdzero", "logs", "system", "home",
};

static int row(int cat, int id) {
    int n;
    const int *rows = am_cat_rows(cat, &n);
    for (int i = 0; i < n; ++i) if (rows[i] == id) return i;
    fprintf(stderr, "Missing menu row %d in category %d\n", id, cat);
    exit(1);
}

static am_ui_t scene(const char *name) {
    am_ui_t ui = { .cat = AM_CAT_ANALOG, .depth = AM_DEPTH_SUB,
                   .chan_band = settings.band, .chan_ch = settings.channel };
    if (!strcmp(name, "rail")) { ui.depth = AM_DEPTH_RAIL; ui.cat = AM_CAT_HOME; }
    if (!strcmp(name, "home")) {
        ui.cat = AM_CAT_HOME;
        ui.sub_row[ui.cat] = row(ui.cat, R_TEMP);
    }
    if (!strcmp(name, "mods")) ui.cat = AM_CAT_MODS;
    if (!strcmp(name, "logs")) ui.cat = AM_CAT_LOGS;
    if (!strcmp(name, "system")) ui.cat = AM_CAT_SYSTEM;
    if (!strcmp(name, "grid")) ui.channel_panel = 1;
    if (!strcmp(name, "stats")) ui.stats = 1;
    if (!strcmp(name, "audio")) ui.cat = AM_CAT_AUDIO;
    if (!strcmp(name, "display")) ui.cat = AM_CAT_DISPLAY;
    if (!strcmp(name, "quick")) { ui.quick = 1; ui.quick_tile = 2; }
    if (!strcmp(name, "hdzero")) {
        ui.quick = ui.direct = ui.hdzero = 1;
        ui.quick_tile = Q_CHANNEL;
        am_hdzero_select(&ui, 5510);
    }
    if (!strcmp(name, "hud")) ui.cat = AM_CAT_HUD;
    int id = ui.cat == AM_CAT_HUD ? R_HUD_COLOR : R_ASPECT;
    if (ui.cat == AM_CAT_HUD || ui.cat == AM_CAT_ANALOG) ui.sub_row[ui.cat] = row(ui.cat, id);
    if (!strcmp(name, "picker") || !strcmp(name, "hud")) {
        ui.depth = AM_DEPTH_PICK;
        ui.pick_idx = am_pick_current(id, &settings, &status);
    }
    return ui;
}

static void draw(const am_ui_t *ui) {
    am_draw(frame, AM_FRAME_W, &theme, &settings, &status, ui, 1);
}

static void check(am_ui_t ui) {
    assert(am_text_w("TWGlass", 2) > 85 && am_text_w("WW", 2) > am_text_w("ii", 2));
    assert(am_text_w("TWGlass", 3) > am_text_w("TWGlass", 2));
    for (int side = 0; side < 2; ++side) {
        settings.menu_side = side;
        am_rect_t r = am_effective_cascade_rect(&settings, &ui, 1);
        if (ui.cat == AM_CAT_HUD && ui.depth == AM_DEPTH_PICK) {
            am_rect_t hud = am_hud_preview_rect(&settings, &ui), pop = am_pop_rect(&settings, G3H_COL_COUNT);
            assert(side ? hud.x + hud.w + AM_COL_GAP <= pop.x : pop.x + pop.w + AM_COL_GAP <= hud.x);
        }
        memset(frame, 0, sizeof frame);
        draw(&ui);
        static uint32_t reference[AM_FRAME_W * AM_FRAME_H];
        memset(reference, 0, sizeof reference);
        am_draw(reference, AM_FRAME_W, &theme, &settings, &status, &ui, 0);
        assert(!memcmp(frame, reference, sizeof frame));
        if (ui.depth == AM_DEPTH_RAIL) assert(frame[500*AM_FRAME_W + (side ? 1220 : 700)] == 0);
        if (ui.cat == AM_CAT_HOME) {
            int x = am_rail_rect(&settings).x + AM_RAIL_W/2 + 38;
            int dot = (AM_TOP_Y + 174 - 42)*AM_FRAME_W + x;
            uint32_t normal = frame[dot];
            int saved = status.temp_c;
            status.temp_c = TG_TEMP_CHIP_HOT;
            memset(frame, 0, sizeof frame);
            draw(&ui);
            assert(frame[dot] != normal && frame[dot] == am_mix_rgb(normal, 0xffff6464u, 255));
            status.temp_c = saved;
        }
        int pixels = 0;
        for (int y = 0; y < AM_FRAME_H; ++y)
            for (int x = 0; x < AM_FRAME_W; ++x) if (frame[y*AM_FRAME_W + x]) {
                assert(x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h);
                ++pixels;
            }
        assert(pixels > 0);
    }
}

static void check_moves(void) {
    static uint32_t full[AM_FRAME_W * AM_FRAME_H];
    for (int cat = 0; cat < AM_CAT_COUNT; ++cat) {
        int n;
        am_visible_rows(cat, &settings, &status, &n);
        for (int side = 0; side < 2; ++side) {
            settings.menu_side = side;
            am_ui_t ui = { .cat = cat, .depth = AM_DEPTH_SUB };
            memset(frame, 0, sizeof frame);
            draw(&ui);
            for (int i = 0; i < n; ++i) {
                am_input(&ui, &settings, &status, TG_KEY_DOWN_CODE, 1000, 1);
                am_draw_rows(frame, AM_FRAME_W, &theme, &settings, &status, &ui, i);
                memset(full, 0, sizeof full);
                am_draw(full, AM_FRAME_W, &theme, &settings, &status, &ui, 1);
                if (memcmp(frame, full, sizeof frame)) {
                    fprintf(stderr, "Partial paint mismatch in %s from row %d, side %d\n", AM_CAT_NAMES[cat], i, side);
                    exit(1);
                }
            }
        }
    }
}

static uint64_t nanos(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static int compare(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void bench(const char *name, am_ui_t ui) {
    enum { WARMUP = 30, RUNS = 300 };
    uint64_t times[RUNS];
    uint32_t hash = 2166136261u;
    int move = !strcmp(name, "move"), scroll = !strcmp(name, "scroll");
    if (move || scroll) {
        if (move) ui.sub_row[ui.cat] = 0;
        memset(frame, 0, sizeof frame);
        draw(&ui);
    }
    for (int i = -WARMUP; i < RUNS; ++i) {
        int previous = ui.sub_row[ui.cat];
        if (move || scroll || !strcmp(name, "analog"))
            am_input(&ui, &settings, &status, i % 2 ? TG_KEY_UP_CODE : TG_KEY_DOWN_CODE, 1000, 1);
        if (!move && !scroll) memset(frame, 0, sizeof frame);
        uint64_t start = nanos();
        if (move || scroll) am_draw_rows(frame, AM_FRAME_W, &theme, &settings, &status, &ui, previous);
        else draw(&ui);
        uint64_t elapsed = nanos() - start;
        if (i >= 0) times[i] = elapsed;
        // Fingerprint both cursor positions outside the timed section.
        if (i == 0 || i == 1)
            for (size_t j = 0; j < sizeof frame / sizeof *frame; ++j)
                hash = (hash ^ frame[j]) * 16777619u;
    }
    qsort(times, RUNS, sizeof *times, compare);
    printf("%s median=%.1fus p95=%.1fus checksum=%08x\n", name,
           (times[RUNS/2 - 1] + times[RUNS/2]) / 2000.0, times[RUNS*95/100 - 1] / 1000.0, hash);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const char *path = "mods/analog/n3/analog-n3/mods/mods/analog-menu/themes/twglass/theme.json";
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    char json[8192];
    size_t n = fread(json, 1, sizeof json, f);
    int failed = ferror(f);
    fclose(f);
    if (failed || !n || n == sizeof json) return 1;
    json[n] = 0;
    if (am_theme_parse(json, &theme)) return 1;
    am_settings_defaults(&settings);
    am_status_defaults(&status);
    settings.mode = settings.startup = status.link = status.has_perf = 1;
    settings.antenna = 5;
    status.fps = 50;
    status.signal_db = -58;
    status.temp_c = 46;
    int benchmark = !strcmp(argv[1], "bench"), verify = !strcmp(argv[1], "check");
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; ++i) {
        if (verify) check(scene(scenes[i]));
        else if (benchmark) bench(scenes[i], scene(scenes[i]));
        else if (!strcmp(argv[1], scenes[i])) {
            am_ui_t ui = scene(scenes[i]);
            draw(&ui);
            return fwrite(frame, sizeof frame, 1, stdout) != 1;
        }
    }
    if (verify) {
        check_moves();
        am_status_parse("die=Sparrow2-Analog-RX\nlink=1\narmed=0\nrecording=0\nfour_capable=1\n", &status);
        am_ui_t four = scene("picker");
        four.sub_row[four.cat] = row(AM_CAT_ANALOG, R_ANTENNA);
        four.pick_idx = am_ant_val_to_pick(9);
        assert(am_input(&four, &settings, &status, TG_KEY_OK_CODE, am_now_ms(), 1) == AM_RES_NONE);
        assert(four.confirm_until && am_text_w(four.toast, 2) <= AM_SUB_W - 56);
        check(four);
        settings.mode = 0;
        am_status_parse("die=Stock-O4-Digital\nhdz_standalone=1\nlink=0\narmed=0\nrecording=0\n", &status);
        am_ui_t start = scene("mods");
        start.sub_row[start.cat] = row(AM_CAT_MODS, R_START_HDZERO);
        check(start);
        assert(am_input(&start, &settings, &status, TG_KEY_OK_CODE, am_now_ms(), 1) == AM_RES_NONE);
        assert(start.confirm_until && am_text_w(start.toast, 2) <= AM_SUB_W - 56);
        check(start);
        am_status_parse("die=Stock-O4-Digital\nhdz_standalone=1\navatar_available=1\nlink=0\narmed=0\nrecording=0\n", &status);
        start = scene("mods");
        start.sub_row[start.cat] = row(AM_CAT_MODS, R_START_AVATAR);
        check(start);
    }
    if (benchmark) {
        bench("move", scene("analog"));
        bench("scroll", scene("analog"));
    }
    return benchmark || verify ? 0 : 2;
}
