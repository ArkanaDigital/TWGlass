// SPDX-License-Identifier: AGPL-3.0-or-later
// Host-only Narrow reference. Feed the pinned Sparrow2 demodulator with the
// N3's single-antenna IQ44 format. Its Q15 kernels run in software here.
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "hdz_fft.h"
#include "hdz_resample.h"
#include "hdz_tables.h"
#include "s2_hdz_demod.h"
#include "../n3/radio_iqp.h"

// Find the prefix and fractional carrier offset on the 17 MS/s grid.
static size_t acquire(const hdz_cf_t *x, double *omega) {
    double best = 0;
    size_t start = 0;
    for (size_t offset = 0; offset < HDZ_T; ++offset) {
        double re = 0, im = 0, power = 0;
        for (unsigned s = 0; s < 32; ++s) {
            const hdz_cf_t *a = x + offset + s * HDZ_T, *b = a + HDZ_N;
            for (unsigned j = 0; j < HDZ_CP; ++j) {
                re += a[j].re*b[j].re + a[j].im*b[j].im;
                im += a[j].re*b[j].im - a[j].im*b[j].re;
                power += a[j].re*a[j].re + a[j].im*a[j].im + b[j].re*b[j].re + b[j].im*b[j].im;
            }
        }
        double score = power > 0 ? 2 * hypot(re, im) / power : 0;
        if (score > best) {
            best = score;
            start = offset;
            *omega = -atan2(im, re) / HDZ_N;
        }
    }
    assert(best > 0.5);
    return start + HDZ_CP - S2_DEMOD_BACK;
}

static void transform(const hdz_cf_t *x, size_t pos, double omega, float gain, int16_t *bins) {
    float re[HDZ_N], im[HDZ_N], tr[HDZ_N], ti[HDZ_N];
    hdz_ramp(tr, ti, HDZ_N, pos * omega, omega);
    for (int j = 0; j < HDZ_N; ++j) {
        hdz_cf_t v = x[pos + j];
        re[j] = v.re*tr[j] - v.im*ti[j];
        im[j] = v.re*ti[j] + v.im*tr[j];
    }
    hdz_fft1024(re, im, tr, ti);
    for (int j = 0; j < HDZ_N; ++j) {
        bins[2*j] = s2_clamp_i16(lrintf(tr[j] * gain));
        bins[2*j+1] = s2_clamp_i16(lrintf(ti[j] * gain));
    }
}

int main(int argc, char **argv) {
    enum { PACKETS = 384, PROBE = 16, BINS = HDZ_N * 2 };
    assert(argc == 3);
    FILE *in = fopen(argv[1], "rb");
    FILE *cpu = fopen(argv[2], "wbx");
    hdz_resampler_t rs;
    assert(in && cpu && !hdz_resampler_init(&rs, 15360000, 0, HDZ_BAND_NARROW));
    hdz_cf_t *x = malloc(hdz_resampler_capacity(&rs, PACKETS * HDZ_PAIRS) * sizeof *x);
    assert(x);
    size_t n = 0;
    for (unsigned i = 0; i < PACKETS; ++i) {
        uint32_t card[HDZ_PAIRS], antenna[2 * HDZ_PAIRS] = {0}, packet[HDZ_PACKET_BYTES / 4];
        assert(fread(card, sizeof *card, HDZ_PAIRS, in) == HDZ_PAIRS);
        for (unsigned j = 0; j < HDZ_PAIRS; ++j) antenna[2*j] = card[j];
        hdz_radio_packet(packet, i, antenna, HDZ_PAIRS, NULL);
        assert(fwrite(packet, sizeof packet, 1, cpu) == 1);
        n += hdz_resampler_process_iq44(&rs, (uint8_t *)packet + HDZ_HEADER_BYTES,
                                         HDZ_PAIRS, packet[1] >> 24, x + n);
    }
    fclose(in);
    assert(!fclose(cpu));
    hdz_resampler_free(&rs);
    assert(n > 33 * HDZ_T);
    double power = 0, omega = 0;
    for (size_t j = 0; j < n; ++j) power += x[j].re*x[j].re + x[j].im*x[j].im;
    size_t pos = acquire(x, &omega);
    // Upstream reference level of 280 RMS, with the FFT's net 1/8 scaling.
    float gain = 280 / (8 * sqrt(power / n));
    int16_t probe[PROBE * BINS];
    for (int i = 0; i < PROBE; ++i, pos += HDZ_T)
        transform(x, pos, omega, gain, probe + i * BINS);

    struct s2_hdz_demod d;
    s2_hdz_demod_init(&d, 1);
    s2_hdz_demod_detect_shift(&d, probe, PROBE);
    uint32_t full[S2_HDZ_GATHER_PRE_FULL_N], fast[4][S2_HDZ_GATHER_PRE_FAST_N], post[S2_HDZ_GATHER_POST_N];
    uint8_t half[S2_HDZ_POST_DATA_N];
    s2_hdz_demod_build_gather_tables(&d, full, fast, post, half);
    int16_t weights[BINS], bins[BINS], equalized[BINS];
    int16_t pilots[2 * S2_HDZ_GATHER_PRE_FULL_N], data[2 * S2_HDZ_GATHER_POST_N];
    while (pos + HDZ_N <= n) {
        transform(x, pos, omega, gain, bins);
        int all, good, update, slip;
        uint8_t predicted, ph;
        uint32_t seq;
        float phase, slope, band;
        s2_hdz_demod_predict_gather(&d, 0, &all, &predicted);
        s2_hdz_gather_emu(bins, pilots, all ? full : fast[predicted],
                          all ? S2_HDZ_GATHER_PRE_FULL_N : S2_HDZ_GATHER_PRE_FAST_N);
        s2_hdz_demod_pre_mrc_gathered(&d, pilots, NULL, all, predicted, &phase, &slope,
                                      &good, &ph, &band, &update, &slip, &seq);
        if (update) s2_hdz_demod_build_mrc_weights(&d, slope, weights, NULL);
        s2_hdz_mrc_q15_emu(weights, bins, NULL, NULL, equalized, 0);
        s2_hdz_gather_emu(equalized, data, post, S2_HDZ_GATHER_POST_N);
        struct s2_hdz_sym_pkt pkt = {0};
        struct s2_hdz_rot_slice_params params = {0};
        s2_hdz_demod_prep_slice_dg(&d, data, half, phase, slope - d.g_baked,
                                   good, ph, band, seq, &pkt, &params);
        s2_hdz_rot_slice_emu(equalized, &params, pkt.nib);
        // Skip the two four-symbol banks needed to initialize the equalizer.
        if (seq >= 8) assert(fwrite(&pkt, sizeof pkt, 1, stdout) == 1);
        pos += HDZ_T + slip;
    }
    free(x);
    return fflush(stdout) != 0;
}
