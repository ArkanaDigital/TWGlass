// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../g2/console.h"
#include "../g2/channels.h"
#include <assert.h>
#include <string.h>

static fm_cvbs_demod_t video;
static uint32_t frame[640 * 360];
#define KEY(k) g2_console_key(TG_UI_##k)

/* With no signal the only marks on the blank frame are the HUD, if enabled. */
static void hud(int side) {
    assert(!g2_console_visible());
    memset(frame, 0xff, sizeof frame);
    assert(g2_console_draw(frame, NULL, 0) == (side != 0));
    int left = 0, right = 0;
    for (int i = 0; i < 640 * 360; i++) {
        if (frame[i] == 0xffffffffu) continue;
        if (i % 640 < 320) left++;
        else right++;
    }
    assert((left > 0) == (side < 0) && (right > 0) == (side > 0));
}

static void reception(void) {
    KEY(LEFT); KEY(DOWN); KEY(OK); KEY(OK); /* Mods → Analog FPV */
    KEY(DOWN); KEY(DOWN); /* Quick bar → Reception HUD */
}

static int spectrum(uint64_t ms) {
    memset(frame, 0xff, sizeof frame);
    assert(g2_console_draw(frame, NULL, ms));
    int green = 0;
    for (int i = 280 * 640; i < 299 * 640; i++) green += frame[i] == TG_UI_DOT_GREEN;
    return green;
}

static void scanner(void) {
    assert(g2_console_open(1) == 0);
    KEY(DOWN); KEY(OK); KEY(OK); KEY(DOWN); KEY(OK);
    assert(!spectrum(1000));
    assert(spectrum(7000) > 0);
    // Back returns to the same row. Simulated hits must not leak into the real grid.
    KEY(BACK); KEY(UP); KEY(OK);
    assert(!spectrum(7100));
    g2_console_close();
}

int main(void) {
    fm_cvbs_init(&video, G2_FM_RATE, 1);
    assert(g2_console_open(0) == 0);
    hud(1);
    KEY(UP);
    assert(g2_console_visible());
    KEY(RIGHT); KEY(UP); KEY(BACK);
    assert(!strcmp(g2_channels_pick(), "R5"));
    hud(1);
    KEY(OK);
    assert(g2_console_visible());
    KEY(RIGHT); KEY(OK);
    assert(!strcmp(g2_channels_pick(), "R6"));
    hud(1);
    KEY(UP); KEY(RIGHT); KEY(DOWN); KEY(OK);
    assert(!strcmp(g2_channels_pick(), "R5"));
    hud(1);

    reception();
    KEY(RIGHT); /* Right → Left */
    KEY(DOWN); KEY(RIGHT); /* Medium → Large */
    KEY(DOWN);
    g2_console_apply(&video);
    assert(!video.steady_black && video.flywheel);

    KEY(OK);
    g2_console_apply(&video);
    assert(video.steady_black && video.flywheel);
    KEY(DOWN); KEY(LEFT);
    g2_console_apply(&video);
    assert(video.steady_black && !video.flywheel);
    memset(frame, 0xff, sizeof frame);
    assert(g2_console_draw(frame, NULL, 1000));
    assert(frame[180 * 640] == 0xffffffffu);

    // Losing sync reinitializes the decoder. Session settings survive that reset.
    KEY(EXIT);
    hud(-1);
    fm_cvbs_init(&video, G2_FM_RATE, 1);
    g2_console_apply(&video);
    assert(video.steady_black && !video.flywheel);
    reception();
    KEY(RIGHT); /* Left → Off */
    KEY(EXIT);
    hud(0);
    g2_console_close();
    scanner();
    return 0;
}
