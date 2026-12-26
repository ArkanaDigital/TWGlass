// SPDX-License-Identifier: AGPL-3.0-or-later
// What add-ons lay over DJI's screen (display-hook's sheets), next to a model of what has to be
// seen: DJI's UI draws only what changed into two cached buffers in turn, the display reads a
// buffer's memory, live video flips. Every picture on the display must be DJI's own pixels with
// each sheet laid over them once, and DJI's UI must find its own pixels wherever it draws.
#define ODJI_DISPLAY_HOOK_TEST 1
#include "../n3/analog-n3/mods/mods/display-hook/display_hook.c"
#include <assert.h>

enum { W = DH_FRAME_W, H = DH_FRAME_H, N = W * H };
typedef struct { uint8_t head[0x20]; void *mem; } frame_t;      /* where display-hook looks for the memory */
static frame_t frames[2];
static uint32_t px[2][N], memory[2][N];                         /* as the processor sees a buffer, and as the display does */
static uint32_t own[2][N];                                      /* the model: without any sheet */
static odji_sheet_t over[ODJI_SHEETS];                          /* the model's sheets */
static uint32_t shade[ODJI_SHEETS][H];                          /* and their rows */
static int on_display, shown;

int duss_hal_mem_sync(void *mem, uint32_t flags)
{
    const int i = mem == px[1];
    assert(mem == px[i] && flags == 0x16u);
    memcpy(memory[i], px[i], sizeof memory[i]);
    return 0;
}

static int display(void *h, int plane, void *buf)
{
    (void)h; (void)plane;
    on_display = buf == &frames[1];
    shown++;
    return 0;
}

/* rand() takes other steps on another system */
static uint32_t some = 1;
static uint32_t chance(void) { some ^= some << 13; some ^= some >> 17; some ^= some << 5; return some; }
static int any(int n) { return (int)(chance() % (uint32_t)n); }

/* half clear, so that a second layer of it would be seen */
static uint32_t lay(uint32_t below, uint32_t s) { return ((below >> 1) & 0x7f7f7f7fu) + ((s >> 1) & 0x7f7f7f7fu); }
static void row(int which, uint32_t *line, int y)
{
    for (int x = over[which].x; x < over[which].x + over[which].w; x++) line[x] = lay(line[x], shade[which][y]);
}
static void menu(uint32_t *line, int y) { row(ODJI_SHEET_MENU, line, y); }
static void music(uint32_t *line, int y) { row(ODJI_SHEET_MUSIC, line, y); }

static void check(void)
{
    static uint32_t line[W];
    for (int y = 0; y < H; y++) {
        memcpy(line, own[on_display] + (size_t)y * W, sizeof line);
        for (int i = 0; i < ODJI_SHEETS; i++) if (over[i].row && y >= over[i].y && y < over[i].y + over[i].h) row(i, line, y);
        assert(!memcmp(line, memory[on_display] + (size_t)y * W, sizeof line));
    }
}


static void part(uint32_t *a, uint32_t *b, int x, int y, int w, int h, uint32_t colour)
{
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) a[j * W + i] = b[j * W + i] = colour;
}

/* DJI's UI draws a part of its screen and shows it. */
static void dji(void)
{
    const int back = g_last_buf == &frames[0], x = any(W - 1), y = any(H - 1);
    g_ew_begin_us = g_flip_us = g_switch_us = 0;                /* how long it waits: n3-display-hold.c */
    dh_ew_begin(px[back]);
    assert(g_last_buf != &frames[back] && !memcmp(px[back], own[back], sizeof own[back]));
    part(px[back], own[back], x, y, 1 + any(W - x), 1 + any(H - y), chance());
    dh_ew_end(1);
    memcpy(memory[back], px[back], sizeof px[back]);            /* its own write-back comes before its push */
    assert(!duss_hal_display_push_frame(frames, 0, &frames[back]));
}

static void picture(uint32_t *dst, int back, void *unused)
{
    (void)back; (void)unused;
    const int i = dst == px[1];
    part(px[i], own[i], 0, 100, W, 700, chance());
}

static void both(void *colour)
{
    for (int i = 0; i < 2; i++) {
        assert(!memcmp(px[i], own[i], sizeof own[i]));
        part(px[i], own[i], 200, 200, 900, 500, *(uint32_t *)colour);
    }
}

static void sheet(int which)
{
    static uint8_t changed[H];
    odji_sheet_t *s = &over[which];
    memset(changed, 0, sizeof changed);
    if (!s->row || !any(4)) {
        const int x = any(W - 1), y = any(H - 1), film = !any(4);
        const odji_sheet_t was = *s;
        *s = (odji_sheet_t){ film ? 0 : x, film ? 0 : y, film ? W : 1 + any(W - x), film ? H : 1 + any(H - y), which ? music : menu };
        for (int i = 0; i < H; i++) shade[which][i] = chance();
        memset(changed, !memcmp(&was, s, sizeof was), sizeof changed);      /* in another place all of it is new anyway */
    } else {
        for (int i = s->y; i < s->y + s->h; i++) if (!any(3)) { shade[which][i] = chance(); changed[i] = 1; }
    }
    assert(!odji_display_hook_sheet(which, s, changed));
}

int main(void)
{
    g_real = display;
    for (int i = 0; i < 2; i++) {
        frames[i].mem = px[i];
        g_buf_map[i] = (dh_buf_map_t){ &frames[i], px[i], i };
        for (int k = 0; k < N; k++) px[i][k] = own[i][k] = chance();
        memcpy(memory[i], px[i], sizeof px[i]);
    }
    g_buf_map_cnt = 2;
    assert(!duss_hal_display_push_frame(frames, 0, &frames[0]));
    int pushes = 0;
    for (int n = 0; n < 240; n++) {
        const int what = any(8);
        uint32_t colour = chance();
        const int was = shown;
        if (what < 3) dji();
        else if (what < 5) sheet(any(ODJI_SHEETS));
        else if (what == 5) {
            const int which = any(ODJI_SHEETS);
            over[which].row = NULL;
            assert(!odji_display_hook_sheet(which, NULL, NULL));
        } else if (what == 6) assert(!odji_display_hook_push_flip(picture, NULL));
        else assert(!odji_display_hook_push_sync(both, &colour));
        assert(shown > was);
        pushes += shown - was;
        check();
        if (dh_sheets_on()) continue;
        for (int i = 0; i < 2; i++) assert(!memcmp(px[i], own[i], sizeof own[i]));
        for (size_t i = 0; i < sizeof g_below / sizeof g_below[0]; i++) assert(!g_below[i].fb);     /* no memory is kept */
    }
    const odji_sheet_t off = { W - 1, 0, 2, 1, menu };
    assert(odji_display_hook_sheet(ODJI_SHEET_MENU, &off, NULL) == -1 && odji_display_hook_sheet(ODJI_SHEETS, NULL, NULL) == -1);
    printf("%d pictures on the display, each as it has to be\n", pushes);
    return 0;
}
