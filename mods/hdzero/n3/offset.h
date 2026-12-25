// SPDX-License-Identifier: AGPL-3.0-or-later
// N3's radio sets its DC correction anew every millisecond (docs/safety.md,
// 2026-12-25). For 32 pairs the correction is off. Then it takes their mean
// away, follows the signal for 1,920 pairs and stands still until the next
// window. The mean of 32 pairs of HDZero is mostly picture, so an offset about
// 20 dB below the signal remains, a new one every millisecond. It covers some
// ten of the carriers, which show as speckles. In the window the radio's raw
// offset shows, which can be stronger than the signal. dc_t finds the window's
// place, measures each offset where it stands still and works back from there.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "resample8.h"

enum {
    DC_MS = 15360, DC_OFF = 32, DC_MOVES = 1920,        // pairs
    DC_GROUP = 8, DC_GROUPS = RS8_PAIRS / DC_GROUP,     // means are kept in steps of eight pairs
    DC_PACKETS = 8, DC_HELD = 3,                        // a packet waits for the next three: 0.8 ms
    DC_SUMS = 8192, DC_SIDE = 64, DC_LOOKS = 32, DC_FINE = 16,
};
// How fast the offset follows. Half of it changes nothing, twice as much costs up to 0.3 dB of EVM.
#define DC_RATE (1.0f / 4096)

typedef struct {
    rs8_t rs;
    int8_t raw[DC_PACKETS][2 * RS8_PAIRS];
    uint8_t shift[DC_PACKETS];
    int64_t in, out;                        // packets
    uint32_t sum[DC_SUMS][2];               // of all pairs before a group, modulo 2^32
    float match[DC_MS / DC_GROUP];          // how much each place looks like the window; then dc_fine's sums
    int looks, locked;                      // 1: found to a group, 2: to a pair
    int64_t next, window;                   // the group to look at next, the pair where a window begins
    float mean[2], still[2];                // while searching; where this one stands still
    float seen;
    unsigned means;
} dc_t;

static void dc_init(dc_t *d) {
    memset(d, 0, sizeof *d);
    rs8_init(&d->rs);
}

// The sum and the mean between two groups, in the radio's steps.
static inline float dc_sum(const dc_t *d, int64_t a, int64_t b, int i) {
    return (float)(int32_t)(d->sum[b % DC_SUMS][i] - d->sum[a % DC_SUMS][i]);
}
// How far the mean of a place's 32 pairs lies from that of what follows, squared.
// The window differs by the radio's raw offset and by the signal's mean twice, as
// the radio takes it away behind. Any other place differs by the signal's mean once.
static inline float dc_match(const dc_t *d, const float *window, int64_t after) {
    float m = 0;
    for (int i = 0; i < 2; ++i) {
        const float v = window[i] / DC_OFF - dc_sum(d, after, after + DC_SIDE, i) / (DC_SIDE * DC_GROUP);
        m += v * v;
    }
    return m;
}
// The same for a place on a group.
static inline float dc_place(const dc_t *d, int64_t at) {
    const float w[2] = { dc_sum(d, at, at + DC_OFF / DC_GROUP, 0), dc_sum(d, at, at + DC_OFF / DC_GROUP, 1) };
    return dc_match(d, w, at + DC_OFF / DC_GROUP);
}
static inline float dc_pair(const dc_t *d, int64_t at, int i) {
    const unsigned p = (unsigned)(at / RS8_PAIRS % DC_PACKETS), s = 1u << d->shift[p];
    return (float)(d->raw[p][2 * (at % RS8_PAIRS) + i] * (int)s) + (float)s / 2;  // the radio rounds down
}

// The place to a pair. What the radio took away and what it left add up to its raw
// offset, which only a step of the gain changes. For a place one pair beside the
// window the sum changes about twice as much from one millisecond to the next.
static void dc_fine(dc_t *d) {
    enum { N = DC_MS / DC_GROUP, PLACES = 2 * DC_FINE + 1 };
    const int64_t moves = d->next + (DC_OFF + DC_FINE) / DC_GROUP, still = moves + DC_MOVES / DC_GROUP;
    const int64_t end = d->next + N - DC_FINE / DC_GROUP;
    float w[2] = { 0, 0 }, left[2], *moved = d->match, *last = d->match + PLACES;
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < DC_OFF; ++k) w[i] += dc_pair(d, d->next * DC_GROUP - DC_FINE + k, i);
        left[i] = dc_sum(d, still, end, i) / (float)((end - still) * DC_GROUP) + DC_RATE * dc_sum(d, moves, still, i);
    }
    for (int j = 0; j < PLACES; ++j) {
        const int64_t at = d->next * DC_GROUP - DC_FINE + j;
        if (j == DC_FINE) d->seen += dc_match(d, w, moves) - 2 * dc_place(d, d->next + N / 2);
        for (int i = 0; i < 2; ++i) {
            const float raw = w[i] / DC_OFF + left[i], step = raw - last[2 * j + i];
            if (d->looks) moved[j] += step * step;
            last[2 * j + i] = raw;
            w[i] += dc_pair(d, at + DC_OFF, i) - dc_pair(d, at, i);
        }
    }
    d->next += N;
    if (++d->looks < DC_LOOKS) return;
    int best = 0;
    for (int j = 1; j < PLACES; ++j)
        if (moved[j] < moved[best]) best = j;
    d->window = d->next * DC_GROUP + best - DC_FINE;
    d->locked = 2;
}

// One millisecond's look for the window, to a group and then to a pair.
static void dc_look(dc_t *d) {
    enum { N = DC_MS / DC_GROUP };
    if (d->locked) { dc_fine(d); return; }
    for (int j = 0; j < N; ++j) d->match[j] += dc_place(d, d->next + j);
    d->next += N;
    if (++d->looks < DC_LOOKS) return;
    float sum = 0, square = 0;
    int at = 0;
    for (int j = 0; j < N; ++j) {
        sum += d->match[j] / N;
        square += d->match[j] * d->match[j] / N;
        if (d->match[j] > d->match[at]) at = j;
    }
    d->looks = 0;
    // Without the steps the highest place reached 4 times the spread, the window's 18 to 33.
    const float peak = d->match[at] - sum;
    if (peak * peak <= 100 * (square - sum * sum)) {
        for (int j = 0; j < N; ++j) d->match[j] /= 2;
        return;
    }
    d->locked = 1;
    d->next += at;
    d->seen = 0;
    memset(d->match, 0, sizeof d->match);
}

// Where the next packet's pairs go, before dc_put.
static int8_t *dc_slot(dc_t *d) { return d->raw[d->in % DC_PACKETS]; }

static void dc_put(dc_t *d, unsigned shift) {
    const int8_t *iq = dc_slot(d);
    d->shift[d->in % DC_PACKETS] = (uint8_t)shift;
    int64_t at = d->in++ * DC_GROUPS;
    uint32_t i = d->sum[at % DC_SUMS][0], q = d->sum[at % DC_SUMS][1];
    const int half = DC_GROUP << shift >> 1;
    for (int g = 0; g < DC_GROUPS; ++g, iq += 2 * DC_GROUP) {
        int si = 0, sq = 0;
        for (int k = 0; k < 2 * DC_GROUP; k += 2) { si += iq[k]; sq += iq[k + 1]; }
        ++at;
        d->sum[at % DC_SUMS][0] = i += (uint32_t)(si * (1 << shift) + half);
        d->sum[at % DC_SUMS][1] = q += (uint32_t)(sq * (1 << shift) + half);
    }
    if (d->next < DC_SIDE) d->next = DC_SIDE;
    // A look needs its millisecond and a side beyond it.
    while (d->locked < 2 && at >= d->next + DC_MS / DC_GROUP + 2 * DC_SIDE) dc_look(d);
}

// The next window: its offset where it stands still. The window's pairs lose their
// own mean, as the radio takes it from what follows: then both have the same offset,
// also right after a step of the gain. The pair behind them has half of it (measured).
static void dc_next(dc_t *d) {
    const int64_t still = (d->window + DC_OFF + DC_MOVES) / DC_GROUP + 2;
    int64_t end = (d->window + DC_MS) / DC_GROUP;
    if (end > d->in * DC_GROUPS) end = d->in * DC_GROUPS;
    if (end - still < DC_SIDE) return;      // the stream ends: go on with the last one
    float w[2] = { 0, 0 };
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < DC_OFF; ++k) w[i] += dc_pair(d, d->window + k, i);
        d->still[i] = dc_sum(d, still, end, i) / (float)((end - still) * DC_GROUP);
        for (int k = 0; k <= DC_OFF; ++k) {
            const int64_t at = d->window + k;
            const unsigned p = (unsigned)(at / RS8_PAIRS % DC_PACKETS);
            int8_t *v = &d->raw[p][2 * (at % RS8_PAIRS) + i];
            const long less = *v - lrintf(w[i] / (float)((k < DC_OFF ? 1 : 2) * DC_OFF << d->shift[p]));
            *v = (int8_t)(less > 127 ? 127 : less < -128 ? -128 : less);
        }
    }
    // Half a millisecond from the window is what any other place shows.
    d->seen += dc_match(d, w, (d->window + DC_OFF) / DC_GROUP + 1) - d->seen / 64;
    d->seen -= 2 * dc_place(d, (d->window + DC_MS / 2) / DC_GROUP);
    if (d->seen < 0) {                      // look again
        d->locked = d->looks = 0;
        d->next = d->in * DC_GROUPS;
        memset(d->match, 0, sizeof d->match);
    }
}

// The oldest packet at 17 MS/s without its offset. Returns the count.
static size_t dc_get(dc_t *d, hdz_cf_t *out) {
    const int64_t slot = d->out % DC_PACKETS, a = d->out * RS8_PAIRS, b = a + RS8_PAIRS;
    // Where four outputs have their middle. Each lies in the middle of its eight pairs.
    const float step = 4.0f * RS8_DOWN / RS8_UP;
    const float first = (float)d->rs.from + ((float)d->rs.next + 1.5f) * RS8_DOWN / RS8_UP - (RS8_TAPS - 1) / 2.0f;
    hdz_cf_t off[RS8_OFFSETS];
    ++d->out;
    if (d->means < 64) ++d->means;
    for (int i = 0; i < 2; ++i)
        d->mean[i] += (dc_sum(d, a / DC_GROUP, b / DC_GROUP, i) / RS8_PAIRS - d->mean[i]) / (float)d->means;
    for (int64_t x = a, k = 0;;) {
        int64_t end = b;
        float o[2] = { d->mean[0], d->mean[1] };
        if (d->locked == 2) {
            while (d->window > x) d->window -= DC_MS;               // just found, further on
            while (d->window + DC_MS <= x) {
                d->window += DC_MS;
                if (d->window == x) dc_next(d);
            }
        }
        if (d->locked == 2) {
            const int64_t moves = d->window + DC_OFF, still = (moves + DC_MOVES) / DC_GROUP + 2;
            const int64_t g = (x > moves ? x : moves) / DC_GROUP;
            end = g < still ? (g + 1) * DC_GROUP : d->window + DC_MS;
            for (int i = 0; i < 2; ++i) o[i] = d->still[i] + (g < still ? DC_RATE * dc_sum(d, g, still, i) : 0);
        }
        int64_t stop = RS8_OFFSETS;
        if (end < b) {
            stop = (int64_t)ceilf(((float)(end - a) - first) / step);
            if (stop > RS8_OFFSETS) stop = RS8_OFFSETS;
        }
        for (; k < stop; ++k) off[k] = (hdz_cf_t){ o[0] / 32768, o[1] / 32768 };
        if (end >= b) break;
        x = end;
    }
    return rs8_process(&d->rs, d->raw[slot], d->shift[slot], off, out);
}
