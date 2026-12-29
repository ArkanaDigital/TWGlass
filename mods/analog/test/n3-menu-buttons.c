// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the N3 presenter with simulated joystick events and RF setup progress.
#define clock_gettime test_clock_gettime
#include "../n3/analog-n3/mods/mods/sdr-view/sdr_view.c"
#undef clock_gettime
#include <assert.h>

static int keys[2], opened, calls;
static long now = 10000, back, up, closed;
static int back_trig, in_menu, up_trig, live = 1, popup, menu, scan, dji;

int test_clock_gettime(clockid_t clock, struct timespec *ts)
{
    (void)clock;
    ts->tv_sec = now / 1000;
    ts->tv_nsec = now % 1000 * 1000000L;
    return 0;
}

static void record_open(int key)
{
    opened = key;
    calls++;
}

static void event(int code, int value)
{
    if (code) {
        struct sv_input_event ev = { .type = 1, .code = code, .value = value };
        assert(write(keys[1], &ev, sizeof ev) == sizeof ev);
    }
    sv_poll_buttons(keys, 1, &back, &back_trig, &in_menu, &up, &up_trig, live, popup, scan, menu, closed, dji);
}

static void transitions(void)
{
    /* The worker can draw into a compact card or directly onto a wider surface. */
    static uint32_t card[SV_POP_H][SV_POP_W];
    static uint32_t frame[SV_POP_H + 8][SV_POP_W + 8];
    sv_popup_t pop;
    assert(!sv_parse_popup("UNKNOWN|50|Title|Detail", &pop));
    assert(sv_parse_popup("SETUP|50|Starting Analog|Preparing the receiver|Analog FPV", &pop));
    sv_draw_popup(&card[0][0], SV_POP_W, SV_POP_H, &pop);
    sv_draw_popup(&frame[0][0], SV_POP_W + 8, SV_POP_H + 8, &pop);
    int ink = 0;
    for (int y = 0; y < SV_POP_H + 8; y++) {
        for (int x = 0; x < SV_POP_W + 8; x++) {
            int inside = y >= 4 && y < SV_POP_H + 4 && x >= 4 && x < SV_POP_W + 4;
            assert(frame[y][x] == (inside ? card[y-4][x-4] : 0));
            ink += frame[y][x] == AM_TEXT;
        }
    }
    assert(ink && card[0][0] == AM_ACCENT && card[0][6] == AM_GROUND);
    assert(card[230][SV_POP_W/2-1] == AM_ACCENT && card[230][SV_POP_W/2] == AM_LINE);
    assert(sv_parse_popup("REVERT|75|Returning to DJI|Starting the DJI O4 link|HDZero FPV\nof an earlier line\n", &pop));
    assert(!strcmp(pop.line1, "Returning to DJI") && !strcmp(pop.line2, "Starting the DJI O4 link"));
    assert(!strcmp(pop.title, "HDZero FPV"));
    static uint32_t analog[SV_POP_H][SV_POP_W];
    sv_popup_t other = pop;
    strcpy(other.title, "Analog FPV");
    sv_draw_popup(&analog[0][0], SV_POP_W, SV_POP_H, &other);
    sv_draw_popup(&card[0][0], SV_POP_W, SV_POP_H, &pop);
    assert(memcmp(analog, card, sizeof card));
    assert(card[230][SV_POP_W/2] == AM_ACCENT);
    assert(sv_parse_popup("DONE|103|Analog is ready|The receiver is already running", &pop));
    sv_draw_popup(&card[0][0], SV_POP_W, SV_POP_H, &pop);
    assert(pop.pct == 100 && card[0][0] == AM_GOOD && card[230][SV_POP_W-49] == AM_GOOD);
    assert(sv_parse_popup("ERROR|-15|Analog could not start|Returning to DJI video", &pop));
    sv_draw_popup(&card[0][0], SV_POP_W, SV_POP_H, &pop);
    assert(!pop.pct && card[0][0] == AM_ERROR && card[230][48] == AM_LINE);
}

static uint32_t screens[2][SV_FRAME_W * SV_FRAME_H];
static uint32_t *shown_screen(void) { return screens[1]; }

/* DJI's UI draws into two buffers in turn: the one not on display still has the menu that has just closed. */
static void covered_screen(void)
{
    const size_t at = SV_POP_Y * SV_FRAME_W + SV_POP_X;
    g_surfs[0] = screens[0];
    g_surfs[1] = screens[1];
    g_nsurf = 2;
    g_get_active_surf = shown_screen;
    screens[0][at] = 1;
    screens[1][at] = 2;
    sv_save_popup_bg();
    sv_save_video_bg();
    memset(screens, 0, sizeof screens);
    sv_restore_popup_bg();
    assert(screens[0][at] == 2 && screens[1][at] == 2);
    memset(screens, 0, sizeof screens);
    sv_restore_video_bg();
    assert(screens[0][at] == 2 && screens[1][at] == 2);
    sv_free_backups();
    g_nsurf = 0;
    g_get_active_surf = NULL;
}

int main(void)
{
    transitions();
    covered_screen();
    assert(pipe2(keys, O_NONBLOCK) == 0);
    g_menu_open = record_open;
    event(TG_KEY_UP_CODE, 1);
    now += 80;
    event(TG_KEY_UP_CODE, 0);
    assert(calls == 1 && opened == TG_KEY_UP_CODE);
    event(TG_KEY_UP_CODE, 1);
    now += 600;
    event(0, 0);
    event(TG_KEY_UP_CODE, 2);
    event(TG_KEY_UP_CODE, 0);
    assert(calls == 2 && opened == TG_KEY_LEFT_CODE);
    menu = 1;
    event(TG_KEY_UP_CODE, 1);
    event(TG_KEY_BACK_CODE, 1);
    menu = 0;
    now += 100;
    event(TG_KEY_UP_CODE, 0);
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 2);
    popup = 1;
    event(TG_KEY_UP_CODE, 1);
    popup = 0;
    event(TG_KEY_UP_CODE, 0);
    live = 0;
    event(TG_KEY_UP_CODE, 1);
    event(TG_KEY_UP_CODE, 0);
    event(TG_KEY_OK_CODE, 1);
    live = 1;
    closed = now;
    event(TG_KEY_OK_CODE, 1);
    assert(calls == 2);
    now += 500;
    event(TG_KEY_OK_CODE, 1);
    assert(calls == 3 && opened == TG_KEY_OK_CODE);
    event(TG_KEY_LEFT_CODE, 1);
    assert(calls == 4 && opened == TG_KEY_LEFT_CODE);
    event(TG_KEY_BACK_CODE, 1);
    now += 70;
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 5 && opened == TG_KEY_BACK_CODE);
    /* While waiting for the first frame, only forward short Back to the
     * menu callback. It decides whether the HDZero receiver is active. */
    live = 0;
    event(TG_KEY_BACK_CODE, 1);
    now += 70;
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 6 && opened == TG_KEY_BACK_CODE);
    menu = 1;
    event(TG_KEY_BACK_CODE, 1);
    menu = 0;
    now += 70;
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 6);
    scan = 1;
    event(TG_KEY_BACK_CODE, 1);
    now += 70;
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 7 && opened == ODJI_SCAN_BACK);
    popup = 1;
    event(TG_KEY_BACK_CODE, 1);
    now += 70;
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 7);
    popup = scan = 0;
    live = 1;
    now += 1000;

    /* A menu of DJI's is open over the picture, or has just closed: these keys and their releases are its own. */
    for (int held = 0; held < 2; held++) {
        dji = 1;
        event(TG_KEY_LEFT_CODE, 1);
        event(TG_KEY_OK_CODE, 1);
        event(TG_KEY_UP_CODE, 1);
        event(TG_KEY_BACK_CODE, 1);
        now += held ? 1300 : 70;
        event(0, 0);
        dji = 0;
        event(TG_KEY_UP_CODE, 0);
        event(TG_KEY_BACK_CODE, 0);
        assert(calls == 7);
    }
    /* Held from before it opened: nothing of ours comes up over it. */
    event(TG_KEY_UP_CODE, 1);
    event(TG_KEY_BACK_CODE, 1);
    dji = 1;
    now += 1300;
    event(0, 0);
    event(TG_KEY_UP_CODE, 0);
    event(TG_KEY_BACK_CODE, 0);
    assert(calls == 7);
    dji = 0;
    event(TG_KEY_LEFT_CODE, 1);
    assert(calls == 8 && opened == TG_KEY_LEFT_CODE);
    close(keys[0]);
    close(keys[1]);
    return 0;
}
