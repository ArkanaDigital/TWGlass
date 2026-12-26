// SPDX-License-Identifier: AGPL-3.0-or-later
/* Goggles N3 Music settings: defaults, the config file's keys and values, and what a bad value becomes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tgc.h"

static int get(const char *key, char *out, size_t n) { return tgc_cfg_get("music", key, out, n); }

int main(void) {
    char v[64];
    if (get("position", v, sizeof v) < 0 || strcmp(v, "Bottom")) return 1;
    if (get("shuffle", v, sizeof v) < 0 || strcmp(v, "false")) return 2;
    if (get("volume", v, sizeof v) < 0 || strcmp(v, "40")) return 3;
    if (get("unknown", v, sizeof v) >= 0) return 4;

    char p[512];
    tgc_path(p, sizeof p, "/data/local/tmp/odji/music.conf");
    const char *dir = getenv("TG_ROOT");
    char d[512];
    snprintf(d, sizeof d, "%s/data/local/tmp/odji", dir);
    if (tgc_mkdirs(d, 0755) < 0) return 5;
    if (tgc_write_str(p, "position=Left\nshuffle=true\nvolume=75\n") < 0) return 6;
    if (get("position", v, sizeof v) < 0 || strcmp(v, "Left")) return 7;
    if (get("shuffle", v, sizeof v) < 0 || strcmp(v, "true")) return 8;
    if (get("volume", v, sizeof v) < 0 || strcmp(v, "75")) return 9;
    if (tgc_write_str(p, "position=Sideways\nshuffle=maybe\nvolume=120\n") < 0) return 10;
    if (get("position", v, sizeof v) < 0 || strcmp(v, "Bottom")) return 11;
    if (get("shuffle", v, sizeof v) < 0 || strcmp(v, "false")) return 12;
    if (get("volume", v, sizeof v) < 0 || strcmp(v, "100")) return 13;

    const char *k[] = { "position", "volume" }, *val[] = { "Right", "30" };
    char bad[32] = "";
    if (tgc_cfg_set("music", 2, k, val, NULL, bad, sizeof bad) < 0) return 14;
    if (get("position", v, sizeof v) < 0 || strcmp(v, "Right")) return 15;
    if (get("volume", v, sizeof v) < 0 || strcmp(v, "30")) return 16;
    if (tgc_cfg_set("music", 1, (const char *[]){ "bogus" }, (const char *[]){ "1" }, NULL, bad, sizeof bad) == 0 || strcmp(bad, "bogus")) return 17;
    return 0;
}
