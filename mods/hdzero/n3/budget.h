// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>

// DJI's N3 kernel adds up the time of all real-time threads of a core. At
// 950 ms of a second it stops them and sends the busiest one signal 37
// (docs/safety.md, 2026-12-25). The sample threads of a core therefore share
// 60 ms of every 100 ms. The radio's USB reader and DJI's own threads need the
// rest of the second.
enum { RT_WINDOW_US = 100000, RT_SHARE_US = 60000 };

typedef struct { uint64_t last; int on; } rt_budget_t;

// `core` holds the window's number and the time its threads used, `cpu_us` the
// calling thread's own time. Returns whether it may run in real time.
static inline int rt_tick(rt_budget_t *b, uint64_t *core, uint64_t now_us, uint64_t cpu_us) {
    const uint64_t window = now_us / RT_WINDOW_US, ran = b->on ? cpu_us - b->last : 0;
    uint64_t old = __atomic_load_n(core, __ATOMIC_RELAXED), sum;
    b->last = cpu_us;
    do sum = (old >> 32 >= window ? old : window << 32) + ran;
    while (!__atomic_compare_exchange_n(core, &old, sum, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return (uint32_t)sum <= RT_SHARE_US;
}
