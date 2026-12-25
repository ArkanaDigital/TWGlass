// SPDX-License-Identifier: AGPL-3.0-or-later
// DJI's idle manager as the N3's interface has it (01.00.0900), in seconds: 30 without a key, 10 more of its motion check,
// a warning for 60, then off. The motion check and the timers run in none of the other states.
#include <assert.h>
#include "../n3/analog-n3/mods/mods/input-guard/input_guard.c"

enum { ACTIVE, SCREENSAVER, SUSPENDING, BUSY, AWAY, WARNING, OFF };
static struct { int state, since, reason; } dji;

static void to(int state) { if (dji.state != state) { dji.state = state; dji.since = 0; } }

static void second(void)
{
    const int since = ++dji.since;
    if (dji.state == ACTIVE && since >= 30) to(SCREENSAVER);
    else if (dji.state == SCREENSAVER && since >= 10) to(WARNING);
    else if (dji.state == WARNING && since >= 60) to(OFF);
}

static void *get(void *object, void *class) { assert(object == &dji.since && class == &dji.reason); return &dji; }
static void *none(void *object, void *class) { (void)object; (void)class; return NULL; }
static int state(void *idle) { assert(idle == &dji); return dji.state; }
static int reason(void *idle) { assert(idle == &dji); return dji.reason | 0x5500; }     /* a bool: only the low byte counts */
static void busy(void *idle) { assert(idle == &dji && 0x77 >> dji.state & 1); to(BUSY); }
static void leave(void *idle) { assert(idle == &dji && dji.state == BUSY); to(ACTIVE); }

int main(void)
{
    ig_idle_t u = { &dji.since, &dji.reason, get, state, reason, busy, leave };
    int held = 0;
    for (int i = 0; i < 100; i++) { ig_stay_awake(&u, 0, &held); second(); }
    assert(dji.state == OFF);                       /* what a viewer saw: off after 100 s */
    ig_stay_awake(&u, 1, &held);
    assert(dji.state == OFF);                       /* too late: nothing stops a switch-off that has begun */

    for (int open = ACTIVE; open <= WARNING; open++) {      /* a view opened in any state, also over the warning */
        to(open);
        held = 0;
        for (int i = 0; i < 600; i++) { ig_stay_awake(&u, 1, &held); second(); assert(dji.state == BUSY); }
        ig_stay_awake(&u, 0, &held);
        assert(dji.state == ACTIVE);
        for (int i = 0; i < 100; i++) { ig_stay_awake(&u, 0, &held); second(); }
        assert(dji.state == OFF);                   /* DJI's own time again once it is closed */
    }

    to(ACTIVE);
    ig_stay_awake(&u, 1, &held);
    dji.reason = 1;                                 /* an aircraft links meanwhile */
    ig_stay_awake(&u, 0, &held);
    assert(dji.state == BUSY && !held);
    ig_stay_awake(&u, 0, &held);
    assert(dji.state == BUSY);

    to(WARNING);
    u.get = none;
    ig_stay_awake(&u, 1, &held);
    assert(dji.state == WARNING && !held);
    return 0;
}
