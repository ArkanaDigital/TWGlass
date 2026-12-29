#include <assert.h>
#include <math.h>
#include "../n3/analog-n3/sdr/cvbs/picture.h"
#include <string.h>
#include "../n3/analog-n3/sdr/cvbs/cvbs_int.h"

static cvbs_t d;
static uint8_t samples[1 << 17];

/* Start locked on the previous black level. Feed the first strip of a flat
 * 15.36 MSPS picture with n valid sync pulses and their back porches. */
static void levels(int std, int n, const int8_t *offset, float expected)
{
    cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = std });
    d.have_grid = d.vs_done = 1;
    d.gb = d.L_nom;
    d.lam_meas = d.std->first_active;
    d.blank = -6;
    d.tip = -36;
    d.sync_h = 30;
    memset(samples, 18, sizeof samples);
    for (int i = 0; i < n; i++) {
        uint8_t *p = samples + (int)(d.gb * (d.lam_meas + i) + 0.5);
        memset(p, offset[i] - 30, 72);
        memset(p + 72, offset[i], 70);
    }
    const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = cvbs_need(&d) };
    cvbs_out_t out;
    cvbs_step(&d, &v, &out);
    assert(d.eh_n == n && out.rows_to == d.rows / CVBS_STRIPS);
    assert(fabsf(d.blank - expected) < 0.0001f);
    assert(fabsf(d.tip - (expected - 30)) < 0.0001f);
}

/* One noisy sync tip, a short burst in the active picture and a clean
 * one-row OSD stroke. Drive the real line filters at the N3 sample rate. */
static int streak(int std, int hide, int noisy_tip, int burst, float background, int held)
{
    cvbs_init(&d, &(cvbs_cfg_t){ .fs = 15360000, .std = std, .no_nzhide = !hide });
    d.have_grid = d.vs_done = 1;
    d.gb = d.L_nom;
    d.lam_meas = d.std->first_active;
    d.blank = -34;
    d.tip = -83;
    d.sync_h = 49;
    d.nz_n = 100;
    d.nz_avg = 2;
    d.st.click_rate = background;
    d.held[20] = held;
    memset(samples, 18, sizeof samples);
    for (int i = 0; i < 76; i++) {
        uint8_t *p = samples + (int)(d.gb * (d.lam_meas + i) + 0.5);
        memset(p, -83, 72);
        memset(p + 72, -34, 70);
        if (i == 20 && noisy_tip)
            for (int x = 15; x < 61; x++) p[x] = -83 + (x % 2 ? 14 : -14);
        if (i == 20 && burst) {
            unsigned seed = 17;
            for (int x = 280; x < 440; x++) {
                seed = seed * 1664525u + 1013904223u;
                p[x] = seed >> 24;
            }
        }
        if (i == 24) memset(p + 300, 90, 280);
    }
    const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = cvbs_need(&d) };
    cvbs_out_t out;
    cvbs_step(&d, &v, &out);
    assert(d.row_ok[19] == 1 && d.row_ok[21] == 1 && d.row_ok[24] == 1);
    assert((d.fb[24 * CVBS_W + 200] & 255) > 200);
    int damaged = 0;
    for (int x = 0; x < CVBS_W; x++) {
        int diff = (int)(d.fb[20 * CVBS_W + x] & 255) - (int)(d.fb[18 * CVBS_W + x] & 255);
        damaged += diff < -16 || diff > 16;
    }
    return damaged;
}

static void ela(uint32_t a, uint32_t b, uint32_t expected)
{
    uint32_t frame[2 * CVBS_W];
    d.cfg.deint = CVBS_DEINT_ELA;
    for (int x = 0; x < CVBS_W; x++) {
        d.fb[x] = a;
        d.fb[CVBS_W + x] = b;
    }
    cvbs_render_native_rows(&d, frame, CVBS_W, 0, 2);
    for (int x = 0; x < CVBS_W; x++) assert(frame[CVBS_W + x] == expected);
}

static double noisy_row(int std, int preset, float clicks)
{
    cvbs_cfg_t cfg = { .fs = 15360000, .std = std, .cm_t3 = 30, .cm_t5 = 100,
                       .sat_pct = 120, .sharp_pct = 100 };
    int recovery = 0;
    n3_picture(&cfg, preset, clicks, &recovery);
    if (!clicks || preset == N3_SHARP || preset == N3_CUSTOM)
        assert(cfg.sharp_pct == 100 && cfg.sat_pct == 120);
    else assert(cfg.sharp_pct == 0 && cfg.sat_pct == 90);
    cvbs_init(&d, &cfg);
    d.have_grid = d.vs_done = 1;
    d.gb = d.L_nom;
    d.lam_meas = d.std->first_active;
    d.blank = -34;
    d.tip = -83;
    d.sync_h = 49;
    memset(samples, 18, sizeof samples);
    unsigned seed = 43;
    for (int i = 0; i < 76; i++) {
        uint8_t *p = samples + (int)(d.gb * (d.lam_meas + i) + 0.5);
        memset(p, -83, 72);
        memset(p + 72, -34, 70);
        for (int x = 160; x < 900; x++) {
            seed = seed * 1664525u + 1013904223u;
            p[x] = 10 + (seed >> 28);
        }
        if (i == 24) memset(p + 300, 90, 280);
    }
    cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = cvbs_need(&d) };
    cvbs_out_t out;
    cvbs_step(&d, &v, &out);
    assert((d.fb[24 * CVBS_W + 200] & 255) > 200);
    double sum = 0, sq = 0;
    for (int x = 80; x < 560; x++) {
        int y = d.fb[20 * CVBS_W + x] & 255;
        sum += y;
        sq += y * y;
    }
    return sq / 480 - (sum / 480) * (sum / 480);
}

/* As clicks grow, Auto takes sharpness away by degrees, also at 20 MHz, where both medians begin at the same rate. */
static void gradual(int t3, int t5)
{
    int recovery = 0, last = 100;
    for (int rate = 0; rate <= 1200; rate++) {
        cvbs_cfg_t cfg = { .cm_t3 = t3, .cm_t5 = t5, .sat_pct = 100, .sharp_pct = 100 };
        n3_picture(&cfg, N3_AUTO, rate / 10000.0f, &recovery);
        assert(cfg.sharp_pct <= last && last - cfg.sharp_pct < 25);
        last = cfg.sharp_pct;
    }
    assert(recovery && last == 0);
}

int main(void)
{
    gradual(30, 100);
    gradual(300, 300);
    int8_t offset[72] = {0};
    offset[7] = 6;
    levels(CVBS_NTSC, 60, offset, -4.8f);   /* one outlier, 20% step toward zero */
    levels(CVBS_NTSC, 7, offset, -6.0f);    /* too few pulses to change levels */
    for (int i = 0; i < 72; i++) offset[i] = i < 36 ? -2 : 2;
    levels(CVBS_PAL, 72, offset, -4.8f);    /* both halves of the full strip count */
    ela(0xff7f01ffu, 0xff7f01ffu, 0xff7f01ffu);
    ela(0xffff0100u, 0xff03ff01u, 0xff818000u);
    for (int std = CVBS_NTSC; std <= CVBS_PAL; std++) {
        double original = noisy_row(std, N3_CUSTOM, 0.012f);
        assert(original > 0 && noisy_row(std, N3_SHARP, 0.012f) == original);
        assert(noisy_row(std, N3_AUTO, 0) == original);
        assert(noisy_row(std, N3_RESCUE, 0) == original);
        assert(noisy_row(std, N3_RESCUE, 0.012f) < original);
        assert(noisy_row(std, N3_AUTO, 0.012f) < original);
        int raw = streak(std, 0, 1, 1, 0.003f, 0);
        assert(raw > 20 && d.row_ok[20] == 1);
        assert(streak(std, 1, 1, 1, 0.003f, 0) == 0 && d.row_ok[20] == 2);
        assert(streak(std, 1, 0, 1, 0.003f, 0) == raw);
        assert(streak(std, 1, 1, 0, 0.003f, 0) == 0 && d.row_ok[20] == 1);
        assert(streak(std, 1, 1, 1, 0.05f, 0) == raw);
        assert(streak(std, 1, 1, 1, 0.003f, 2) == raw);
    }
    return 0;
}
