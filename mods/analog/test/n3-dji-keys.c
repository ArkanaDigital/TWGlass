// SPDX-License-Identifier: AGPL-3.0-or-later
// DJI's own menus over our live picture on the N3: which key is whose, and when its UI is to be seen.
#include <assert.h>
#include "../n3/analog-n3/mods/mods/input-guard/input_guard.c"

enum { LEFT, UP, BACK, OK, OTHER = -1 };        /* IG_OURS' order; OTHER: DOWN, RIGHT and the rest */
static ig_over_t s;
static long now = 10000;

static void ui(int over, int home) { ig_over_tick(&s, over, home, now); }
static int press(int k) { return ig_over_key(&s, k, 1, now); }
static int release(int k) { return ig_over_key(&s, k, 0, now); }

/* DOWN at DJI's home opens its bar in the same round of its loop. */
static void open_menu(void)
{
    ui(1, 1);
    assert(press(OTHER));
    ui(1, 0);
    assert(s.shown && ig_over_theirs(&s, now));
    now += 300;
    assert(release(OTHER));
    ui(1, 0);
    assert(s.shown);
}

int main(void)
{
    /* Without a picture of ours below it, DJI's UI has every key. */
    for (int k = OTHER; k <= OK; k++) assert(press(k) && release(k));

    /* Over the picture LEFT, UP, Back and OK are ours, from the press to the release. */
    ui(1, 1);
    for (int k = LEFT; k <= OK; k++) assert(!press(k) && !release(k));
    assert(!s.shown && !ig_over_theirs(&s, now));

    /* In DJI's menu all of them are DJI's. */
    open_menu();
    for (int k = LEFT; k <= OK; k++) assert(press(k) && release(k));

    /* Back closes it. DJI gets that release too, but not the next press, and neither do we for half a second. */
    assert(press(BACK));
    ui(1, 1);
    assert(!s.shown);
    now += 80;
    assert(release(BACK) && !press(BACK) && ig_over_theirs(&s, now) && !release(BACK));
    now += 500;
    assert(!ig_over_theirs(&s, now) && !press(BACK) && !release(BACK));

    /* A key of ours held while the menu opens: its release is not DJI's. */
    assert(!press(LEFT));
    open_menu();
    assert(!release(LEFT));
    ui(1, 1);
    now += 1000;

    /* A dialog that DJI opens by itself stays below our HUD, with our keys ours, until DOWN or RIGHT. */
    ui(1, 0);
    assert(!s.shown && !ig_over_theirs(&s, now) && !press(OK) && !release(OK));
    now += 5000;
    ui(1, 0);
    assert(!s.shown && press(OTHER));
    ui(1, 0);
    assert(s.shown && press(OK) && release(OK));
    ui(1, 1);
    now += 1000;

    /* DJI's UI may take more than a second to open its bar. Until then the keys are DJI's already: DOWN, OK records. */
    assert(press(OTHER) && release(OTHER));
    ui(1, 1);
    now += 200;
    assert(!s.shown && ig_over_theirs(&s, now) && press(OK) && release(OK));
    now += 1300;
    ui(1, 0);
    assert(s.shown);
    ui(1, 1);
    now += 1000;

    /* A dialog that comes long after a DOWN that opened nothing stays below too, and our keys are ours again. */
    assert(press(OTHER) && release(OTHER));
    now += 3000;
    ui(1, 0);
    assert(!s.shown && !ig_over_theirs(&s, now) && !press(OK) && !release(OK));
    ui(1, 1);

    /* The video layer goes away while the menu is open, then the picture itself: DJI's UI has its keys back. */
    open_menu();
    ui(0, 0);
    assert(!s.shown && !ig_over_theirs(&s, now) && press(BACK) && release(BACK));
    ui(1, 1);
    assert(!press(UP));
    ui(0, 1);
    assert(!release(UP) && press(UP) && release(UP));

    /* A DOWN from before the picture asks for nothing above it. */
    assert(press(OTHER) && release(OTHER));
    ui(1, 1);
    assert(!ig_over_theirs(&s, now) && !press(LEFT) && !release(LEFT));
    return 0;
}
