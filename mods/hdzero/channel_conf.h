/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The channel page and the live quick bar remember the same tune. */
#ifndef HDZ_CHANNEL_CONF_H
#define HDZ_CHANNEL_CONF_H

#include <stdio.h>
#include <stdlib.h>
#include "tg_hdzero_contract.h"
#include "tg_status.h"
#include "view/hdz_channels.h"

static inline int hdz_save_channel(int freq_mhz)
{
    const char *dir = getenv("TG_DATA_DIR");
    char path[256], out[128];
    int i = hdz_ch_index(freq_mhz);
    if (!dir || !*dir || i < 0) return -1;
    if (snprintf(path, sizeof path, "%s/" TG_HDZERO_CONF_FILE, dir) >= (int)sizeof path) return -1;
    snprintf(out, sizeof out, "channel=%s\nfreq_mhz=%d\n", HDZ_CH[i].label, freq_mhz);
    return tg_status_store(path, out);
}

#endif
