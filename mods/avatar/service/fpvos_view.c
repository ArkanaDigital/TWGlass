/* Open Avatar receiver and crash recovery. SPDX-License-Identifier: AGPL-3.0-or-later */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "avatar_radio.h"
#include "fpvos_session.h"
#include "fpvos_view_internal.h"
#include "panel_out.h"
#include "video_out.h"

volatile sig_atomic_t g_stop = 0;

#ifndef TG_AVATAR_N3
static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

uint8_t *load_asset_file(const char *rel_name, size_t max_len, size_t *out_len) {
    char paths[2][384];
    int npaths = 0;

    char exe[320];
    ssize_t elen = readlink(TG_AVATAR_PROC "/self/exe", exe, sizeof exe - 1u);
    if (elen > 0) {
        exe[elen] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = 0; /* .../bin */
            char *parent = strrchr(exe, '/');
            if (parent) {
                *parent = 0; /* mod root */
                snprintf(paths[npaths++], sizeof paths[0], "%s/assets/%s", exe, rel_name);
            }
        }
    }
    snprintf(paths[npaths++], sizeof paths[0], TG_PATH_CURRENT TG_AVATAR_ASSETS "/%s", rel_name);

    for (int i = 0; i < npaths; i++) {
        FILE *f = fopen(paths[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz <= 0 || (size_t)sz > max_len) { fclose(f); continue; }
        uint8_t *buf = malloc((size_t)sz);
        if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
            free(buf);
            fclose(f);
            continue;
        }
        fclose(f);
        *out_len = (size_t)sz;
        fprintf(stderr, "fpvos_view: loaded %s (%zu B)\n", paths[i], *out_len);
        return buf;
    }
    fprintf(stderr, "fpvos_view: missing asset %s\n", rel_name);
    return NULL;
}

#endif

uint8_t *fpvos_load_ap_image(size_t *out_len) {
    return load_asset_file("fpvos_ap.bin", (size_t)TG_S2DSP_AP_STANDALONE_MAX, out_len);
}

uint8_t *fpvos_load_l1c_image(size_t *out_len) {
    return load_asset_file("fpvos_l1c_standalone.bin", 65536u, out_len);
}

int fpvos_dsp_image_load(void) {
    size_t bl = 0u, il = 0u;
    uint8_t *b = load_asset_file("fpvos_dsp_boot.bin", 4096u, &bl), *im = load_asset_file("fpvos_dsp.bin", 0x30000u, &il);
    int rc = b && im ? s2_bridge_dsp_image(b, bl, im, il) : -1;
    if (rc != 0) fprintf(stderr, "fpvos_view: could not stage the DSP image\n");
    free(b);
    free(im);
    return rc;
}

#ifndef TG_AVATAR_N3
const char *fpvos_run_root(void) {
    const char *r = getenv("TG_RUN_ROOT");
    return r && *r ? r : TG_PATH_RUN;
}

int main(int argc, char **argv) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    const char *cmd = argc > 1 ? argv[1] : "";
    if (!strcmp(cmd, "panel-guard")) return panel_out_guard_main(fpvos_video_panel_reset);
    if (!strcmp(cmd, "stock")) {
        /* The preload can recover a killed supervisor only after the viewer exits. */
        if (!avatar_has_radio() && tg_radio_claim() < 0) return 1;
        return fpvos_radio_stock() == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "ml-link")) return 2;
    if (!avatar_has_radio()) {
        fprintf(stderr, "Open Avatar needs the session's radio lock\n");
        return 1;
    }
    return cmd_ml_link(argc, argv);
}
#endif
