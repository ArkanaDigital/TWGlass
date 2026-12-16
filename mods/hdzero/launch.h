// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_LAUNCH_H
#define HDZ_LAUNCH_H
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *band;
    int dsp, gain, osd;
} hdz_launch;

static inline hdz_launch hdz_config(char *buf)
{
    hdz_launch cfg = { .band = "auto", .gain = 12, .osd = 1 };
    char *save = NULL;
    for (char *s = strtok_r(buf, "\r\n", &save); s; s = strtok_r(NULL, "\r\n", &save)) {
        if (!strcmp(s, "engine=Sparrow2 DSP")) cfg.dsp = 1;
        else if (!strcmp(s, "band=Wide")) cfg.band = "wide";
        else if (!strcmp(s, "band=Narrow")) cfg.band = "narrow";
        else if (!strcmp(s, "osd=0")) cfg.osd = 0;
        else if (!strncmp(s, "gain=", 5)) cfg.gain = atoi(s + 5);
    }
    return cfg;
}

/* The CPU probes Auto on tune. The DSP needs an explicit band and should
 * never infer it from a scan persisted by a previous session. */
static inline const char *hdz_tune_band(hdz_launch cfg, int fresh, int hit)
{
    if (!cfg.dsp || strcmp(cfg.band, "auto")) return cfg.band;
    if (!fresh) return NULL;
    return hit == 1 ? "narrow" : hit == 2 ? "wide" : NULL;
}
#endif
