// SPDX-License-Identifier: AGPL-3.0-or-later
// Use the actual pilot positions and phase helpers in the prepared G3 receiver.
#include "hdz_frontend.c"
#include "hdz_channel.c"
#include <assert.h>

static void check(double samples, int fade, int valid) {
    float phase[24], weight[24];
    const double offset = 3.12, step = 2.0 * M_PI / HDZ_N;
    for (int i = 0; i < 24; ++i) {
        phase[i] = wrap_fast(offset + samples * step * HDZ_PILOTS[i]);
        weight[i] = 1;
    }
    if (fade) {
        // A pair of pilots fades and winds once in the wrong direction.
        weight[2] = weight[3] = 0.01f;
        phase[2] += 2;
        phase[3] -= 2;
    }
    double c, g;
    assert(hdz_pilot_fit(g_lay.pil_k, phase, weight, &c, &g) == valid);
    assert(fabs(g / step - samples) < 0.005);
    assert(fabs(wrap_d(c - offset)) < 0.005);
}

static void check_notch(void) {
    float amp[112], re[112], im[112], pilots[24][2] = {0};
    for (int n = 0; n < 112; ++n) {
        // The squared channel cannot distinguish the inverted region.
        amp[n] = (n == 25 || n == 72) ? 0.01f : 1;
        re[n] = n % 3 == 0 ? -1 : 1;
        im[n] = 0;
    }
    for (int i = 0; i < 24; ++i) {
        int k = HDZ_PILOTS[i] + 444;
        pilots[i][0] = k > 25 * 8 && k < 72 * 8 ? -1 : 1;
    }
    pilot_signs(amp, re, im, (turn_t){1, 0}, pilots);
    for (int n = 0; n < 112; ++n)
        if (amp[n] == 1) assert(re[n] == (n > 25 && n < 72 ? -1 : 1));
}

// The long header alone cannot distinguish uncropped 540p90 from 1080p30.
static int vote(vtx_mode_t *vm, int seen, int gap, int first_picture) {
    for (int s = MR_SHORT_FROM; s <= MR_LONG_TO; s++)
        vm_symbol(vm, s, s >= first_picture);
    return vm_frame_begins(vm, seen, gap);
}

static void check_mode(void) {
    vtx_mode_t vm = { .vote.mode = &HDZ_MODE_720P60 };
    for (int i = 0; i < MODE_FIRST; ++i) {
        assert(!vote(&vm, 0, 284, 38));
        assert(!vote(&vm, 1, 283, 38));
    }
    assert(!vote(&vm, 1, 284, 38));
    assert(!vote(&vm, 1, 285, 39));
    assert(vm_mode(&vm) == &HDZ_MODE_720P60);
    assert(vote(&vm, 1, 284, 38));
    assert(vm_mode(&vm) == &HDZ_MODE_540P90);
    assert(!vote(&vm, 1, 284, 38) && vm.agreed);

    vm = (vtx_mode_t){ .vote.mode = &HDZ_MODE_720P60 };
    for (int i = 0; i < MODE_FIRST; ++i) vote(&vm, 1, 852, 35);
    assert(vm_mode(&vm) == &HDZ_MODE_1080P30);
    vm = (vtx_mode_t){ .vote.mode = &HDZ_MODE_720P60 };
    for (int i = 0; i < MODE_FIRST; ++i) vote(&vm, 1, 284, 55);
    assert(vm_mode(&vm) == &HDZ_MODE_540P90CROP);
    vm_told(&vm, &HDZ_MODE_540P60);
    for (int i = 0; i <= MODE_CHANGE; ++i) assert(!vote(&vm, 1, 284, 38));
    assert(vm_mode(&vm) == &HDZ_MODE_540P60);
}

static float own_share(const void *share) { return *(const float *)share; }

// Which symbols carry the picture. In a fade its points still keep off the axes, but lie as far
// inside and as loud as those of the symbols the transmitter puts between them.
static void check_kinds(void) {
    came_t came[8];
    sym_kinds_t kinds = { .came = came, .came_n = 8 };
    float share = 0.1f;
    sk_reset(&kinds);
    for (uint64_t s = 0; s < 5; ++s) sk_came(&kinds, s, s == 2 ? 1.2f : 1);
#define TAKEN(inner, axes) sk_picture_cells(&kinds, 2, (shares_t){ inner, axes }, PLACE_INSIDE, own_share, &share)
    assert(TAKEN(0.26f, -0.9f) && TAKEN(0.1f, 0.05f));
    assert(!TAKEN(0, 0.98f) && !TAKEN(0.1f, 0.5f));
    assert(!TAKEN(0.1f, 0.1f));     // from the DSP, which measures no share on the axes
#undef TAKEN
}

int main(void) {
    layout_init();
    check_notch();
    check_mode();
    check_kinds();
    for (int sign = -1; sign <= 1; sign += 2) {
        check(sign * 0.35, 0, 1);
        check(sign * 0.35, 1, 1);
        check(sign * 5.99, 0, 1);
        check(sign * 6.01, 0, 0);
        check(sign * 9, 0, 0);
    }
    check(0, 1, 1);
    float phase[24] = {0}, weight[24] = {0};
    double c, g;
    assert(!hdz_pilot_fit(g_lay.pil_k, phase, weight, &c, &g));
    assert(c == 0 && g == 0);
    weight[0] = 1;
    assert(!hdz_pilot_fit(g_lay.pil_k, phase, weight, &c, &g));
    return 0;
}
