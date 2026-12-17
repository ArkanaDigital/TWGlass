// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "../view/hud.c"
#include "../view/settings.c"

static void config(hdz_settings_t *s, const char *contents) {
    FILE *f = fopen("test.conf", "w");
    assert(f && fputs(contents, f) >= 0 && fclose(f) == 0);
    hdz_settings_read("test.conf", s);
}

int main(void) {
    hdz_settings_t set;
    hdz_settings_read(NULL, &set);
    assert(set.shape == HDZ_SHAPE_43 && set.osd && set.diversity);
    assert(set.hud_side == G3H_SIDE_RIGHT && set.hud_vpos == HDZ_HUD_AUTO && set.hud_size == G3H_SIZE_MEDIUM);
    hud_in_t in = { .channel = "L4", .ants = 15, .ant_pwr = { 100, 10, 1, 0 },
                    .signal_db = -50, .evm_db_x10 = -190, .locked = 1, .video = 1, .bars_beside = 1 };
    hud_shown_t shown = { 0 };
    g3h_params_t p;
    hud_params(&in, &set, &shown, &p);
    assert(p.used == 15 && p.shown == 15 && p.is_4_3 && p.cvbs_ok && p.quality == 4);
    assert(!strcmp(p.channel, "L4") && p.bars[G3H_R0] == 4 && p.bars[G3H_R1] == 3);
    assert(p.bars[G3H_A2] == 2 && p.bars[G3H_A3] == 0);
    tg_temperatures temps = { 0 };
    tg_temp_line(&temps, TG_TEMP_CPU TG_TEMP_GROUP_KEY "820", 1);
    hud_temperature(&p, &temps);
    assert(!strcmp(p.sensor, "CPU") && p.degrees == 82 && p.heat == TEMP_HOT);
    g3h_update_cache(&g_cache, &p);
    hud_place(&g_cache, &set);
    assert(g_cache.main_valid && g_cache.main_x >= 1680 && g_cache.main_x + g_cache.main_w <= TG_SCREEN_W);
    config(&set, "picture_shape=Native 2x\r\nhud_side=Left\nhud_size=Extra large\n");
    assert(set.shape == HDZ_SHAPE_2X && set.hud_size == G3H_SIZE_XLARGE);
    in.ants = 12;
    memset(in.ant_pwr, 0, sizeof in.ant_pwr);
    hud_params(&in, &set, &shown, &p);
    assert(p.used == 3 && p.shown == 3 && p.bars[G3H_A2] == 4 && p.bars[G3H_A3] == 4);
    g3h_update_cache(&g_cache, &p);
    hud_place(&g_cache, &set);
    assert(g_cache.main_x >= 0 && g_cache.main_x + g_cache.main_w <= 240);
    config(&set, "picture_shape=16:9\nhud_side=Center\nhud_vpos=Bottom\nosd=0\ndiversity=Single (strongest)\n");
    assert(set.shape == HDZ_SHAPE_169 && !set.osd && !set.diversity);
    in.locked = 0;
    in.bars_beside = 0;
    hud_params(&in, &set, &shown, &p);
    assert(!p.cvbs_ok && !p.is_4_3 && !p.bars[G3H_A2] && !p.bars[G3H_A3]);
    g3h_update_cache(&g_cache, &p);
    hud_place(&g_cache, &set);
    assert(g_cache.main_x == (TG_SCREEN_W - g_cache.main_w) / 2 && g_cache.main_y > TG_SCREEN_H / 2);
    config(&set, "hud_side=Off\n");
    hud_params(&in, &set, &shown, &p);
    g3h_update_cache(&g_cache, &p);
    assert(!g_cache.main_valid);
}
