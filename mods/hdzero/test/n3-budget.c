// SPDX-License-Identifier: AGPL-3.0-or-later
// Two sample threads share a core, as the reader and the rotator do. They
// want all of it, as after a pause of the radio. The kernel counts real-time
// time per second of its own clock, whichever thread it belongs to.
#include <stdio.h>
#include <stdlib.h>
#include "budget.h"

static unsigned pick(unsigned n) {
    static uint32_t s = 1;
    s = s * 1664525u + 1013904223u;
    return (s >> 8) % n;
}

int main(void) {
    enum { SECONDS = 400 };
    static uint64_t rt[SECONDS + 1];
    uint64_t core = 0, cpu[2] = {0};
    rt_budget_t b[2] = {{0}};
    int turn = 0;
    for (uint64_t now = 777777; now < SECONDS * 1000000ull;) {
        // Every other second one of them is idle. It must not matter who runs.
        const int t = now / 1000000 % 2 ? turn : 0;
        b[t].on = rt_tick(&b[t], &core, now, cpu[t]);
        // A packet, and at times a search for the signal without a tick inside.
        const unsigned us = pick(50) ? 200 + pick(400) : 12000;
        if (b[t].on) rt[now / 1000000] += us;
        cpu[t] += us;
        now += us;
        turn ^= 1;
    }
    uint64_t most = 0, least = 1000000;
    for (int s = 1; s < SECONDS; ++s) {
        if (rt[s] > most) most = rt[s];
        if (rt[s] < least) least = rt[s];
    }
    printf("real time per second: %llu to %llu ms\n", (unsigned long long)least / 1000, (unsigned long long)most / 1000);
    // 250 ms of the second stay for other real-time threads. Less than half
    // of it would leave the samples to a busy goggles' leftovers.
    return most > 750000 || least < 500000;
}
