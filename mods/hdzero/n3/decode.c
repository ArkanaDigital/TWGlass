// SPDX-License-Identifier: AGPL-3.0-or-later
/* Time a recording before replay, or consume IQP from stdin or the N3 daemon. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "budget.h"
#include "card.h"
#include "decode.h"
#include "display.h"
#include "hdz_channels.h"
#include "hdz_frontend.h"
#include "hdz_hud.h"
#include "iq_pack.h"
#include "offset.h"
#include "osd.h"
#include "picture.h"
#include "probe.h"
#include "radio_iqp.h"
#include "s2_usb_proto.h"

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error HDZero recordings require a little-endian host
#endif

static uint8_t scratch[HDZ_MAX_W * HDZ_MAX_H * 3 / 2];
typedef enum { CS16, IQP, SYMBOLS } format_t;

// As on G3, keep only the newest complete picture behind the active one.
// The equalizer reuses both its mode and its cells after each callback.
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    picture_queue_t queue;
    struct { hdz_mode_t mode; hdz_osd_t osd; unsigned bars; uint64_t ready; size_t size; uint8_t cells[HDZ_MAX_STREAM]; } slot[PIC_SLOTS];
    int active, stop, noticed;  // noticed: the status screen is up
} picture_pipe_t;

typedef struct {
    decoder worker;
    const hdz_frontend_t *fe;
    picture_pipe_t *pictures;
    uint8_t *preview;
    hdz_mode_t first;
    unsigned frames, published, resets, packets, gaps, discarded, partial, notices, counted;
    unsigned scale[IQP_SHIFT_MAX_IQ88 + 1], levels;
    double level[2];
    uint64_t replaced;
    size_t pairs;
    hdz_n3_display_t display;
    uint64_t deadline, next, last_picture;
    int busy, stream, panel;
    unsigned mhz;  // the daemon's channel, 1 while it searches
    uint32_t card; // the header's word for the signal card (display.h)
    int seen;      // a picture came on this channel
} result_t;

// The kernel's totals per thread: time on a CPU and time runnable without one.
// They tell a decoder that needs more CPU from one kept off the cores.
enum { READER, TRACKER, ROTATOR, EQUALIZER, PRESENTER, ROLES };
static uint64_t thread_ns[ROLES][2];
static int frontend_tid[2];

static int own_tid(void) {
#ifdef __linux__
    return (int)syscall(SYS_gettid);
#else
    return 0;
#endif
}

// Each role is added by one thread at a time and read after that thread ended.
static void thread_cost(int role, int tid) {
    char path[48], line[64], *waited;
    snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
    FILE *f = tid ? fopen(path, "r") : NULL;
    if (!f) return;
    if (fgets(line, sizeof line, f)) {
        thread_ns[role][0] += strtoull(line, &waited, 10);
        thread_ns[role][1] += strtoull(waited, NULL, 10);
    }
    fclose(f);
}

// As on G3 the sample path runs ahead of the goggles' other programs and the
// pictures do not: short of CPU, show fewer frames instead of losing samples.
// At nice -15 each thread waited about as long for a CPU as it ran (N3 bench
// 2026-12-18, docs/safety.md). So each sample thread runs at SCHED_FIFO 2,
// below the radio's USB reader, while its core's share of real time lasts
// (budget.h), and at nice -20 until the next share.
static uint64_t core_rt[4];
static _Thread_local struct { rt_budget_t rt; uint64_t next; int core; } budget;
static int realtime;
static unsigned over_budget;

static uint64_t thread_cpu_us(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void sample_path(int role) {
    if (!realtime) return;
    // A thread started by a real-time one begins at nice 0 (SCHED_RESET_ON_FORK).
    setpriority(PRIO_PROCESS, 0, -20);
    // G3's layout: the frontend pins its rotator to core 3 and its equalizer
    // to core 2, and core 0 stays free for DJI's services and the pictures.
    // Unpinned, N3 showed 345 pictures in 8 s instead of 372 (bench 2026-12-18).
    budget.core = role == TRACKER ? 1 : role == EQUALIZER ? 2 : 3;
#ifdef __linux__
    if (role <= TRACKER) {
        cpu_set_t cs;
        CPU_ZERO(&cs);
        CPU_SET(budget.core, &cs);
        sched_setaffinity(0, sizeof cs, &cs);
    }
#endif
}

// Called from every loop of the sample path, the frontend's two included.
void hdz_n3_tick(void) {
    if (!budget.core) return;
    uint64_t now = hdz_mono_us();
    if (now < budget.next) return;
    budget.next = now + 2000u;
    int on = rt_tick(&budget.rt, &core_rt[budget.core], now, thread_cpu_us());
    if (on == budget.rt.on) return;
#ifdef __linux__
    struct sched_param sp = { .sched_priority = on ? 2 : 0 };
    // Without the right to do this the thread stays at nice -20.
    if (sched_setscheduler(0, (on ? SCHED_FIFO : SCHED_OTHER) | SCHED_RESET_ON_FORK, &sp)) return;
    budget.rt.on = on;
    if (!on) __atomic_fetch_add(&over_budget, 1, __ATOMIC_RELAXED);
#endif
}

// Called by the frontend's two threads as they start (hdzero.ts), with G3's
// core number: 3 for the rotator, 2 for the equalizer. The first tick raises
// the thread, after the frontend's own check for a priority to raise to 6.
void hdz_n3_thread(int core) {
    __atomic_store_n(&frontend_tid[core == 2], own_tid(), __ATOMIC_RELAXED);
    sample_path(core == 2 ? EQUALIZER : ROTATOR);
}

// onboard: the daemon feeds this program and closes its pipe to end it.
static int onboard, continuous, requested_stop, disconnected;
static int finished(const result_t *r) {
    return hdz_stop || __atomic_load_n(&disconnected, __ATOMIC_RELAXED) || (r->deadline && hdz_mono_us() >= r->deadline) ||
           __atomic_load_n(&r->busy, __ATOMIC_RELAXED);
}

// Only the reader checks the controller, including during RF setup. Each
// invocation gets its own working directory, so a late Stop cannot cancel
// a new session. A closed ADB output must also release the receiver.
static int controller_gone(uint64_t now) {
    static uint64_t next;
    if (!continuous || now < next) return 0;
    next = now + N3_IDLE_MS * 1000u;
    struct pollfd out = { .fd = STDOUT_FILENO };
    requested_stop = access(N3_STOP_FILE, F_OK) == 0;
    if (!requested_stop && poll(&out, 1, 0) <= 0) return 0;
    __atomic_store_n(&disconnected, 1, __ATOMIC_RELAXED);
    return 1;
}

// Only the owner of the display may close it.
static void release_picture(result_t *r) {
    // The display also counted the status screens, which are not pictures.
    r->published += r->display.seq - (r->notices - r->counted);
    r->counted = r->notices;
    if (hdz_n3_close(&r->display)) __atomic_store_n(&r->busy, 4, __ATOMIC_RELAXED);
    __atomic_store_n(&r->last_picture, 0, __ATOMIC_RELAXED);
}

static int stale(uint64_t ready) {
    return ready && hdz_mono_us() - ready >= N3_IDLE_MS * 1000u;
}

static void set_card(result_t *r, unsigned mhz, unsigned bars) {
    r->display.link.card = __atomic_load_n(&r->card, __ATOMIC_RELAXED);
    r->display.link.meta = hdz_card_meta(mhz, bars);
    r->display.link.mhz = mhz;
}

// Returns whether the picture went to the panel, for a stream.
static int render(result_t *r, const uint8_t *cells, size_t n, const hdz_mode_t *m, const hdz_osd_t *osd, unsigned bars, uint64_t ready) {
    if (finished(r) || stale(ready)) return 0;
    uint8_t *dst = !r->frames && r->preview ? r->preview : scratch;
    decode_picture(&r->worker, m, cells, n, dst, dst + m->w * m->h, m->w);
    draw_osd(dst, m->w, m, osd);
    if (ready && (finished(r) || stale(ready))) return 0;
    set_card(r, r->mhz, bars);
    if (!r->frames) r->first = *m;  // Mode names are string literals in hdz_mode.h.
    if (r->stream || !r->deadline) {
        r->frames++;
        // The source sets the cadence. Never hold a live frame to pace a replay.
        if (r->stream && r->panel) {
            __atomic_store_n(&r->busy, hdz_n3_frame(&r->display, dst, m->w, m->h), __ATOMIC_RELAXED);
            if (!r->busy) __atomic_store_n(&r->last_picture, ready ? ready : hdz_mono_us(), __ATOMIC_RELAXED);
        }
        return !r->busy;
    }
    // Use the radio clock, including the extra symbol in each long frame.
    // Do not burst to catch up after a slow decode.
    uint64_t period = (uint64_t)hdz_mode_cycle(m) * HDZ_T / (m->long_every * hdz_band_msps(m->band));
    uint64_t now = hdz_mono_us();
    uint64_t due = r->next < r->deadline ? r->next : r->deadline;
    if (now < due) usleep(due - now);
    if (finished(r)) return 0;
    r->next = (now > due ? now : due) + period;
    r->busy = hdz_n3_frame(&r->display, dst, m->w, m->h);
    return !r->busy;
}

static void picture(void *ctx, const uint8_t *cells, size_t n, const hdz_mode_t *m) {
    result_t *r = ctx;
    if (n > HDZ_MAX_STREAM) n = HDZ_MAX_STREAM;
    // A camera ends its pictures early: 53 or 876 of 186,930 cells in 540p60
    // (docs/safety.md). As on G3 every picture is shown with the cells it has.
    // More than a row short means that symbols were lost on the way.
    r->partial += n + hdz_mode_row_cells(m) < hdz_mode_stream(m);
    picture_pipe_t *p = r->pictures;
    hdz_status_t status;
    hdz_frontend_status(r->fe, &status);
    const unsigned bars = (unsigned)link_bars(status.evm_db);
    if (!p) { render(r, cells, n, m, hdz_frontend_osd(r->fe), bars, 0); return; }
    if (finished(r)) return;
    pthread_mutex_lock(&p->mu);
    unsigned i = picture_offer(&p->queue, &r->replaced);
    p->slot[i].mode = *m;
    p->slot[i].osd = *hdz_frontend_osd(r->fe);
    p->slot[i].bars = bars;
    p->slot[i].ready = hdz_mono_us();
    p->slot[i].size = n;
    memcpy(p->slot[i].cells, cells, n);
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

// G3's status screen at N3's 720 x 536, for the time without a picture.
// DJI's wallpaper would show through otherwise (N3 live run 2026-12-18).
static void notice(result_t *r, unsigned mhz, int lost) {
    enum { W = 720, H = 536, PX = 60, PY = 128, PW = 600, PH = 280, IX = PX + 28, IW = PW - 56 };
    char channel[40] = "ALL CHANNELS";
    if (mhz != 1) snprintf(channel, sizeof channel, "%s   %u MHZ   NARROW", hdz_ch_label((int)mhz), mhz);
    if (finished(r)) return;
    uint8_t *y = scratch, *uv = scratch + W * H;
    const hud_color_t edge = { 190, 92, 150 };
    hud_fill(y, uv, W, H, W, 0, 0, W, H, (hud_color_t){ 27, 132, 126 });
    hud_fill(y, uv, W, H, W, PX, PY, PW, PH, (hud_color_t){ 44, 136, 122 });
    hud_fill(y, uv, W, H, W, PX, PY, 4, PH, edge);
    hud_text_c(y, uv, W, H, W, IX, PY + 28, 3, "HDZERO FPV", edge);
    hud_text(y, W, H, W, IX + IW - hud_text_w(channel, 2), PY + 32, 2, channel, 200);
    hud_fill(y, uv, W, H, W, IX, PY + 72, IW, 2, HUD_LINE);
    hud_text_c(y, uv, W, H, W, IX, PY + 104, 4, lost ? "PICTURE LOST" : "SEARCHING", lost ? HUD_RED : HUD_AMBER);
    hud_text(y, W, H, W, IX, PY + 160, 2, lost ? "CHECK VTX CHANNEL AND POWER" : "SET THE VTX TO 540P60 NARROW", 200);
    hud_fill(y, uv, W, H, W, IX, PY + 208, IW, 2, HUD_LINE);
    hud_text(y, W, H, W, IX, PY + 232, 2, "UP  QUICK BAR     BACK  EXIT", 175);
    set_card(r, mhz, 0);
    __atomic_store_n(&r->busy, hdz_n3_frame(&r->display, scratch, W, H), __ATOMIC_RELAXED);
    if (!r->busy) ++r->notices;
    __atomic_store_n(&r->last_picture, 0, __ATOMIC_RELAXED);
}

// The picture thread keeps the panel for the whole stream. As on G3 the last
// picture stays for N3_HOLD_MS, then the status screen replaces it, so a
// frozen picture never passes for live video for longer.
static void *show_pictures(void *ctx) {
    result_t *r = ctx;
    picture_pipe_t *p = r->pictures;
    pthread_mutex_lock(&p->mu);
    for (;;) {
        int lost = 0;
        while (!p->queue.pending && !p->stop && !lost) {
            // No picture yet counts as lost: the stream starts on the status screen.
            uint64_t now = hdz_mono_us(), until = __atomic_load_n(&r->last_picture, __ATOMIC_RELAXED) + N3_HOLD_MS * 1000u;
            if (p->noticed) pthread_cond_wait(&p->cv, &p->mu);
            else if (now >= until) lost = 1;
            else {
                struct timespec t;
                clock_gettime(CLOCK_REALTIME, &t);
                uint64_t ns = (uint64_t)t.tv_nsec + (until - now) * 1000u;
                t.tv_sec += ns / 1000000000u;
                t.tv_nsec = ns % 1000000000u;
                pthread_cond_timedwait(&p->cv, &p->mu, &t);
            }
        }
        if (!p->queue.pending && (p->stop || !lost)) break; // On clean EOF, finish the last picture.
        unsigned i = p->queue.pending ? picture_take(&p->queue) : PIC_SLOTS;
        const unsigned mhz = r->mhz;
        const int seen = r->seen;
        int shown = 0;
        // Set before drawing: a new channel meanwhile asks for the screen again.
        if (i == PIC_SLOTS) p->noticed = 1;
        p->active = 1;
        pthread_mutex_unlock(&p->mu);
        if (i == PIC_SLOTS) notice(r, mhz, seen);
        else shown = render(r, p->slot[i].cells, p->slot[i].size, &p->slot[i].mode, &p->slot[i].osd, p->slot[i].bars, p->slot[i].ready);
        pthread_mutex_lock(&p->mu);
        // A picture that came too late to show leaves the panel as it was.
        if (shown) { p->noticed = 0; r->seen = 1; }
        p->active = 0;
        pthread_cond_signal(&p->cv);
    }
    pthread_mutex_unlock(&p->mu);
    thread_cost(PRESENTER, own_tid());
    return NULL;
}

// A gap invalidates all pending work. The frontend has drained before we
// get here. The picture thread keeps the panel and its hold; without one,
// never let a late picture reopen the presenter after release.
static void reset_picture(result_t *r) {
    picture_pipe_t *p = r->pictures;
    if (!p) { release_picture(r); return; }
    pthread_mutex_lock(&p->mu);
    p->queue.pending = 0;
    while (p->active) pthread_cond_wait(&p->cv, &p->mu);
    pthread_mutex_unlock(&p->mu);
}

// The daemon writes its channel into every packet. The old channel's last
// picture stays while the new one can still bring its first, then the status
// screen says where the receiver is. A search shows it at once.
enum { TUNED_MS = 400 };
static void tuned(result_t *r, unsigned mhz) {
    picture_pipe_t *p = r->pictures;
    if (!mhz || mhz == r->mhz) return; // 0: a recording from before 2026-12-25
    if (p) pthread_mutex_lock(&p->mu);
    r->mhz = mhz;
    r->seen = 0;
    if (!p) return;
    p->noticed = 0;
    __atomic_store_n(&r->last_picture, mhz == 1 ? 0 : hdz_mono_us() + TUNED_MS * 1000u - N3_HOLD_MS * 1000u, __ATOMIC_RELAXED);
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

// The first packets bring what the card needs to a status screen that is up
// since before the radio was ready.
static void new_card(result_t *r, uint32_t word) {
    const uint32_t was = r->card;
    if (word == was) return;
    __atomic_store_n(&r->card, word, __ATOMIC_RELAXED);
    picture_pipe_t *p = r->pictures;
    if (!p || !((word ^ was) & 0xffffffu)) return;
    pthread_mutex_lock(&p->mu);
    p->noticed = 0;
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

// Each N3 packet spans 0.27 ms. Keep draining the radio while the tracker
// searches for pilots. Consume each block immediately, without waiting to fill.
enum { IQ_SLOTS = 16 };
typedef struct {
    hdz_frontend_t *fe;
    result_t *result;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    struct { hdz_cf_t *data; size_t count; } slots[IQ_SLOTS];
    unsigned rd, wr;
    int done;
} iq_pipe_t;

static unsigned next_slot(iq_pipe_t *p) {
    pthread_mutex_lock(&p->mu);
    while (p->wr - p->rd == IQ_SLOTS) pthread_cond_wait(&p->cv, &p->mu);
    unsigned i = p->wr % IQ_SLOTS;
    pthread_mutex_unlock(&p->mu);
    return i;
}

static void slot_filled(iq_pipe_t *p) {
    pthread_mutex_lock(&p->mu);
    ++p->wr;
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

static void *track_iq(void *ctx) {
    iq_pipe_t *p = ctx;
    sample_path(TRACKER);
    pthread_mutex_lock(&p->mu);
    for (;;) {
        while (p->rd == p->wr && !p->done) pthread_cond_wait(&p->cv, &p->mu);
        if (p->rd == p->wr) break;
        unsigned i = p->rd % IQ_SLOTS;
        pthread_mutex_unlock(&p->mu);
        hdz_n3_tick();
        hdz_frontend_push_resampled(p->fe, p->slots[i].data, p->slots[i].count, picture, p->result);
        pthread_mutex_lock(&p->mu);
        ++p->rd;
        pthread_cond_signal(&p->cv);
    }
    pthread_mutex_unlock(&p->mu);
    thread_cost(TRACKER, own_tid());
    return NULL;
}

// How much of the 8-bit range the radio's samples use: their spread and their
// offset, in steps.
static void level(result_t *r, const int8_t *iq) {
    long si = 0, sq = 0, ss = 0, m = 0;
    for (size_t k = 0; k < 2 * HDZ_PAIRS; k += 16, ++m) {
        int i = 2 * iq[k] + 1, q = 2 * iq[k + 1] + 1; // half steps
        si += i;
        sq += q;
        ss += i * i + q * q;
    }
    double mi = (double)si / m, mq = (double)sq / m, var = (double)ss / m - mi * mi - mq * mq;
    r->level[0] += sqrt(var > 0 ? var / 2 : 0) / 2;
    r->level[1] += sqrt(mi * mi + mq * mq) / 2;
    ++r->levels;
}

// A disconnected producer must release the panel even if it stops halfway
// through a header. Only an EOF between complete packets is a clean stop.
// Onboard the daemon can pause to set up the radio, change the channel or
// search. It decides when a session ends, so wait for it. The limit is only
// there to give DJI its panel back from a daemon that hangs.
static unsigned idle_ms = N3_IDLE_MS;
static int read_block(FILE *in, void *dst, size_t n, const result_t *r) {
    if (!r->stream) return fread(dst, 1, n, in) == n ? 1 : -1;
    struct pollfd fd = { .fd = fileno(in), .events = POLLIN };
    uint64_t end = hdz_mono_us() + idle_ms * 1000u;
    size_t got = 0;
    while (got < n) {
        uint64_t now = hdz_mono_us();
        if (hdz_stop || controller_gone(now) || (r->deadline && now >= r->deadline)) return -1;
        const uint64_t until = r->deadline && r->deadline < end ? r->deadline : end;
        int ready = now < until ? poll(&fd, 1, (int)((until - now + 999) / 1000)) : 0;
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            controller_gone(hdz_mono_us());
            return -1;
        }
        ssize_t bytes = read(fd.fd, (uint8_t *)dst + got, n - got);
        if (!bytes && !got) return 0;
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes <= 0) return -1;
        got += (size_t)bytes;
        end = hdz_mono_us() + idle_ms * 1000u;
    }
    return 1;
}

// Return 1 at a stream boundary, carrying the validated header into a new
// resampler and frontend. The payload stays in the pipe until both are ready.
static int replay_iq(FILE *in, size_t remaining, format_t fmt, unsigned rate, hdz_band_t band,
                     hdz_frontend_t *fe, result_t *r, struct iqp_frame_hdr *resume) {
    enum { PAIRS = 8192 };
    int16_t iq[PAIRS * 2];  // CS16, or a packet to skip
    struct iqp_frame_hdr h = *resume;
    size_t pairs = 0;
    unsigned packets = 0, gaps = 0;
    int skipped = 0;
    hdz_resampler_t rs;
    static dc_t dc;
    _Static_assert(RS8_PAIRS == HDZ_PAIRS, "the resampler takes whole packets");
    if (hdz_resampler_init(&rs, rate, 0, band) < 0) return -1;
    if (fmt == IQP) dc_init(&dc);
    iq_pipe_t p = { .fe = fe, .result = r, .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
    const size_t cap = hdz_resampler_capacity(&rs, PAIRS);
    hdz_cf_t *buf = malloc(IQ_SLOTS * cap * sizeof *buf);
    pthread_t thread;
    int rc = -1;
    if (!buf || pthread_create(&thread, NULL, track_iq, &p)) goto done;
    // A full pipe can drop more packets while the old tracker drains. On
    // restart consume the stale burst once, through the same checked reader.
    // Leave a complete packet for acquisition. Never trim continuous IQ.
    int queued = 0;
    unsigned trim = 0;
    if (r->stream && fmt == IQP && h.n && !ioctl(fileno(in), FIONREAD, &queued) &&
        queued >= (int)(HDZ_WIRE_TOTAL / 4u))
        trim = ((unsigned)queued - 2 * HDZ_PAIRS) / HDZ_PACKET_BYTES;
    while (remaining && !finished(r)) {
        hdz_n3_tick();
        if (fmt == IQP && !h.n) {
            const struct iqp_frame_hdr last = h;
            uint16_t next = h.seq + 1u;
            unsigned antenna = IQP_FMT_ANT(h.fmt);
            int read_header = read_block(in, &h, sizeof h, r);
            if (read_header == 0 && (pairs || onboard)) { remaining = 0; break; }
            if (read_header < 0 && finished(r)) break;
            const int whole = remaining >= HDZ_PACKET_BYTES && read_header == 1;
            if (!whole || h.magic != IQP_MAGIC || (h.fmt & ~(0x30u | IQP_FMT_PAUSE)) != IQP_FMT_IQ88_27M ||
                h.shift > IQP_SHIFT_MAX_IQ88 || h.n != HDZ_PAIRS) {
                // The radio fills the rest of a transfer with zeros when its
                // receiver stands still. The daemon passes on whole packets,
                // so the next one starts right behind.
                if (whole && onboard && read_block(in, iq, 2 * HDZ_PAIRS, r) == 1) {
                    h = last;
                    h.n = 0;
                    skipped = 1;
                    continue;
                }
                fprintf(stderr, "HDZero replay: invalid IQP packet\n");
                break;
            }
            remaining -= sizeof h;
            ++r->scale[h.shift];
            if (h.peak) { // from the daemon, which has something else to say here
                new_card(r, h.lost);
                h.lost = 0;
            }
            if (!pairs) tuned(r, h.peak);
            int gap = h.lost || (h.fmt & IQP_FMT_PAUSE) || skipped ||
                      (pairs && (h.seq != next || IQP_FMT_ANT(h.fmt) != antenna || (h.peak && h.peak != r->mhz)));
            skipped = 0;
            gaps += gap;
            if (gap && !r->stream) {
                fprintf(stderr, "HDZero replay: discontinuous IQP recording\n");
                break;
            }
            if (pairs && gap) {
                *resume = h;
                rc = 1;
                break;
            }
            // A quiet panel alone does not break the sample clock: the picture
            // thread retires its own picture. Without one only a restart can.
            if (!r->pictures && stale(__atomic_load_n(&r->last_picture, __ATOMIC_RELAXED))) {
                *resume = h;
                rc = 1;
                break;
            }
        }
        size_t n = fmt == IQP ? 2 * HDZ_PAIRS : (remaining < sizeof iq ? remaining : sizeof iq);
        void *to = fmt == IQP ? (void *)dc_slot(&dc) : iq;
        if (read_block(in, to, n, r) != 1) break;
        remaining -= n;
        if (fmt == IQP) {
            if (!(packets & 127u)) level(r, to);
            idle_ms = (onboard || h.peak == 1 ? 20 : 1) * N3_IDLE_MS;    // 1: the daemon searches the channels
            h.n = 0;
            ++packets;
            if (trim) {
                --trim;
                ++r->discarded;
                continue;
            }
        }
        pairs += fmt == IQP ? HDZ_PAIRS : n / 4;
        if (fmt == IQP) {
            dc_put(&dc, h.shift);
            if (dc.in - dc.out <= DC_HELD) continue;
        }
        unsigned i = next_slot(&p);
        p.slots[i].data = buf + i * cap;
        p.slots[i].count = fmt == IQP ? dc_get(&dc, p.slots[i].data) : hdz_resampler_process(&rs, iq, n / 4, p.slots[i].data);
        slot_filled(&p);
    }
    while (fmt == IQP && dc.in > dc.out && !finished(r)) {
        unsigned i = next_slot(&p);
        p.slots[i].data = buf + i * cap;
        p.slots[i].count = dc_get(&dc, p.slots[i].data);
        slot_filled(&p);
    }
    pthread_mutex_lock(&p.mu);
    p.done = 1;
    pthread_cond_signal(&p.cv);
    pthread_mutex_unlock(&p.mu);
    pthread_join(thread, NULL);
    if (r->stream || !r->deadline) {
        r->pairs += pairs;
        r->packets += packets;
        r->gaps += gaps;
    }
    if (!remaining || finished(r)) rc = 0;
done:
    pthread_mutex_destroy(&p.mu);
    pthread_cond_destroy(&p.cv);
    free(buf);
    hdz_resampler_free(&rs);
    return rc;
}

static int replay_symbols(FILE *in, size_t remaining, hdz_frontend_t *fe, result_t *r) {
    struct s2_hdz_sym_pkt packets[32];
    const unsigned flags = S2_HDZ_SYM_FLAG_GOOD | S2_HDZ_SYM_FLAG_2ANT_MRC | S2_HDZ_SYM_FLAG_LOCK_RESET;
    uint32_t previous = 0;
    int have_previous = 0;
    while (remaining && !finished(r)) {
        // A pipe can close between any two symbols, even inside a USB batch.
        size_t n = r->stream ? sizeof packets[0] : sizeof packets;
        if (n > remaining) n = remaining;
        int got = read_block(in, packets, n, r);
        if (!got && have_previous) return 0;
        if (got != 1) return -1;
        remaining -= n;
        for (size_t i = 0; i < n / sizeof packets[0]; ++i) {
            const struct s2_hdz_sym_pkt *p = &packets[i];
            // Newer G3 captures carry antenna telemetry in the reserved word.
            if (p->magic != S2_HDZ_SYM_PKT_MAGIC || p->ph > 3 || (p->flags & ~flags) ||
                p->inner_q15 > 32768 || !isfinite(p->band_pwr) || p->band_pwr < 0) return -1;
            uint8_t state = p->flags;
            int gap = have_previous && !(state & S2_HDZ_SYM_FLAG_LOCK_RESET) && p->sym_idx != previous + 1u;
            if (gap && !r->stream) return -1;
            if (r->stream) {
                ++r->packets;
                r->pairs += HDZ_T;
                r->gaps += gap;
                // The symbol frontend is synchronous. Drop partial cells and
                // stale video before passing the first symbol of the new run.
                if (have_previous && (gap || (state & S2_HDZ_SYM_FLAG_LOCK_RESET) ||
                    (r->last_picture && hdz_mono_us() >= r->last_picture + N3_IDLE_MS * 1000u))) {
                    release_picture(r);
                    if (r->busy) return 0;
                    ++r->resets;
                    state |= S2_HDZ_SYM_FLAG_LOCK_RESET;
                }
            }
            previous = p->sym_idx;
            have_previous = 1;
            hdz_frontend_push_s2_pkt(fe, p->sym_idx, p->ph, state, p->inner_q15, p->evm_q15,
                                     p->band_pwr, p->dl_iq, p->nib, picture, r);
        }
    }
    return 0;
}

static int replay(FILE *in, size_t bytes, format_t fmt, unsigned rate, hdz_band_t band,
                  result_t *r, hdz_status_t *status) {
    struct iqp_frame_hdr resume = {0};
    enum { RESET_LIMIT = N3_BENCH_MS / N3_IDLE_MS };
    uint64_t recent[RESET_LIMIT] = {0};
    int rc;
    for (;;) {
        hdz_frontend_t *fe = hdz_frontend_create(rate, 0.0, HDZ_AVERAGE, band);
        if (!fe) return -1;
        r->fe = fe;
        if (fmt != SYMBOLS) hdz_frontend_start_thread(fe);
        rc = fmt == SYMBOLS ? replay_symbols(in, bytes, fe, r) : replay_iq(in, bytes, fmt, rate, band, fe, r, &resume);
        if (fmt != SYMBOLS) {
            hdz_frontend_drain(fe);
            // Both threads idle here until destroy joins them.
            for (int i = 0; i < 2; ++i)
                thread_cost(ROTATOR + i, __atomic_exchange_n(&frontend_tid[i], 0, __ATOMIC_RELAXED));
        }
        if (status) {
            hdz_status_t current;
            hdz_frontend_status(fe, &current);
            // Report the last lock and EVM, but costs over the entire input.
            current.dropped += status->dropped;
            current.track_us += status->track_us;
            current.rot_us += status->rot_us;
            current.eq_us += status->eq_us;
            current.wait_us += status->wait_us;
            *status = current;
        }
        hdz_frontend_destroy(fe);
        if (rc != 1) break;
        reset_picture(r);
        tuned(r, resume.peak);
        if (finished(r) || r->busy) return 0;
        // Bound reset churn in a rolling window. Occasional losses over a
        // long run must not exhaust a lifetime quota. Onboard a bad link is
        // no reason to leave: the pilot sees PICTURE LOST and flies back.
        uint64_t now = hdz_mono_us(), *slot = &recent[r->resets % RESET_LIMIT];
        if (!onboard && *slot && now - *slot < N3_BENCH_MS * 1000u) {
            fprintf(stderr, "HDZero replay: too many IQP stream resets\n");
            return -1;
        }
        *slot = now;
        ++r->resets;
    }
    if (!r->stream && ((!finished(r) && fgetc(in) != EOF) || ferror(in))) return -1;
    return rc;
}

static int save_preview(const char *path, const result_t *r) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    size_t size = (size_t)r->first.w * r->first.h * 3 / 2;
    FILE *out = fdopen(fd, "wb");
    if (out) {
        size_t written = fwrite(r->preview, 1, size, out);
        if (fclose(out) == 0 && written == size) return 0;
    } else close(fd);
    unlink(path);
    return -1;
}

static unsigned sample_rate(const char *arg, hdz_band_t band, int symbols) {
    unsigned native = (unsigned)hdz_band_msps(band) * 1000000u;
    if (!*arg || strlen(arg) != 8 || strspn(arg, "0123456789") != 8) return 0;
    unsigned hz = (unsigned)strtoul(arg, NULL, 10);
    if (hz == native) return hz;
    if (symbols) return 0;
    if (band == HDZ_BAND_NARROW && (hz == 15360000 || hz == 20480000)) return hz;
    return hz == 30720000 || hz == 40000000 ? hz : 0;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int fail(const char *message) {
    fprintf(stderr, "HDZero replay: %s\n", message);
    return 1;
}

static int remove_fifo(const struct stat *created) {
    struct stat path;
    if (lstat(N3_IQP_FIFO, &path) || !S_ISFIFO(path.st_mode) ||
        path.st_dev != created->st_dev || path.st_ino != created->st_ino) return -1;
    return unlink(N3_IQP_FIFO);
}

static int request_live(int reader) {
    const char *request = continuous ? "hdzero-continuous\n" : "hdzero-live\n";
    const size_t len = strlen(request);
    if (controller_gone(hdz_mono_us())) return -1;
    int cmd = open(N3_COMMANDS, O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (cmd < 0) return -1;
    struct stat st;
    int sent = !fstat(cmd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && !hdz_stop &&
               write(cmd, request, len) == (ssize_t)len;
    if (close(cmd) || !sent) return -1;

    // The daemon can take longer to prepare the receiver than the entire
    // preview. Leave the first IQP header intact for the normal stream reader.
    struct pollfd fd = { .fd = reader, .events = POLLIN };
    uint64_t end = hdz_mono_us() + N3_SETUP_MS * 1000u;
    while (!hdz_stop) {
        uint64_t now = hdz_mono_us();
        if (now >= end || controller_gone(now)) break;
        int ms = (end - now + 999) / 1000;
        int ready = poll(&fd, 1, ms < N3_IDLE_MS ? ms : N3_IDLE_MS);
        if (ready) return ready > 0 && !hdz_stop && (fd.revents & POLLIN) ? 0 : -1;
    }
    return -1;
}

static FILE *open_live(struct stat *created) {
    hdz_catch();
    if (mkfifo(N3_IQP_FIFO, 0600) || lstat(N3_IQP_FIFO, created) ||
        !S_ISFIFO(created->st_mode) || created->st_uid != geteuid()) return NULL;
    // The daemon opens its end nonblocking, only after the command arrives.
    int fd = open(N3_IQP_FIFO, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat opened;
    if (fd >= 0 && !fstat(fd, &opened) && opened.st_dev == created->st_dev &&
        opened.st_ino == created->st_ino && !request_live(fd)) {
        FILE *in = fdopen(fd, "rb");
        if (in) return in;
    }
    remove_fifo(created);
    if (fd >= 0) close(fd);
    return NULL;
}

#ifdef N3_RECEIVER_EXE
#include <spawn.h>
#include <sys/wait.h>

// Re-exec the installed receiver with a private, one-way IQ pipe. Nothing
// from the command journal becomes an argument or executable path.
int hdz_start_decoder(int *pid, unsigned mhz) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC)) return -1;
    posix_spawn_file_actions_t actions;
    int rc = posix_spawn_file_actions_init(&actions);
    if (!rc) {
        char channel[12];
        snprintf(channel, sizeof channel, "%u", mhz);
        char *const args[] = { N3_RECEIVER_EXE, "--hdzero-input", channel, NULL };
        char *const env[] = { NULL };
        rc = fds[0] == STDIN_FILENO || fcntl(fds[1], F_SETFL, O_NONBLOCK) < 0 ||
             posix_spawn_file_actions_adddup2(&actions, fds[0], STDIN_FILENO) ||
             posix_spawn(pid, args[0], &actions, NULL, args, env);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(fds[0]);
    if (!rc) return fds[1];
    close(fds[1]);
    return -1;
}

// EOF is the normal stop signal. Never block DJI recovery on a stuck child.
int hdz_finish_decoder(int pid) {
    int status;
    for (unsigned i = 0; i < 2 * N3_IDLE_MS; i += 10) {
        int rc = waitpid(pid, &status, WNOHANG);
        if (rc == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (rc < 0 && errno != EINTR) return -1;
        if (i == N3_IDLE_MS) kill(pid, SIGTERM);
        usleep(10000);
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return -1;
}

extern int c_main(int argc, char **argv);
#endif

int main(int argc, char **argv) {
    // The kernel's request for a stack dump (budget.h). DJI's programs have a
    // handler for it. Without one it ends the process, and its limit on
    // real-time threads holds either way.
    signal(37, SIG_IGN);
#ifdef N3_RECEIVER_EXE
    if (argc != 3 || strcmp(argv[1], "--hdzero-input")) return c_main(argc, argv);
    const int channel = atoi(argv[2]);
    struct stat st;
    if (fstat(STDIN_FILENO, &st) || !S_ISFIFO(st.st_mode)) return fail("no local IQ stream");
    // The radio's set-up takes seconds. Be ready before the first sample.
    onboard = 1;
    idle_ms = N3_SETUP_MS;
#endif
    continuous = argc == 3 && !strcmp(argv[1], "--live") && !strcmp(argv[2], "--continuous");
    int live = continuous || (argc == 2 && !strcmp(argv[1], "--live"));
    char *live_args[] = { argv[0], "narrow", "iqp", "15360000", "-", "-", "--panel", NULL };
    if (live || onboard) {
        argc = sizeof live_args / sizeof live_args[0] - 1;
        argv = live_args;
    }
    int panel = argc == 7 && !strcmp(argv[6], "--panel");
    int probe = argc == 7 && !strcmp(argv[6], "--probe") && !strcmp(argv[5], "-") && !strcmp(argv[2], "cs16");
    if ((!panel && !probe && argc != 6) || (strcmp(argv[1], "narrow") && strcmp(argv[1], "wide")) ||
        (strcmp(argv[2], "cs16") && strcmp(argv[2], "s2sym") && strcmp(argv[2], "iqp")))
        return fail("expected <narrow|wide> <cs16|s2sym|iqp> <sample_rate_hz> <input> <output.nv12|-> [--panel|--probe]");
    hdz_band_t band = !strcmp(argv[1], "narrow") ? HDZ_BAND_NARROW : HDZ_BAND_WIDE;
    format_t fmt = !strcmp(argv[2], "s2sym") ? SYMBOLS : !strcmp(argv[2], "iqp") ? IQP : CS16;
    unsigned rate = sample_rate(argv[3], band, fmt == SYMBOLS);
    if (fmt == IQP && rate != 15360000) return fail("expected 15.36 MS/s Narrow IQP");
    // Narrow captures may contain only the centre of a Wide transmission.
    // A timing check still works, but never pass undersampled data to the demodulator.
    int timing_only = probe && band == HDZ_BAND_WIDE && !strcmp(argv[3], "15360000");
    if (timing_only) rate = 15360000;
    if (!rate) return fail("unsupported sample rate for this band and format");

    int stream = !strcmp(argv[4], "-");
    if (stream && fmt == CS16) return fail("stdin requires Narrow IQP or Sparrow2 symbol packets");
    size_t unit = fmt == SYMBOLS ? sizeof(struct s2_hdz_sym_pkt) : fmt == IQP ? 1 : 2 * sizeof(int16_t);
    size_t bytes = SIZE_MAX;
    FILE *in = stdin;
    if (!stream) {
        int fd = open(argv[4], O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return fail("cannot open input");
        struct stat st;
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
            st.st_size > HDZ_MAX_INPUT || (size_t)st.st_size % unit) {
            close(fd);
            return fail("expected a nonempty regular recording within the size limit with complete samples or packets");
        }
        bytes = st.st_size;
        in = fdopen(fd, "rb");
        if (!in) { close(fd); return fail("cannot read input"); }
    }
    double prefix = 0;
    if (probe) {
        prefix = prefix_score(in, bytes / unit, rate, (unsigned)hdz_band_msps(band) * 1000000u);
        if (prefix < 0) { fclose(in); return fail("cannot analyze samples"); }
        if (timing_only) {
            fclose(in);
            printf("{\"prefix\":%.4f,\"timing_only\":true,\"locked\":false,\"frames\":0}\n", prefix);
            return 0;
        }
    }
    result_t r = { .stream = stream, .panel = panel, .mhz = N3_CHANNEL_MHZ };
#ifdef N3_RECEIVER_EXE
    if (hdz_ch_index(channel) >= 0) r.mhz = (unsigned)channel;
    // release_picture() adds every number the file has given out.
    if (!hdz_n3_adopt(&r.display)) r.published = 0u - r.display.seq;
#endif
    if (strcmp(argv[5], "-") && !(r.preview = malloc(sizeof scratch))) {
        fclose(in);
        return fail("cannot allocate preview");
    }
    hdz_blocks_init();
    struct stat fifo;
    if (live && !(in = open_live(&fifo))) {
        if (requested_stop) { puts("{\"stopped\":true}"); return 0; }
        return fail(hdz_stop ? "N3 live setup cancelled" : "cannot start N3 live IQP stream");
    }
    hdz_status_t status = {0};
    // DJI's services keep the N3's four cores busy. At nice 0 the decoder fell
    // behind the sample clock in some sessions and never caught up (bench
    // 2026-12-17); the picture threads started below inherit the level Analog uses.
    if (live || onboard) setpriority(PRIO_PROCESS, 0, -15);
    decoder_start(&r.worker);
    static picture_pipe_t pictures = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
    pthread_t presenter;
    if (stream && panel && fmt == IQP) {
        r.pictures = &pictures;
        // The status screen comes one second after the start, behind the
        // loading box, and shows as soon as that closes.
        if (onboard) r.last_picture = hdz_mono_us() + 1000000u - N3_HOLD_MS * 1000u;
        if (pthread_create(&presenter, NULL, show_pictures, &r)) r.pictures = NULL;
    }
    // Only with a picture thread: otherwise the equalizer would decode pictures in real time too.
    realtime = (live || onboard) && r.pictures;
    sample_path(READER);
    double start = now_ms();
    if (stream && !continuous && !onboard && fmt == IQP) r.deadline = hdz_mono_us() + N3_BENCH_MS * 1000u;
    int invalid = replay(in, bytes, fmt, rate, band, &r, &status);
    if (r.pictures) {
        pthread_mutex_lock(&pictures.mu);
        if (invalid) pictures.queue.pending = 0;
        pictures.stop = 1;
        pthread_cond_signal(&pictures.cv);
        pthread_mutex_unlock(&pictures.mu);
        pthread_join(presenter, NULL);
    }
    double elapsed = now_ms() - start;
    // Closing the presenter clears last_picture. A frame from before a loss
    // does not show that the camera was still visible at the end of the run.
    int fresh = r.last_picture && !stale(r.last_picture);
    if (!stream && !invalid && r.frames && panel) {
        // Validate and time the file once. Loop without caching decoded frames.
        // Each pass starts a new tracker so samples never span a rewind.
        r.deadline = hdz_mono_us() + N3_BENCH_MS * 1000u;
        while (!r.busy && !finished(&r)) {
            if (fseek(in, 0, SEEK_SET) || replay(in, bytes, fmt, rate, band, &r, NULL)) {
                invalid = 1;
                break;
            }
        }
    }
    release_picture(&r);
    decoder_stop(&r.worker);
    if (live && remove_fifo(&fifo)) invalid = 1;
    if (fclose(in)) invalid = 1;
    int rc = 0;
    if (requested_stop && !r.busy && !invalid) {
        printf("{\"stopped\":true,\"frames\":%u,\"published\":%u,\"gaps\":%u,\"packets\":%u,\"discarded\":%u"
               ",\"partial\":%u,\"replaced\":%" PRIu64 "}\n",
               r.frames, r.published, r.gaps, r.packets, r.discarded, r.partial, r.replaced);
        return 0;
    }
    if (live && (hdz_stop || disconnected)) rc = fail("N3 live preview cancelled");
    else if (invalid) rc = fail(stream ? "invalid, stalled or truncated stream" : "invalid or truncated recording");
    else if (probe) {
        // A short N3 capture can acquire pilots before a full picture fits.
        printf("{\"prefix\":%.4f,\"timing_only\":false,\"locked\":%s,\"frames\":%u,\"input_ms\":%.3f,\"cp\":%.4f,\"pilots\":%.4f,\"holes\":%.4f}\n",
               prefix, status.locked ? "true" : "false", r.frames, (bytes / unit) * 1000.0 / rate,
               isfinite(status.acq_cp) ? status.acq_cp : 0, isfinite(status.acq_pil) ? status.acq_pil : 0,
               isfinite(status.acq_hole) ? status.acq_hole : 0);
    } else if (!r.frames) {
        fprintf(stderr, "HDZero replay: no decoded picture\n");
        rc = 2;
    } else if (strcmp(argv[5], "-") && save_preview(argv[5], &r)) rc = fail("cannot create a new NV12 file");
    else if (r.busy) {
        fprintf(stderr, "HDZero replay: N3 presenter busy or unavailable\n");
        rc = r.busy;
    }
    // Preserve the counters even when a stream breaks after the first picture.
    if ((!rc || (stream && !hdz_stop)) && !probe) {
        double input_ms = (fmt == SYMBOLS && !stream ? (bytes / unit) * HDZ_T : r.pairs) * 1000.0 / rate;
        char evm[32] = "null";
        if (isfinite(status.evm_db)) snprintf(evm, sizeof evm, "%.2f", status.evm_db);
        printf("{\"width\":%d,\"height\":%d,\"mode\":\"%s\",\"frames\":%u,\"dropped\":%" PRIu64
               ",\"published\":%u,\"resets\":%u,\"packets\":%u,\"gaps\":%u,\"discarded\":%u"
               ",\"partial\":%u,\"replaced\":%" PRIu64 ",\"locked\":%s,\"evm_db\":%s"
               "%s%s,\"cp\":%.4f,\"pilots\":%.4f,\"input_ms\":%.3f,\"decode_ms\":%.3f"
               ",\"track_us\":%" PRIu64 ",\"rot_us\":%" PRIu64 ",\"eq_us\":%" PRIu64 ",\"wait_us\":%" PRIu64,
               r.first.w, r.first.h, r.frames ? r.first.name : "", r.frames, status.dropped, r.published, r.resets,
               r.packets, r.gaps, r.discarded, r.partial, r.replaced, status.locked ? "true" : "false", evm,
               live ? ",\"engine\":\"CPU\",\"band\":\"Narrow\",\"picture_fresh\":" : "",
               !live ? "" : fresh ? "true" : "false",
               isfinite(status.acq_cp) ? status.acq_cp : 0, isfinite(status.acq_pil) ? status.acq_pil : 0,
               input_ms, elapsed, status.track_us, status.rot_us, status.eq_us, status.wait_us);
        // [on a CPU, waiting for one] in ms. cpu_ms covers the process, row helper included.
        // over_budget: how often a sample thread had to give up real time.
        static const char *const roles[ROLES] = { "reader", "tracker", "rotator", "equalizer", "presenter" };
        struct timespec cpu = {0};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu);
        thread_cost(READER, own_tid());
        // carrier_hz: the offset the tracker found. level: spread and offset of
        // the samples in 8-bit steps, from one packet in 128. shift: packets per
        // scale 0 to 8; a packet's largest raw sample was at most 127 << scale.
        // notices: how often the status screen came up, the start included.
        // mhz: the last channel the daemon named, L4 for a recording.
        printf(",\"carrier_hz\":%.0f,\"snr_db\":%.1f,\"level\":[%.2f,%.2f],\"shift\":[",
               isfinite(status.carrier_hz) ? status.carrier_hz : 0, isfinite(status.snr_db) ? status.snr_db : 0,
               r.levels ? r.level[0] / r.levels : 0, r.levels ? r.level[1] / r.levels : 0);
        for (unsigned i = 0; i <= IQP_SHIFT_MAX_IQ88; ++i) printf("%s%u", i ? "," : "", r.scale[i]);
        printf("],\"notices\":%u,\"mhz\":%u", r.notices, r.mhz);
        printf(",\"cpu_ms\":%" PRIu64 ",\"over_budget\":%u,\"thread_ms\":{",
               (uint64_t)cpu.tv_sec * 1000u + (uint64_t)cpu.tv_nsec / 1000000u, over_budget);
        for (int i = 0; i < ROLES; ++i)
            printf("%s\"%s\":[%" PRIu64 ",%" PRIu64 "]", i ? "," : "", roles[i],
                   thread_ns[i][0] / 1000000u, thread_ns[i][1] / 1000000u);
        puts("}}");
    }
    free(r.preview);
    return rc;
}
