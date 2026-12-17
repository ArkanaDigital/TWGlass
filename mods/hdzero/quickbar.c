// SPDX-License-Identifier: AGPL-3.0-or-later
#include <stdlib.h>
#include "tg_quickbar.h"
#include "tg_status.h"
#include "tg_hdzero_contract.h"
#include "tgc.h"
#include "quickbar.h"
#include "view/hdz_channels.h"

/* HDZero's E, F and L bands have holes. Only offer channels from the
 * receiver's own table, keeping the closest number across bands. */
static int step(int ix, int band, int dir)
{
    const char *from = HDZ_CH[ix].label;
    int best = ix, nearest = 9;
    char target = from[0];
    for (int i = 1; i <= HDZ_NUM_CH; i++) {
        int j = (ix + HDZ_NUM_CH + i * dir) % HDZ_NUM_CH;
        const char *label = HDZ_CH[j].label;
        if (!band) {
            if (label[0] == target) return j;
            continue;
        }
        if (label[0] == from[0]) continue;
        if (target == from[0]) target = label[0];
        if (target != label[0]) break;
        int d = abs(label[1] - from[1]);
        if (d < nearest) { nearest = d; best = j; }
    }
    return best;
}

int main(int argc, char **argv)
{
    const char *run = getenv("TG_RUN_DIR");
    if (!run || argc != 2) return 1;
    int tuned = hdz_ch_index(atoi(argv[1]));
    if (tuned < 0) return 1;
    char path[TGC_PATH_MAX];
    tgc_join(path, sizeof path, run, TG_HDZERO_STATUS_FILE);
    tg_ui *ui = tg_ui_open_popup_at("hdzero", BAR_X, BAR_Y, BAR_W, BAR_H);
    if (!ui) return 1;
    tg_ui_key_sounds(ui);
    tg_ui_key_sound(ui, TG_UI_UP);
    int focus = T_BAND, ix = tuned, result = 0;
    int64_t last = tgc_mono_ms(), confirm = 0;
    struct stat stamp = {0};
    tg_status status = {0};
    for (;;) {
        tg_status_load(path, &stamp, &status);
        char mode[10] = "";
        int db = 0;
        int live = status.tone == TG_TONE_GREEN && sscanf(status.value, "%9s %ddB", mode, &db) == 2;
        const char *label = HDZ_CH[ix].label;
        quickbar_draw(ui, focus, confirm ? "OK?" : NULL, NULL, "EXIT HDZERO", label[0], label[1] - '0',
                      HDZ_CH[ix].freq_mhz, ix != tuned, live, live, live ? status.level + 1 : 0, db, mode);
        int k = tg_ui_key(ui, 250);
        int64_t now = tgc_mono_ms();
        if (k == TG_UI_EXIT || k == TG_UI_BACK || now - last > TG_HDZERO_IDLE_MS) break;
        if (now > confirm) confirm = 0;
        if (k == TG_UI_NONE) continue;
        last = now;
        if (k != TG_UI_OK) confirm = 0;
        if (k == TG_UI_LEFT && focus > T_EXIT) focus--;
        else if (k == TG_UI_RIGHT && focus < T_CHANNEL) focus++;
        else if ((k == TG_UI_UP || k == TG_UI_DOWN) && focus >= T_BAND)
            ix = step(ix, focus == T_BAND, k == TG_UI_UP ? 1 : -1);
        else if (k == TG_UI_OK) {
            if (focus == T_EXIT || focus == T_SEARCH) {
                if (!confirm) { confirm = now + TG_HDZERO_CONFIRM_MS; continue; }
                result = focus == T_EXIT ? HDZ_EXIT : HDZ_SEARCH;
            } else if (ix != tuned) result = HDZ_TUNE + ix;
            break;
        }
    }
    tg_ui_close(ui);
    return result;
}
