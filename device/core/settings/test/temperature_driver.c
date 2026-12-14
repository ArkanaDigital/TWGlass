/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#define main settings_main
#include "../settings.c"
#undef main

static char path[TGC_PATH_MAX];
static void feed(const char *report, int64_t now) {
    FILE *f = fopen(path, "a");
    assert(f && fputs(report, f) >= 0 && fclose(f) == 0);
    tg_temp_poll(&g_temps, path, now);
}

int main(void) {
    assert(getenv("TG_ROOT") && *getenv("TG_ROOT"));
    tgc_path(path, sizeof path, TG_PATH_BLACKBOX_LOG);
    feed("e3t_temperature_group,0<->950\n", 0);
    assert(tg_temp_primary(&g_temps) < 0); // Historical heat must not be displayed.
    feed("s2_temperature_group,\nunrelated <->999\nrf_temperature_group, <->NaN\n"
         "real_soc:85,temperature:9900\npanel_temperature: right:36.2\n"
         "e3t_temperature_group,0<->58", 2000);
    assert(tg_temp_primary(&g_temps) == TEMP_RIGHT);
    assert(!g_temps.sensor[TEMP_LEFT].c10);
    feed("0\ns2_temperature_group,0<->530\nrf_temperature_group,0<->480\n"
         "panel_temperature: left:35.1, right:36\nreal_soc:85,temperature:320\n", 4000);
    assert(tg_temp_primary(&g_temps) == TEMP_CPU);
    assert(g_temps.sensor[TEMP_CPU].c10 == 580);
    assert(g_temps.sensor[TEMP_LEFT].c10 == 351);
    console_t c = { .tab = TAB_HOME, .content = 1, .page = -1, .follow = -1 };
    frame_t frame;
    tg_ui *ui = render(NULL, &c, &frame);
    assert(ui && tg_ui_move(frame.it, frame.n, 0, 0) < 0);
    feed("e3t_temperature_group,0<->700\n", 6000);
    assert(g_temps.sensor[TEMP_CPU].level == TEMP_WARM);
    render(ui, &c, &frame);
    feed("real_soc:85,temperature:450\n", 8000);
    assert(tg_temp_primary(&g_temps) == TEMP_PACK);
    render(ui, &c, &frame);
    feed("real_soc:85,temperature:435\n", 10000);
    assert(g_temps.sensor[TEMP_PACK].level == TEMP_HOT);
    feed("real_soc:85,temperature:420\n", 12000);
    assert(g_temps.sensor[TEMP_PACK].level == TEMP_WARM);
    feed("real_soc:85,temperature:370\n", 20000);
    assert(g_temps.sensor[TEMP_PACK].level == TEMP_NORMAL);
    assert(!g_temps.sensor[TEMP_RADIO].c10 && g_temps.sensor[TEMP_CPU].c10);
    feed("unrelated event\n", 28000);
    feed("unrelated event\n", 36000);
    assert(tg_temp_primary(&g_temps) < 0);
    render(ui, &c, &frame);
    feed("panel_temperature: left:51\n", 38000);
    assert(g_temps.sensor[TEMP_LEFT].level == TEMP_HOT);
    assert(truncate(path, 0) == 0);
    tg_temp_poll(&g_temps, path, 40000);
    assert(tg_temp_primary(&g_temps) < 0);
    feed("rf_temperature_group,0<->899\n", 60000);
    assert(tg_temp_primary(&g_temps) < 0);  // Reader was paused.
    feed("s2_temperature_group,0<->799\n", 62000);
    assert(g_temps.sensor[TEMP_RADIO].level == TEMP_WARM);
    feed("s2_temperature_group,0<->800\n", 64000);
    assert(g_temps.sensor[TEMP_RADIO].level == TEMP_HOT);
    assert(unlink(path) == 0);
    tg_temp_poll(&g_temps, path, 66000);
    assert(tg_temp_primary(&g_temps) < 0);
    tg_ui_close(ui);
    return 0;
}
