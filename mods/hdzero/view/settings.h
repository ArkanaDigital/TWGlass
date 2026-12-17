// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_SETTINGS_H
#define HDZ_SETTINGS_H

enum { HDZ_HUD_CENTER = 3 };
enum { HDZ_HUD_AUTO, HDZ_HUD_TOP, HDZ_HUD_MIDDLE, HDZ_HUD_BOTTOM };

typedef struct {
    int osd, diversity, shape;
    int hud_side, hud_vpos, hud_size;
} hdz_settings_t;

void hdz_settings_read(const char *path, hdz_settings_t *s);
#endif
