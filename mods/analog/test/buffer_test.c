// SPDX-License-Identifier: AGPL-3.0-or-later
/* Drive the real scaler one wake at a time, with a display that runs out of buffers. */
#include <assert.h>
#include <pthread.h>
static int advance(pthread_cond_t *, pthread_mutex_t *);
#define pthread_cond_wait advance
static int viewer_main(int, char **) __attribute__((unused));
#define main viewer_main
#include "../view/view.c"
#undef main
#undef pthread_cond_wait

static uint8_t pixels[PIC_W * PIC_H * 3 / 2];
static screen_buf_t buf = { pixels, pixels + PIC_W * PIC_H, PIC_W };
static int available, attempts, pushed;

static int advance(pthread_cond_t *cv, pthread_mutex_t *mu) {
    assert(cv == &P.cv && mu == &P.mu);
    if (P.taken == P.begun) P.quit = 1;
    else if (P.lines[0] < 240) P.lines[0] += 60;
    else P.state[0] = SHOW;
    return 0;
}

uint64_t now_us(void) { return 0; }
screen_buf_t *screen_get(void) { return ++attempts >= available ? &buf : NULL; }
screen_buf_t *screen_front(void) { return NULL; }
void screen_rows(screen_buf_t *b, int first, int end) { (void)b; (void)first; (void)end; abort(); }
void screen_put_back(screen_buf_t *b) { (void)b; abort(); }
int screen_push(screen_buf_t *b) { assert(b == &buf); pushed++; return 0; }

static void run(int ready, int expect) {
    P.quit = P.taken = P.lines[0] = pushed = attempts = 0;
    P.begun = 1; P.state[0] = GROWING;
    available = ready;
    memset(pixels, 0, sizeof pixels);
    scaler(NULL);
    const output_t out = output_take();
    assert(P.taken == 1 && pushed == expect && out.shown == (unsigned)expect);
    assert(out.no_buffer == (unsigned)!expect);
    assert(out.recovered == (unsigned)(expect && ready > 1));
    assert(attempts == (ready > 5 ? 5 : ready));
    if (expect) {
        for (int i = 0; i < PIC_W * PIC_H; i++) assert(pixels[i] == 92);
        for (size_t i = PIC_W * PIC_H; i < sizeof pixels; i++) assert(pixels[i] == 128);
    }
}

int main(void) {
    picture_init();
    g_calm = 0;
    P.f[0].h = 240;
    memset(P.f[0].y, 92, sizeof P.f[0].y);
    memset(P.f[0].c, 128, sizeof P.f[0].c);
    run(1, 1);  /* already free */
    run(3, 1);  /* free halfway through */
    run(5, 1);  /* free only when the field ends */
    run(6, 0);  /* never free */
    G.on = G.p.set = g_follow = 1;
    run(1, 1);  /* no front buffer yet: submit a whole field */
    return 0;
}
