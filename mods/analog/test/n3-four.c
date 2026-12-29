// SPDX-License-Identifier: AGPL-3.0-or-later
/* Exercise the adapter with borrowed payloads, a fake clock and no device I/O. */
#include <assert.h>
#include <string.h>
#include "n3_four.h"
#include "radio.h"
#include "load.h"

enum fault { OK, LOAD, OPEN, TUNE, START, WHOLE, STOCK };
static enum fault fault;
static int opened, small, restores, mhz, gain;
static uint32_t flags;
static uint64_t clock_us = 1000000;
static void (*take)(radio_frame_t *);
static unsigned pushes;

uint64_t now_us(void) { return clock_us; }
int radio_load(const char *path, const volatile int *stop)
{
    assert(!opened && !*stop && !strcmp(path, N3_FOUR_IMAGE));
    return fault == LOAD ? -1 : 0;
}
int radio_open(void)
{
    if (fault == OPEN) return -1;
    opened = 1;
    return 0;
}
void radio_gain(int db) { gain = db; }
int radio_tune(int freq)
{
    assert(opened && !small);
    mhz = freq;
    return fault == TUNE ? -1 : 0;
}
void radio_direct(void (*cb)(radio_frame_t *)) { take = cb; }
int radio_start(int antennas, uint32_t requested)
{
    assert(opened && take && antennas == 15 && gain == 20);
    flags = requested;
    pushes = 0;
    if (fault == START) return -1;
    small = fault != WHOLE;
    return 0;
}
int radio_small(void) { return small; }
void radio_stop(void) { small = 0; }
void radio_close(void) { radio_stop(); opened = 0; }
int radio_stock(int wait)
{
    assert(wait && !opened && !take);
    restores++;
    return fault == STOCK ? -1 : 0;
}

static void sink(const unsigned char *out, unsigned n, unsigned peak, int db, unsigned long long arrival_us)
{
    assert(arrival_us == clock_us);
    assert(n == IQP_SMALL_N && peak == 1234 && db == -7);
    /* +45 degrees/sample. Only the first piece after each tune starts at zero. */
    if (!pushes) assert(out[0] == 0);
    for (unsigned i = pushes ? 0 : 8; i < n; i++) assert(out[i] >= 30 && out[i] <= 34);
    pushes++;
}

static radio_frame_t f;
static uint8_t body[IQP_IQ8_MRC4_PRELUDE + IQP_SMALL_N * 2];
static void frame(unsigned live, unsigned up)
{
    static const int8_t tone[] = {96,0, 68,68, 0,96, -68,68, -96,0, -68,-68, 0,-96, 68,-68};
    uint32_t power[] = {up << 24, 0xab000000, 0xcd000000, 0};
    for (unsigned i = 0; i < 4; i++) if (live & (1u << i)) power[i] |= i + 1;
    memcpy(body, power, sizeof power);
    for (unsigned i = 0; i < 2 * IQP_SMALL_N; i++) body[sizeof power + i] = tone[i % sizeof tone];
    f.t_us = clock_us += 131;
    f.body = body;
    f.gain = -7;
    f.run = 1;
    f.pos += IQP_SMALL_N;
    f.u.h = (struct iqp_frame_hdr){.magic = IQP_MAGIC, .seq = (uint16_t)(f.u.h.seq + 1u), .fmt = IQP_FMT_IQ8_MRC4,
                                   .n = IQP_SMALL_N, .peak = 1234};
}
static void begin(void)
{
    assert(n3_four_open(5800, 0, sink) == 0);
    assert(mhz == 5800 && flags == (RADIO_FLAGS | IQP_F_FOUR | IQP_F_CP_OFFLOAD | IQP_F_FAST_GAIN));
    assert(!n3_four_poll() && !n3_four_mask() && !n3_four_gaps());
}
static void active(void)
{
    frame(15, 2);
    take(&f);
    assert(pushes == 1 && n3_four_poll() == 1 && n3_four_mask() == 15);
}
static void finish(void)
{
    int before = restores;
    assert(n3_four_close() == (fault == STOCK ? -1 : 0));
    assert(n3_four_close() == 0 && restores == before + 1);
    assert(n3_four_poll() == -1 && !n3_four_mask() && !n3_four_gaps());
}

int main(void)
{
    assert(n3_four_open(5800, 0, NULL) == -1 && !restores);
    for (fault = LOAD; fault <= WHOLE; fault++) {
        assert(n3_four_open(5800, 0, sink) == -1);
        finish();
    }
    fault = OK;
    begin();
    assert(n3_four_open(5800, 0, sink) == -1);
    frame(13, 2); /* lane 1 has metadata but zero signal */
    take(&f);
    assert(!pushes && !n3_four_poll() && !n3_four_mask());
    f.pos = UINT32_MAX - IQP_SMALL_N;
    f.u.h.seq = UINT16_MAX - 1;
    active();
    frame(15, 2); /* 32-bit position wrapped, continuous phase */
    take(&f);
    assert(pushes == 2 && !n3_four_gaps() && n3_four_poll() == 1);
    assert(n3_four_retune(5760, 1) == 0 && !n3_four_poll() && !n3_four_mask());
    assert(mhz == 5760 && flags == (RADIO_FLAGS_20 | IQP_F_FOUR | IQP_F_CP_OFFLOAD | IQP_F_FAST_GAIN));
    active();
    clock_us += N3_FOUR_STALL_MS * 1000ULL - 1;
    assert(n3_four_poll() == 1);
    clock_us++;
    assert(n3_four_poll() == -1 && !n3_four_mask());
    finish();

    begin();
    clock_us += RADIO_START_MS * 1000ULL - 1;
    assert(n3_four_poll() == 0);
    clock_us++;
    assert(n3_four_poll() == -1 && !n3_four_mask());
    finish();

    /* Each error must stop delivery, including later apparently valid frames. */
    enum { POS, RUN, SEQ, DUP, LOST, PARTIAL, SHIFT, RAW, SHORT, MAGIC, EMPTY, END };
    for (int error = POS; error <= END; error++) {
        begin();
        active();
        frame(error == PARTIAL ? 11 : 15, error == SHIFT ? 4 : 2);
        switch (error) {
        case POS: f.pos++; break;
        case RUN: f.run++; break;
        case SEQ: f.u.h.seq++; break;
        case DUP: f.u.h.seq--; break;
        case LOST: f.u.h.lost = 1; break;
        case RAW: f.u.h.fmt = IQP_FMT_IQ8X4; break;
        case SHORT: f.u.h.n--; break;
        case MAGIC: f.u.h.magic = 0; break;
        case EMPTY: f.body = NULL; break;
        }
        take(error == END ? NULL : &f);
        assert(n3_four_poll() == -1 && !n3_four_mask());
        assert(n3_four_gaps() == (unsigned)(error <= LOST));
        frame(15, 2);
        take(&f);
        assert(pushes == 1 && !n3_four_mask());
        finish();
    }

    begin();
    active();
    small = 0; /* receiver fell back to whole frames */
    assert(n3_four_poll() == -1 && !n3_four_mask());
    fault = STOCK;
    finish();
    return 0;
}
