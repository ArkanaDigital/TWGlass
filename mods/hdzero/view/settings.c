// SPDX-License-Identifier: AGPL-3.0-or-later
#include "settings.h"
#include "scale.h"
#include <stdio.h>
#include <string.h>

static int choice(const char *v, const char *const *labels, int dflt) {
    for (int i = 0; labels[i]; i++) if (!strcmp(v, labels[i])) return i;
    return dflt;
}

void hdz_settings_read(const char *path, hdz_settings_t *s) {
    /* Side and size follow the shared G3 renderer's indices. */
    static const char *const sides[] = { "Off", "Left", "Right", "Center", NULL };
    static const char *const positions[] = { "Auto", "Top", "Middle", "Bottom", NULL };
    static const char *const sizes[] = { "Small", "Medium", "Large", "Extra large", NULL };
    *s = (hdz_settings_t){ .osd = 1, .diversity = 1, .shape = HDZ_SHAPE_43,
                           .hud_side = 2, .hud_vpos = HDZ_HUD_AUTO, .hud_size = 1 };
    FILE *f = path && *path ? fopen(path, "r") : NULL;
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "osd")) s->osd = strcmp(v, "0") != 0;
        else if (!strcmp(line, "hud_side")) s->hud_side = choice(v, sides, 2);
        else if (!strcmp(line, "hud_vpos")) s->hud_vpos = choice(v, positions, HDZ_HUD_AUTO);
        else if (!strcmp(line, "hud_size")) s->hud_size = choice(v, sizes, 1);
        else if (!strcmp(line, "diversity")) s->diversity = strncmp(v, "Single", 6) != 0;
        else if (!strcmp(line, "picture_shape"))
            s->shape = !strcmp(v, "16:9") ? HDZ_SHAPE_169 : !strcmp(v, "Native 2x") ? HDZ_SHAPE_2X : HDZ_SHAPE_43;
    }
    fclose(f);
}
