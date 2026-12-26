/* How often the N3 decoder locks onto a picture at the first try, and whether it then finds the lines' sync pulses: plain,
 * bright, with a carrier above the video, weak, and made of phase steps. And how soon the picture stands at its true
 * height again after samples were lost. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../n3/analog-n3/sdr/cvbs/cvbs_int.h"

#define LINE 976.2140               /* samples in an NTSC line at 15.36 MSPS */
#define WINDOW 420000               /* the newest 27 ms, all that the search looks at */
#define STARTS 24

static cvbs_t d;
static uint8_t samples[1 << 22];
static uint8_t whole[sizeof samples + 262 * 977];   /* the signal before any loss */

static double uniform(void)
{
    static uint32_t state = 1;
    state = state * 1664525u + 1013904223u;
    return state / 4294967296.0;
}

/* 262 lines a field. `noise` is that of a discriminator, `clicks` the share of FM clicks. With `steps` it is the signal
 * of a digital transmitter that makes five million phase steps a second, anew on each line: between them it is at its
 * carrier, 20 IRE. */
static void signal(int count, double scale, double picture, double tone, double noise, double clicks, double steps)
{
    double last = 0;
    for (int i = 0; i < count; i++) {
        const int line = (int)(i / LINE) % 262;
        const double us = fmod(i, LINE) / 15.36, half = fmod(us, 31.778);
        const int equalising = line < 3 || (line >= 6 && line < 9), broad = line >= 3 && line < 6;
        const int sync = equalising ? half < 2.3 : broad ? half < 27.1 : us < 4.7;
        const double level = sync ? -40 : line >= 20 && us > 9.4 && us < 62 ? picture : 0;
        const double white = uniform() + uniform() + uniform() - 1.5;
        const double turn = 2 * M_PI * 5 * (us - 0.1);
        double v = scale * (level + steps * (level - 20) * (1.6 * cos(turn) + 0.5 * cos(2 * turn)));
        v += tone * sin(2 * M_PI * 5.0 / 15.36 * i) + noise * 2 * (white - last);
        last = white;
        if (uniform() < clicks) v += uniform() < 0.5 ? -110 : 110;
        whole[i] = (uint8_t)(int8_t)fmax(-128, fmin(127, lrint(v)));
    }
}

/* The signal as received, `lost` samples of it missing from sample `at` on. */
static void receive(int at, int lost)
{
    memcpy(samples, whole, at);
    memcpy(samples + at, whole + at + lost, sizeof samples - at);
}

static int locks(void)
{
    int found = 0;
    for (int k = 0; k < STARTS; k++) {
        const uint64_t start = (uint64_t)k * 23456;
        cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = CVBS_AUTO });
        const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = start + WINDOW, .floor = start };
        if (!cvbs_acquire(&d, &v)) continue;
        found++;
        /* A lock counts only on the true lines, and with the first broad pulse where it is. */
        assert(d.std->id == CVBS_NTSC && fabs(d.gb - LINE) < 0.05);
        assert(fabs(remainder(d.ga, LINE)) < 4);
        const double broad = d.ga + d.gb * ((double)(d.lam0 - d.gl) + d.std->vs_line - d.par / 2.0);
        assert(fabs(remainder(broad - 3 * LINE, 262 * LINE)) < 8);
    }
    return found;
}

/* Lines of the first strip after a lock whose sync pulse is found, of 60. */
static int pulses(void)
{
    cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = CVBS_AUTO });
    const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = WINDOW + 60 * 1000, .floor = 0 };
    static float scratch[LRAW];
    int found = 0;
    assert(cvbs_acquire(&d, &v));
    for (int i = 0; i < 60; i++) {
        double edge;
        float tip, blank, noise;
        found += cvbs_measure(&d, &v, cvbs_gt(&d, d.lam0 + 25 + i), 1.2 * d.spu, &edge, &tip, &blank, &noise, scratch);
    }
    return found;
}

/* Fields after a loss until the picture stands at its true height and stays there. */
static int recovery(int at, int lost)
{
    receive(at, lost);
    cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = CVBS_AUTO });
    int after = 0, wrong = 0;
    for (uint64_t wr = 0; wr < sizeof samples; wr += 2048) {
        const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = wr, .floor = 0 };
        cvbs_out_t o;
        cvbs_step(&d, &v, &o);
        if (!o.field_done) continue;
        const double first = cvbs_gt(&d, d.lam0), end = cvbs_gt(&d, d.lam0 + 260);
        if (first < at && end > at) continue;   /* the field with the loss in it */
        const int right = fabs(remainder(first < at ? first : first + lost, 262 * LINE)) < LINE;
        assert(right || first > at);
        after += first > at;
        if (!right) wrong = after;
    }
    assert(after > 6);
    return wrong;
}

int main(void)
{
    struct { const char *name; double scale, picture, tone, noise, clicks, steps; int least, lines; } cases[] = {
        { "plain", 0.75, 50, 0, 1, 0, 0, STARTS, 60 },
        { "bright", 0.75, 100, 0, 1, 0, 0, STARTS - 6, 60 },
        { "carrier above the video", 0.75, 50, 25, 1, 0, 0, STARTS, 60 },
        { "weak", 0.75, 50, 0, 20, 0.02, 0, STARTS - 4, 50 },
        { "phase steps", 0.25, 50, 0, 1, 0, 1, STARTS, 60 },
    };
    int bad = 0;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        signal(1 << 20, cases[i].scale, cases[i].picture, cases[i].tone, cases[i].noise, cases[i].clicks, cases[i].steps);
        receive(1 << 20, 0);
        const int found = locks();
        const int lines = pulses();
        printf("%s: %d of %d, %d of 60 lines\n", cases[i].name, found, STARTS, lines);
        bad |= found < cases[i].least || lines < cases[i].lines;
    }
    /* Whole lines leave the line grid in place, a fraction makes the decoder lock anew. */
    const double lines[] = { 22, 22.4, 71.6, 130.5, 200.3, 250.7 };
    signal(sizeof whole, 0.75, 50, 0, 1, 0, 0);
    for (unsigned i = 0; i < sizeof lines / sizeof *lines; i++) {
        printf("%.1f lines lost, fields at a wrong height:", lines[i]);
        for (int part = 0; part < 8; part++) {
            const int fields = recovery((int)((7 + part / 8.0) * 262 * LINE), (int)lrint(lines[i] * LINE));
            printf(" %d", fields);
            bad |= fields > 3;
        }
        printf("\n");
    }
    for (int i = 0; i < (int)sizeof samples; i++) samples[i] = (uint8_t)(uniform() * 256);
    assert(locks() == 0);           /* an empty channel */
    return bad;
}
