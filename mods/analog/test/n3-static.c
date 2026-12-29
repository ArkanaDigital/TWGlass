// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled behind the N3 daemon (n3-radio.ts). Without a signal it publishes noise, one field after the other as the camera's
// come: only fields go to the display's video layer (field_layer.h), below DJI's menus.
#include <assert.h>
#include <stdlib.h>

int main(void)
{
    static s8 noise[65536];
    for (unsigned i = 0; i < sizeof noise; i++) noise[i] = (s8)rand();
    for (int pal = 0; pal < 2; pal++) {
        const u32 lines = pal ? 288 : 240;
        g_locked_ntsc = !pal;
        u32 parity = 2;
        for (u32 n = 1; n < 5; n++) {
            render_live_video_band(5800, "R", 1, -110, 0, 0, n, 0, noise, sizeof noise);
            const u32 s = g_shm->active_slot;
            const sdr_shm3_slot_t *sl = &g_shm->slot[s];
            assert(sl->h == lines && sl->frame_h == 2 * lines && sl->rows_ready >= lines && (sl->fmt & ~SHM3_FMT_PARITY) == SHM3_FMT_FIELD);
            assert((sl->fmt & SHM3_FMT_PARITY) != parity);
            parity = sl->fmt & SHM3_FMT_PARITY;
            unsigned levels = 0, seen[256] = { 0 };
            for (u32 y = 0; y < lines; y++) for (u32 x = 0; x < CVBS_W; x++) {
                const u32 p = g_shm->pixels[s][y * SHM3_MAX_W + x], grey = p & 255;
                assert(p == (0xff000000u | grey * 0x10101u));
                levels += !seen[grey]++;
            }
            assert(levels > 100 && !(g_shm->flags & 8u) && !(g_shm->hud_meta >> 9 & 1u));
        }
    }
    shm_close_digital();
    return 0;
}
