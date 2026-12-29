// SPDX-License-Identifier: AGPL-3.0-or-later
// DJI's own UI keeps drawing under our video. Nobody sees that, so it may only
// do so twice a second there, and at once again when the video stops or its menu opens.
// And what the PC mirror shows while the picture is on the layer below the UI.
#define ODJI_DISPLAY_HOOK_TEST 1
#include "../n3/analog-n3/mods/mods/display-hook/display_hook.c"
#include <assert.h>

static uint32_t pixels[2][16];
static int frames[2];
static volatile int playing = 1;

static volatile int dji_menu;
int odji_ui_theirs(void) { return dji_menu; }    /* input-guard */

static int shown(void *h, int plane, void *buf) { (void)h; (void)plane; (void)buf; return 0; }

static void *video(void *arg)
{
    while (playing) { assert(!odji_display_hook_push_flip(NULL, NULL)); usleep(16000); }
    return arg;
}

/* Draws of the stock UI within that time. Each takes 5 ms and is then pushed. */
static int draws(uint64_t us)
{
    int n = 0;
    for (const uint64_t end = dh_now_us() + us; dh_now_us() < end; n++) {
        const int back = g_last_buf == &frames[0];
        dh_ew_begin(pixels[back]);
        assert(g_ew_draw_buf == &frames[back] && g_last_buf != &frames[back]);
        usleep(5000);
        dh_ew_end(1);
        duss_hal_display_push_frame(frames, 0, &frames[back]);
    }
    return n;
}

static void mirror(void)
{
    enum { W = DH_FRAME_W, H = DH_FRAME_H, PIC_W = 1440, PIC_H = 960, STRIDE = 1536, LEFT = 240, TOP = 60 };
    static uint8_t px[STRIDE * PIC_H * 3 / 2], copy[DH_UNDER_CAP], jpeg[2][1 << 21];
    static uint32_t ui[W * H], flat[W * H];
    for (int y = 0; y < PIC_H; y++) for (int x = 0; x < STRIDE; x++) px[y * STRIDE + x] = (uint8_t)(x >= PIC_W ? 99 : 16 + (x + y) % 220);
    memset(px + STRIDE * PIC_H, 128, STRIDE * PIC_H / 2);
    for (int i = 0; i < W * H; i++) ui[i] = i % 7 < 4 ? 0 : i % 7 < 6 ? 0x80402000u : 0xff00ff00u;
    memcpy(flat, ui, sizeof ui);
    assert(!odji_display_hook_push_direct(4, &frames[0], px, PIC_W, PIC_H, STRIDE));
    mj_ctx_t mj;
    memset(&mj, 0, sizeof mj);
    const mj_under_t under = dh_copy_under(copy);
    assert(under.px == copy && !memcmp(copy, px, sizeof px));
    mj_lay_under(flat, W, H, 0, H, &under);
    for (int i = 0; i < W * H; i++) {
        const int x = i % W - LEFT, y = i / W - TOP, in = x >= 0 && x < PIC_W && y >= 0 && y < PIC_H;
        const int grey = in ? ((x + y) % 220 * 298 + 128) >> 8 : 0, l = grey > 255 ? 255 : grey, half = l * 127 / 255;
        const uint32_t want = !in || ui[i] >> 24 == 255 ? ui[i] : !ui[i] ? 0xff000000u | (uint32_t)l * 0x10101u :
                              0xff000000u | (uint32_t)(0x40 + half) << 16 | (uint32_t)(0x20 + half) << 8 | (uint32_t)half;
        assert(flat[i] == want);
    }
    for (int half = 0; half < 2; half++) {
        mj.under = under;
        const size_t n = mj_encode_argb(&mj, ui, W, H, half, 82, jpeg[0], sizeof jpeg[0]);
        mj.under.px = NULL;
        assert(n > 1000 && n == mj_encode_argb(&mj, flat, W, H, half, 82, jpeg[1], sizeof jpeg[1]) && !memcmp(jpeg[0], jpeg[1], n));
    }
    assert(!odji_display_hook_push_direct(4, NULL, NULL, 0, 0, 0) && !dh_copy_under(copy).px);
}

/* The presenter paints the next pictures while the mirror copies one, and may give the layer back
 * at any time. What the mirror gets is one whole picture all the same: here they have one shade. */
static void *copies(void *arg)
{
    static uint8_t copy[DH_UNDER_CAP];
    int *got = arg;
    for (const uint64_t end = dh_now_us() + 500000; dh_now_us() < end;) {
        const mj_under_t u = dh_copy_under(copy);
        if (!u.px) continue;
        assert(!memcmp(copy, copy + 1, (size_t)u.stride * u.h * 3 / 2 - 1));
        ++*got;
    }
    playing = 0;
    return NULL;
}
static void lent(void)
{
    enum { STRIDE = 1536, H = 1080, BUFS = 3 };
    static uint8_t px[BUFS][STRIDE * H * 3 / 2];
    int got = 0, last = -1;
    pthread_t thread;
    playing = 1;
    assert(!pthread_create(&thread, NULL, copies, &got));
    for (unsigned n = 0; playing; n++) {
        int i = 0;
        while (i == last || px[i] == odji_display_hook_held()) i++;
        memset(px[i], (int)(n % 250), sizeof px[i]);
        assert(i < BUFS && !odji_display_hook_push_direct(4, &frames[0], px[i], 1440, H, STRIDE));
        last = i;
        if (n % 10) continue;
        assert(!odji_display_hook_push_direct(4, NULL, NULL, 0, 0, 0));
        memset(px, 0xee, sizeof px);
    }
    pthread_join(thread, NULL);
    assert(got > 50 && !odji_display_hook_push_direct(4, NULL, NULL, 0, 0, 0));
    playing = 1;
}

int main(void)
{
    g_real = shown;
    for (int i = 0; i < 2; i++) g_buf_map[i] = (dh_buf_map_t){ &frames[i], pixels[i], i };
    g_buf_map_cnt = 2;
    duss_hal_display_push_frame(frames, 0, &frames[0]);
    mirror();
    lent();
    g_flip_us = 0;
    const int alone = draws(300000);

    pthread_t thread;
    assert(!pthread_create(&thread, NULL, video, NULL));
    usleep(50000);
    const unsigned long before = g_pushes;
    const int covered = draws(1600000);
    const unsigned long pictures = g_pushes - before;
    /* A menu of DJI's is open above the video: it draws as often as it likes. */
    dji_menu = 1;
    const int open = draws(1000000);
    dji_menu = 0;
    usleep(100000);
    playing = 0;
    pthread_join(thread, NULL);
    const uint64_t t0 = dh_now_us();
    draws(1);
    const uint64_t back = dh_now_us() - t0;
    printf("draws: %d in 0.3 s alone, %d in 1.6 s under %lu pictures, %d in 1 s with DJI's menu open, the next %lu ms after the video\n",
           alone, covered, pictures, open, (unsigned long)(back / 1000));
    assert(alone >= 20 && covered >= 3 && covered <= 5 && pictures >= 60 && open >= 15 && back < 200000);
    return 0;
}
