// SPDX-License-Identifier: AGPL-3.0-or-later
#include "n3_four.h"
#include "view/radio.h"
#include "view/load.h"
#include "n3_iq_fm.h"
#include <string.h>

#if TG_TUNE_LAYOUT != 2 || TG_ANTS_MASK != 15 || !TG_CAPS_CP || !TG_FOUR_ENABLE || TG_CAPS_HEADBAND
#error Expected the N3 four-input receiver contract
#endif

/* One CP-combined USB piece at a time, directly on the receiver thread.
 * Never enqueue raw IQ8X4 or allocate in the callback. */
static n3_iq_fm_t filter;
static _Alignas(16) int8_t fm[IQP_SMALL_N];
static n3_four_sink push;
static int owned, opened;
static volatile int stop;
static unsigned run, next, seen;
static uint16_t next_seq;
static unsigned mask, gaps, debt;
static const char *failed;
static uint64_t start, last;

#define LONGEST_HOLE (RADIO_RATE / 60)  /* a field: beyond it the decoder has to lock anew anyway */

static void fail_stream(const char *why)
{
    __atomic_store_n(&mask, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&failed, why, __ATOMIC_RELEASE);
}

const char *n3_four_error(void)
{
    const char *why = __atomic_load_n(&failed, __ATOMIC_ACQUIRE);
    return why ? why : "the radio did not start";
}

static void receive(radio_frame_t *f)
{
    if (__atomic_load_n(&failed, __ATOMIC_ACQUIRE)) return;
    if (!f || !f->body || f->u.h.magic != IQP_MAGIC ||
        (f->u.h.fmt & IQP_FMT_MASK) != IQP_FMT_IQ8_MRC4 || f->u.h.n != IQP_SMALL_N) {
        fail_stream("unexpected data");
        return;
    }
    uint32_t power[4];
    memcpy(power, f->body, sizeof power);
    unsigned live = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (IQP_IQ8_MRC4_POWER(power[i])) live |= 1u << i;
    const unsigned up = IQP_IQ8_MRC4_UP(power[0]);
    if (live != RADIO_ALL || up > 3) {
        /* The first power window may be empty. Never keep an old FOUR
         * indication, or feed a partial window to the video decoder. */
        if ((seen && f->run == run) || up > 3) fail_stream(up > 3 ? "unexpected data" : "an antenna went silent");
        return;
    }
    if (seen && (f->run != run || f->pos != next || f->u.h.seq != next_seq || f->u.h.lost)) {
        __atomic_add_fetch(&gaps, 1, __ATOMIC_RELAXED);
        /* A loss costs the lines it hit. Above some 15 a second two antennas give the better picture. */
        if ((debt += 512) > 8192) {
            fail_stream("samples lost");
            return;
        }
        n3_iq_fm_reset(&filter);
        const uint32_t hole = f->run == run ? f->pos - next : 0;
        if (hole && hole <= LONGEST_HOLE) push(NULL, hole, f->u.h.peak, f->gain, f->t_us);
    } else if (debt) debt--;
    seen = 1;
    run = f->run;
    next_seq = (uint16_t)(f->u.h.seq + 1u);
    next = f->pos + IQP_SMALL_N;
    const int8_t *iq = (const int8_t *)(f->body + IQP_IQ8_MRC4_PRELUDE);
    if (n3_iq_fm_process(&filter, iq, IQP_SMALL_N, up, fm) != 0) {
        fail_stream("unexpected data");
        return;
    }
    push((const unsigned char *)fm, IQP_SMALL_N, f->u.h.peak, f->gain, f->t_us);
    __atomic_store_n(&last, f->t_us, __ATOMIC_RELEASE);
    __atomic_store_n(&mask, live, __ATOMIC_RELEASE);
}

unsigned n3_four_mask(void)
{
    return __atomic_load_n(&failed, __ATOMIC_ACQUIRE) ? 0 : __atomic_load_n(&mask, __ATOMIC_ACQUIRE);
}
unsigned n3_four_gaps(void) { return __atomic_load_n(&gaps, __ATOMIC_RELAXED); }

int n3_four_poll(void)
{
    if (!opened || __atomic_load_n(&failed, __ATOMIC_ACQUIRE)) return -1;
    uint64_t t = __atomic_load_n(&last, __ATOMIC_ACQUIRE);
    uint64_t age = now_us() - (t ? t : start);
    if (!radio_small() || age >= (t ? N3_FOUR_STALL_MS : RADIO_START_MS) * 1000ULL) {
        fail_stream("the stream stopped");
        return -1;
    }
    return n3_four_mask() == RADIO_ALL;
}

int n3_four_retune(unsigned mhz, int wide)
{
    if (!opened) return -1;
    radio_stop();
    __atomic_store_n(&mask, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&gaps, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&failed, NULL, __ATOMIC_RELEASE);
    seen = debt = 0;
    last = 0;
    n3_iq_fm_reset(&filter);
    radio_gain(20); /* upstream GAIN_FAST_START */
    if (radio_tune((int)mhz) < 0) return -1;
    const uint32_t flags = (wide ? RADIO_FLAGS_20 : RADIO_FLAGS) |
        IQP_F_FOUR | IQP_F_CP_OFFLOAD | IQP_F_FAST_GAIN;
    start = now_us();
    radio_direct(receive);
    if (radio_start(RADIO_ALL, flags) < 0 || !radio_small()) return -1;
    return 0;
}

int n3_four_open(unsigned mhz, int wide, n3_four_sink sink)
{
    if (owned || !sink) return -1;
    owned = 1;
    push = sink;
    stop = 0;
    if (radio_load(N3_FOUR_IMAGE, &stop) < 0 || radio_open() < 0) return -1;
    opened = 1;
    n3_iq_fm_init(&filter);
    return n3_four_retune(mhz, wide);
}

int n3_four_close(void)
{
    if (!owned) return 0;
    stop = 1;
    if (opened) {
        radio_close();
        radio_direct(NULL);
    }
    __atomic_store_n(&mask, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&gaps, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&failed, NULL, __ATOMIC_RELEASE);
    opened = owned = 0;
    return radio_stock(1);
}
