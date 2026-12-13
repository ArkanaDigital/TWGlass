// SPDX-License-Identifier: AGPL-3.0-or-later
/* Feed the real reader and viewer counters without USB, a screen or a writing thread. */
#define g_out radio_out
#include "../view/radio.c"
#undef g_out
static int viewer_main(int, char **) __attribute__((unused));
#define main viewer_main
#include "../view/view.c"
#undef main
#include <assert.h>

static void frame(void) {
    static uint8_t data[RADIO_FRAME];
    const struct iqp_frame_hdr h = { .magic = IQP_MAGIC, .fmt = IQP_FMT_PHASE8, .n = RADIO_FRAME - sizeof h };
    memcpy(data, &h, sizeof h);
    R.buf = data; R.head = R.have = 1; R.pos = 0; R.len = sizeof data;
    assert(take_frame(sizeof data) == 0);
}

int main(void) {
    static radio_frame_t ring[RING];
    R.ring = ring;
    cond_init();
    g_status = "analog.status";
    assert(sem_init(&g_later.sem, 0, 0) == 0);
    const uint64_t start = 1000000;
    R.st.frame_bytes = 123456789; R.st.queue_peak = RING;
    flight_report(5800, start, start);
    assert(!R.st.queue_peak && !g_later.f[LATER_PROFILE].full);

    for (unsigned i = 0; i < RING + 1; i++) frame();
    assert(R.st.overruns == 1 && R.st.frame_bytes == 123456789 + (RING + 1) * RADIO_FRAME);
    for (unsigned i = 0; i < RING; i++) {
        assert(radio_next(0) == &ring[i]);
        radio_done();
    }
    frame();
    assert(radio_next(0)->u.h.lost == RADIO_FRAME - sizeof(struct iqp_frame_hdr));
    R.st.restarts++; R.st.silent_ms = 321;
    flight_report(5800, start + 250000, start);
    assert(strstr(g_later.f[LATER_STREAM].text, "321 ms"));
    assert(R.st.queue_peak == RING && !g_later.f[LATER_FLIGHT].full);
    g_later.f[LATER_STREAM].full = 0;

    C.wr = 2; C.peak = 5; C.pairs[0] = 1; C.pairs[1] = 3;
    G.n = 2; G.sum = 6000; G.max = 4000; G.tears = 1;
    g_out.shown = 500; g_out.late = 3; g_out.no_buffer = 1; g_out.recovered = 4;
    g_out.missed = g_out.missed_clear = 1;
    V.lost = RADIO_RATE / 10;
    R.st.restarts++;
    flight_log(LATER_GAIN, "gain event");
    flight_report(5800, start + 10000000, start);
    const char *log = g_later.f[LATER_FLIGHT].text, *perf = g_later.f[LATER_PROFILE].text;
    assert(g_later.f[LATER_STREAM].full && g_later.f[LATER_GAIN].full);
    assert(strstr(log, "decoder 1.00%") && strstr(log, "restarts 2") && strstr(log, "pairs 75%"));
    assert(strstr(perf, "window=10.000") && strstr(perf, "usb_frame_MiB_s=0.10"));
    assert(strstr(perf, "radio_queue=1 radio_peak=128 radio_overruns=1 decoder_queue=2 decoder_peak=5"));
    assert(strstr(perf, "shown_fields=500 late_fields=3 no_buffer=1 recovered_fields=4"));
    assert(strstr(perf, "line_panel_mean_ms=3.000 line_panel_max_ms=4.000 line_groups=2 missed_groups=1 "));
    assert(strstr(perf, "missed_fields=1 missed_clear_fields=1\n"));

    g_later.f[LATER_STREAM].full = g_later.f[LATER_FLIGHT].full = g_later.f[LATER_PROFILE].full = 0;
    radio_done(); C.rd = C.wr;
    flight_report(5800, start + 20500000, start);
    assert(!g_later.f[LATER_STREAM].full && strstr(log, "restarts 0") && strstr(log, "pairs 0%"));
    assert(strstr(perf, "window=10.500") && strstr(perf, "usb_frame_MiB_s=0.00"));
    assert(strstr(perf, "radio_queue=0 radio_peak=1 radio_overruns=0 decoder_queue=0 decoder_peak=2"));
    assert(strstr(perf, "shown_fields=0 late_fields=0 no_buffer=0 recovered_fields=0"));
    assert(strstr(perf, "line_panel_mean_ms=-1.000 line_panel_max_ms=-1.000 line_groups=0 missed_groups=0 "));
    assert(strstr(perf, "missed_fields=0 missed_clear_fields=0\n"));
    R.st.failed = 1;
    flight_report(5800, start + 20500001, start);
    assert(strstr(g_later.f[LATER_STREAM].text, "given up"));
    sem_destroy(&g_later.sem);
    return 0;
}
