/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The same channel list and grid as Analog. HDZero knows the tunable channels
 * before the first search, so opening the list can leave O4 alone. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "tg_channel_grid.h"
#include "tgc.h"
#include "tg_radio.h"
#include "channel_conf.h"
#include "launch.h"
#include "guard.h"

typedef struct {
    tg_channel rows[HDZ_NUM_CH];        /* HDZ_CH order, including channels without a reading */
    int list[HDZ_NUM_CH], n;           /* indices of visible channels below Search */
    int saved, scanned, hits, fresh;
    hdz_launch cfg;
    const char *note;
    int failed;
} view_t;

static const char *const bands[] = { "Auto", "Wide", "Narrow" };

static int band_index(const char *band)
{
    return !strcmp(band, "wide") ? 1 : !strcmp(band, "narrow") ? 2 : 0;
}

static hdz_launch read_config(void)
{
    const char *path = getenv("TG_CONFIG_FILE");
    char buf[1024] = "";
    if (path && tgc_read(path, buf, sizeof buf) < 0) buf[0] = 0;
    return hdz_config(buf);
}

static int saved_channel(const char *path)
{
    char buf[512];
    if (tgc_read(path, buf, sizeof buf) < 0) return -1;
    const char *p = strstr(buf, "freq_mhz=");
    return p ? hdz_ch_index(atoi(p + 9)) : -1;
}

static void load_rows(view_t *v, const char *path)
{
    v->scanned = v->hits = 0;
    for (int i = 0; i < HDZ_NUM_CH; i++) {
        v->rows[i].hit = 0;
        v->rows[i].unseen = 1;
        v->rows[i].dbm = -120;
    }
    char buf[4096];
    if (!path || tgc_read(path, buf, sizeof buf) <= 0) return;
    char *save = NULL;
    for (char *s = strtok_r(buf, "\n", &save); s; s = strtok_r(NULL, "\n", &save)) {
        int fq, dbm, hit;
        if (sscanf(s, "%*s %d %d %*s %*s %d", &fq, &dbm, &hit) != 3 || hit < 0 || hit > 2) continue;
        int i = hdz_ch_index(fq);
        if (i < 0) continue;
        tg_channel *r = &v->rows[i];
        v->scanned += r->unseen;
        r->unseen = 0;
        r->dbm = dbm < -120 ? -120 : dbm > 0 ? 0 : dbm;
        r->hit = hit;                   /* 1 narrow, 2 wide */
    }
    /* A nearby VTX also shows on adjacent channels. Keep detections within 12 dB of the strongest. */
    int best = -120;
    for (int i = 0; i < HDZ_NUM_CH; i++)
        if (v->rows[i].hit && v->rows[i].dbm > best) best = v->rows[i].dbm;
    for (int i = 0; i < HDZ_NUM_CH; i++) {
        if (v->rows[i].dbm < best - 12) v->rows[i].hit = 0;
        if (v->rows[i].hit) v->hits++;
    }
}

static void list_build(view_t *v, int expanded)
{
    v->n = 0;
    if (v->saved >= 0 && !v->rows[v->saved].hit) v->list[v->n++] = v->saved;
    const int first = v->n;
    for (int i = 0; i < HDZ_NUM_CH; i++) {
        if (!v->rows[i].hit) continue;
        int j = v->n++;
        while (j > first && v->rows[v->list[j - 1]].dbm < v->rows[i].dbm) {
            v->list[j] = v->list[j - 1];
            j--;
        }
        v->list[j] = i;
    }
    if (expanded || !v->scanned)
        for (int i = 0; i < HDZ_NUM_CH; i++)
            if (i != v->saved && !v->rows[i].hit) v->list[v->n++] = i;
}

static int item_of(int sel) { return sel ? sel + 1 : 0; }     /* past the header */

static void draw(tg_ui *ui, const view_t *v, int sel, int from, int seconds)
{
    char label[HDZ_NUM_CH][32], detail[HDZ_NUM_CH][48], search[72], status[48] = "", more[40];
    tg_ui_item items[HDZ_NUM_CH + 3];
    int n = 0;
    if (seconds >= 0) {
        snprintf(search, sizeof search, "%d / %d  ·  %d s", v->scanned, HDZ_NUM_CH, seconds);
        items[n++] = (tg_ui_item){ .label = "Searching", .value = search, .kind = TG_ITEM_LIVE, .icon = TG_ICON_SIGNAL,
                                   .level = seconds % 5, .dot = TG_UI_DOT_AMBER };
    } else {
        const char *band = bands[band_index(v->cfg.band)];
        snprintf(search, sizeof search, "All channels  ·  %s  ·  %d dB", band, v->cfg.gain);
        items[n++] = (tg_ui_item){ .label = v->scanned ? "Search again" : "Search", .detail = search, .kind = TG_ITEM_ACTION };
    }
    items[n++] = (tg_ui_item){ .label = v->n ? "CHANNELS" : "No video found", .kind = v->n ? TG_ITEM_HEADER : TG_ITEM_NOTE };
    for (int i = 0; i < v->n; i++) {
        const int ch = v->list[i];
        const tg_channel *e = &v->rows[ch];
        snprintf(label[i], sizeof label[i], "%s  ·  %d MHz", HDZ_CH[ch].label, e->freq);
        if (e->unseen) snprintf(detail[i], sizeof detail[i], "%s", HDZ_CH[ch].band);
        else snprintf(detail[i], sizeof detail[i], "%s  ·  %d dBm",
                      e->hit == 1 ? "Narrow" : e->hit == 2 ? "Wide" : "No video", e->dbm);
        items[n++] = (tg_ui_item){ .label = label[i], .detail = detail[i], .kind = TG_ITEM_ACTION,
                                   .dot = e->hit ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY,
                                   .tag = ch == v->saved ? "last" : NULL };
    }
    if (v->n < HDZ_NUM_CH) {
        snprintf(more, sizeof more, "%d more  ·  no video", HDZ_NUM_CH - v->n);
        items[n++] = (tg_ui_item){ .label = "All channels", .detail = more, .kind = TG_ITEM_SUBMENU };
    }
    if (v->scanned) snprintf(status, sizeof status, "%d with video  ·  %d found", v->hits, v->scanned);
    const tg_ui_tab tab = { .label = "HDZero", .icon = TG_ICON_PICTURE };
    const tg_ui_line live[] = {
        { .label = "Mode", .value = v->cfg.dsp ? "DSP" : "CPU", .dot = TG_UI_DOT_GREY },
        { .label = "Channel", .value = v->saved < 0 ? "-" : HDZ_CH[v->saved].label, .dot = TG_UI_DOT_GREY },
    };
    const tg_ui_screen screen = { .tabs = &tab, .ntabs = 1, .focus = 1,
        .head = { .title = "HDZero channels", .note = v->note, .note_failed = v->failed, .status = v->note ? NULL : status },
        .live = live, .nlive = 2, .items = items, .n = n, .sel = item_of(sel),
        .hint = seconds >= 0 ? "BACK  stop" : "LEFT  settings    RIGHT  grid    BACK  close" };
    if (from >= 0) tg_ui_reselect(ui, &screen, item_of(from));
    else tg_ui_pane(ui, &screen);
    tg_ui_present(ui);
}

static int settings(tg_ui *ui, view_t *v)
{
    const tg_ui_tab tab = { .label = "HDZero", .icon = TG_ICON_PICTURE };
    const int original_band = band_index(v->cfg.band);
    int sel = 0, dsp = v->cfg.dsp, band = original_band, failed = 0;
    for (;;) {
        const tg_ui_item items[] = {
            { .kind = TG_ITEM_CHOICE, .label = "Receiver", .value = dsp ? "Sparrow2 DSP" : "CPU" },
            { .kind = TG_ITEM_CHOICE, .label = "RF Band", .value = bands[band],
              .detail = dsp && !band ? "Search first for DSP Auto" : "540p60 Narrow  ·  540p90 Wide" },
        };
        const tg_ui_screen screen = { .tabs = &tab, .ntabs = 1, .focus = 1,
            .head = { .title = "HDZero settings", .note = failed ? "Save failed" : NULL, .note_failed = failed },
            .items = items, .n = 2, .sel = sel, .hint = "OK  apply    BACK  cancel" };
        tg_ui_pane(ui, &screen);
        tg_ui_present(ui);
        int k = tg_ui_key(ui, -1);
        if (k == TG_UI_EXIT) return -1;
        if (k == TG_UI_BACK) return 0;
        if (k == TG_UI_UP || k == TG_UI_DOWN) sel = k == TG_UI_DOWN;
        if (k == TG_UI_LEFT || k == TG_UI_RIGHT) {
            failed = 0;
            if (!sel) dsp = !dsp;
            else band = (band + (k == TG_UI_RIGHT ? 1 : 2)) % 3;
        }
        if (k != TG_UI_OK) continue;
        /* Leave fields changed in the web app alone unless edited here. */
        const char *keys[2], *values[2];
        int n = 0;
        if (dsp != v->cfg.dsp) { keys[n] = "engine"; values[n++] = items[0].value; }
        if (band != original_band) { keys[n] = "band"; values[n++] = items[1].value; }
        if (n && tgc_cfg_set("hdzero", n, keys, values, NULL, NULL, 0) < 0) {
            failed = 1;
            continue;
        }
        v->cfg = read_config();
        return 0;
    }
}

/* The viewer repeats both checks after exec and holds the radio until O4 restoration. */
static int can_start(view_t *v)
{
    int fd = tg_radio_claim();
    if (fd < 0) v->note = "Radio busy";
    else {
        close(fd);
        if (hdz_permitted(HDZ_READY)) return 1;
        v->note = "O4 not idle";
    }
    v->failed = 1;
    return 0;
}

/* A scan reports progress through a temporary file. Only a successful child
 * may provide a bandwidth for DSP Auto. A held Back also closes the picker. */
static int do_scan(tg_ui *ui, view_t *v, const char *scan_path)
{
    char tmp[300], gain[16];
    snprintf(tmp, sizeof tmp, "%s.tmp", scan_path);
    snprintf(gain, sizeof gain, "%d", v->cfg.gain);
    v->fresh = 0;
    if (!can_start(v)) return 0;
    unlink(tmp);
    pid_t pid = fork();
    if (pid == 0) {
        execl(TG_PATH_CURRENT TG_HDZERO_VIEWER, "hdzero_view", "scan", "--gain", gain, "--out", scan_path, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) { v->note = "Search failed"; v->failed = 1; return 0; }
    int st, success = 0, cancelled = 0, seconds = -1;
    const int64_t start = tgc_mono_ms();
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) { success = WIFEXITED(st) && WEXITSTATUS(st) == 0; break; }
        if (w < 0) { if (errno == EINTR) continue; break; }
        int elapsed = (int)((tgc_mono_ms() - start) / 1000);
        if (seconds != elapsed) {
            seconds = elapsed;
            load_rows(v, tmp);
            list_build(v, 0);
            draw(ui, v, 0, -1, seconds);
        }
        int k = tg_ui_key(ui, 150);
        if (k == TG_UI_BACK || k == TG_UI_EXIT) {
            cancelled = k;
            kill(pid, SIGINT);
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            break;
        }
    }
    load_rows(v, success ? scan_path : NULL);
    list_build(v, 0);
    v->fresh = success && v->scanned;
    if (!v->fresh) {
        v->note = cancelled ? "Stopped" : "Search failed";
        v->failed = !cancelled;
    }
    return cancelled == TG_UI_EXIT ? -1 : 0;
}

int main(int argc, char **argv)
{
    const char *data_dir = getenv("TG_DATA_DIR");
    if (!data_dir || !*data_dir) return 1;
    char conf_path[256], scan_path[256];
    snprintf(conf_path, sizeof conf_path, "%s/" TG_HDZERO_CONF_FILE, data_dir);
    snprintf(scan_path, sizeof scan_path, "%s/" TG_HDZERO_SCAN_FILE, data_dir);
    view_t v = { .saved = saved_channel(conf_path), .cfg = read_config() };
    /* Only the tunable cells are in the receiver table. Map the grid once. */
    for (int i = 0; i < HDZ_NUM_CH; i++) {
        const char *label = HDZ_CH[i].label;
        int band = tg_channel_band(label[0]), ch = label[1] - '1';
        if (band < 0 || ch < 0 || ch >= 8) return 1;
        v.rows[i] = (tg_channel){ .band = band, .ch = ch, .freq = HDZ_CH[i].freq_mhz };
    }
    load_rows(&v, scan_path);
    list_build(&v, 0);

    signal(SIGCHLD, SIG_DFL);    /* wait for the scan child even when the stock UI ignores SIGCHLD */
    tg_ui *ui = tg_ui_open_popup("hdzero");
    if (!ui) return 1;
    tg_ui_key_sounds(ui);
    const char *band = NULL;
    int sel = 0, grid = -1, launch = -1;
    int from = -1;     /* the row or cell the screen has selected, when only that changes (-1: more does) */
    /* Only the quick bar explicitly asks for a search on entry. */
    if (argc == 2 && !strcmp(argv[1], "--entry-search")) {
        if (do_scan(ui, &v, scan_path) < 0) { tg_ui_close(ui); return 0; }
        if (v.hits && v.fresh) sel = v.rows[v.list[0]].hit ? 1 : 2;
    }
    for (;;) {
        if (grid >= 0) tg_grid_draw(ui, v.rows, HDZ_NUM_CH, grid, from, v.note, v.failed);
        else draw(ui, &v, sel, from, -1);
        const int noted = v.note != NULL;
        from = -1;
        int k = tg_ui_key(ui, -1);
        v.note = NULL;
        v.failed = 0;
        if (k == TG_UI_EXIT) break;
        if (grid >= 0) {
            if (k == TG_UI_BACK) { grid = -1; continue; }
            if (k != TG_UI_OK) {
                if (!noted) from = grid;
                if (k == TG_UI_UP || k == TG_UI_DOWN || k == TG_UI_LEFT || k == TG_UI_RIGHT)
                    grid = tg_grid_move(v.rows, HDZ_NUM_CH, grid, k);
                continue;
            }
        } else if (k == TG_UI_BACK) break;
        else if (k == TG_UI_LEFT) {
            if (settings(ui, &v) < 0) break;
            continue;
        } else if (k == TG_UI_RIGHT) {
            grid = sel && sel <= v.n ? v.list[sel - 1] : v.n ? v.list[0] : 0;
            continue;
        }
        if (k != TG_UI_OK && !noted) from = sel;
        if (k == TG_UI_UP && sel > 0) sel--;
        else if (k == TG_UI_DOWN && sel < v.n + (v.n < HDZ_NUM_CH)) sel++;
        else if (k == TG_UI_OK) {
            if (grid < 0 && sel == 0) {
                if (do_scan(ui, &v, scan_path) < 0) break;
            } else if (grid < 0 && sel > v.n) {
                list_build(&v, 1);
            } else {
                const int channel = grid >= 0 ? grid : v.list[sel - 1];
                band = hdz_tune_band(v.cfg, v.fresh, v.rows[channel].hit);
                if (!band) { v.note = "DSP needs search"; v.failed = 1; continue; }
                if (!can_start(&v)) continue;
                if (hdz_save_channel(HDZ_CH[channel].freq_mhz) < 0) {
                    v.note = "Save failed"; v.failed = 1; continue;
                }
                launch = channel;
                break;
            }
        }
    }
    tg_ui_close(ui);
    if (launch < 0) return 0;
    char freq_s[16], gain_s[16], osd_s[8];
    snprintf(freq_s, sizeof freq_s, "%d", HDZ_CH[launch].freq_mhz);
    snprintf(gain_s, sizeof gain_s, "%d", v.cfg.gain);
    snprintf(osd_s, sizeof osd_s, "%d", v.cfg.osd);
    execl(TG_PATH_CURRENT TG_HDZERO_VIEWER, "hdzero_view", "-f", freq_s, "--engine", v.cfg.dsp ? "s2" : "hook",
          "--band", band, "--gain", gain_s, "--osd", osd_s, (char *)NULL);
    return 1;
}
