// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_OVERLAY_HUD_H
#define HDZ_OVERLAY_HUD_H

#include <stdint.h>
#include "settings.h"

typedef struct {
    unsigned ants;           /* receiver mask in R0, R1, A2, A3 order */
    uint32_t ant_pwr[4];
    int locked, video, bars_beside;
    int signal_db, evm_db_x10;
    char channel[8];
} hud_in_t;

typedef void (*hud_sample_fn)(hud_in_t *in);
typedef void (*hud_settings_fn)(const hdz_settings_t *set);

void hud_start(hud_sample_fn sample, const char *config, hud_settings_fn on_settings);
void hud_stop(void);
#endif
