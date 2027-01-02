// SPDX-License-Identifier: AGPL-3.0-or-later
// The menu over DJI's screen (analog_menu.c comes before this file): one sheet for display-hook,
// again only when the menu has changed, none under live video. And DJI's own picture in Night's colours.
#include <assert.h>

static uint32_t surface[AM_FRAME_W * AM_FRAME_H], once[AM_FRAME_W * AM_FRAME_H];
static odji_sheet_t shown;
static int calls;

int odji_display_hook_sheet(int which, const odji_sheet_t *sheet, const uint8_t *changed)
{
    assert(which == ODJI_SHEET_MENU && !changed && !pthread_mutex_trylock(&g_state_mtx));       /* it takes that lock */
    pthread_mutex_unlock(&g_state_mtx);
    shown = sheet ? *sheet : (odji_sheet_t){ 0 };
    calls++;
    return 0;
}
uint32_t *odji_display_hook_get_active_surface(void) { return surface; }
void odji_display_hook_set_pre_push(void (*cb)(void)) { assert(cb == am_pre_push); }

static void paint(int on, int again)
{
    const int before = calls;
    am_paint(on);
    assert(calls == before + again);
}

/* The sheet's rows add what the menu adds to a whole picture, and nothing beside the sheet. */
static void rows(void)
{
    static uint32_t whole[AM_FRAME_W * AM_FRAME_H], ours[AM_FRAME_W * AM_FRAME_H];
    int drawn = 0;
    for (int i = 0; i < AM_FRAME_W * AM_FRAME_H; i++) whole[i] = ours[i] = 0xff203040u + (uint32_t)i % 97;
    for (int y = shown.y; y < shown.y + shown.h; y++) shown.row(ours + (size_t)y * AM_FRAME_W, y);
    assert(odji_analog_menu_composite(whole, AM_FRAME_W));      /* last: this one brings the layer up to date itself */
    assert(!memcmp(ours, whole, sizeof ours));
    for (int i = 0; i < AM_FRAME_W * AM_FRAME_H; i++) {
        if (ours[i] == 0xff203040u + (uint32_t)i % 97) continue;
        assert(i % AM_FRAME_W >= shown.x && i % AM_FRAME_W < shown.x + shown.w);
        drawn++;
    }
    assert(drawn > 100000);
}

static void avatar_dispatch(void)
{
    const char *idle = "avatar_available=1\ndie=Stock-O4-Digital\nlink=0\narmed=0\nrecording=0\n";
    const struct timespec old[2] = {{1, 0}, {1, 0}};
    am_write_atomic(AM_STATUS, idle);
    assert(!utimensat(AT_FDCWD, AM_STATUS, old, 0));
    am_handle_result(AM_RES_START_AVATAR);
    assert(access(AM_CMD_FILE, F_OK));
    am_write_atomic(AM_STATUS, idle);
    const char *busy[] = { AM_MUSIC_ON, LIVE, AM_RF_POPUP };
    for (size_t i = 0; i < sizeof busy / sizeof *busy; i++) {
        am_write_atomic(busy[i], "");
        am_handle_result(AM_RES_START_AVATAR);
        assert(access(AM_CMD_FILE, F_OK));
        if (!i) {
            odji_analog_menu_open(TG_KEY_OK_CODE);
            assert(access(AM_FLAG_ON, F_OK));
        }
        assert(!unlink(busy[i]));
    }
    odji_analog_menu_open(TG_KEY_LEFT_CODE);
    assert(!access(AM_FLAG_ON, F_OK));
    am_handle_result(AM_RES_START_AVATAR);
    char text[64];
    assert(am_read_file(AM_CMD_FILE, text, sizeof text) > 0 && !strcmp(text, "avatar-start\n"));
    assert(access(AM_FLAG_ON, F_OK));
    unlink(AM_CMD_FILE);
    unlink(AM_STATUS);
}

int main(void)
{
    g_canvas = calloc((size_t)AM_FRAME_W * AM_FRAME_H, sizeof *g_canvas);
    am_theme_defaults(&g_theme);
    am_settings_defaults(&g_set);
    am_status_defaults(&g_st);
    avatar_dispatch();
    assert(!am_register_pre_push());
    g_ui = (am_ui_t){ .cat = AM_CAT_MODS, .depth = AM_DEPTH_SUB };
    g_on = 1;
    g_menu_rev = 1;
    paint(1, 1);
    rows();
    paint(1, 0);                                /* nothing new: nothing for the display to do */
    g_ui.sub_row[AM_CAT_MODS]++;
    g_menu_rev++;
    paint(1, 1);
    rows();

    const int live = open(LIVE, O_CREAT | O_WRONLY, 0600);
    assert(live >= 0 && !close(live));
    paint(1, 1);
    assert(!shown.row);                         /* sdr-view lays it over its picture itself */
    paint(1, 0);
    assert(!unlink(LIVE));
    paint(1, 1);
    assert(shown.row);
    paint(0, 1);
    assert(!shown.row);
    paint(0, 0);

    /* Menu closed. DJI's UI draws only a part of its screen, the rest has these colours already. */
    g_on = 0;
    for (int i = 0; i < AM_FRAME_W * AM_FRAME_H; i++) surface[i] = 0xff000000u | (uint32_t)i * 2654435761u >> 8;
    memcpy(once, surface, sizeof once);
    g_set.night_stock_ui = 0;
    am_pre_push();
    assert(!memcmp(once, surface, sizeof once));
    g_set.night_stock_ui = 1;
    am_pre_push();
    assert(memcmp(once, surface, sizeof once));
    memcpy(once, surface, sizeof once);
    am_pre_push();
    assert(!memcmp(once, surface, sizeof once));
    return 0;
}
