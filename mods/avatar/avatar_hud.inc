// SPDX-License-Identifier: AGPL-3.0-or-later
/* Walksnail's eight actions and camera previews need variable widths. Match
 * tg_quickbar.h's geometry and colours without changing the other receivers. */
#ifdef TG_AVATAR_N3
#define AV_MODEL "N3"
#else
#define AV_MODEL "G3"
#endif
#define AV_BAR_BG   0xe6090e16u
#define AV_BAR_EDGE 0x40ffffffu

static void hud_text(tg_ui *ui, int font, int x, int w, int cy, const char *s, uint32_t color)
{
    int width = tg_ui_text_width(ui, font, s);
    if (width > w) {
        font = TG_FONT_SMALL;
        width = tg_ui_text_width(ui, font, s);
    }
    if (width <= w)
        tg_ui_text(ui, font, x + (w - width) / 2, cy - tg_ui_line_height(ui, font) / 2 + 2, s, color);
}

static void hud_bars(tg_ui *ui, int x, int cy, int level, uint32_t color)
{
    for (int i = 0; i < 4; i++) {
        const int h = 8 + 8 * i;
        tg_ui_rect(ui, x + i * 10, cy + 16 - h, 7, h, 2, i < level ? color : OFF);
    }
}

/* Betaflight's 53 columns are 36 px wide. Leave occupied cells transparent,
 * including the background behind a reading. */
static int feed_space(tg_ui *ui, unsigned long long cols, int x, int w, int cy)
{
    for (int col = (x - 6) / 36; col <= (x + w - 7) / 36; col++)
        if ((cols >> col) & 1) return 0;
    if (cols) tg_ui_rect(ui, x, cy - 24, w, 48, 16, AV_BAR_BG);
    return 1;
}

void av_feed_at(tg_ui *ui, const av_live *l, const av_config *c, int where)
{
    const int debug = where == AV_FEED_USUAL && c->debug;
    const int cy = where == AV_FEED_TOP ? 27 : where == AV_FEED_LOW ? TG_UI_H - 27 : AV_FEED_Y + (debug ? 71 : 48);
    const unsigned long long cols = where == AV_FEED_LOW ? l->osd_low : 0;
    const int video = !strcmp(l->link, "video");
    char s[128];
    if (!cols) {
        const int h = where == AV_FEED_USUAL ? 60 : 52;
        tg_ui_rect(ui, 64, cy - h / 2, TG_UI_W - 128, h, 20, AV_BAR_BG);
        tg_ui_outline(ui, 64, cy - h / 2, TG_UI_W - 128, h, 20, 1, AV_BAR_EDGE);
    }
    if (feed_space(ui, cols, 72, 160, cy)) {
        if (l->battery >= 0) snprintf(s, sizeof s, AV_MODEL " %d%%", l->battery);
        const uint32_t color = l->charging ? GREEN : l->battery <= 15 ? RED : WHITE;
        hud_text(ui, TG_FONT_STRONG, 72, 160, cy, l->battery >= 0 ? s : AV_MODEL " --", l->battery >= 0 ? color : OFF);
    }
    if (feed_space(ui, cols, 240, 174, cy)) {
        snprintf(s, sizeof s, "VTX %.1fV", l->mv / 1000.0);
        hud_text(ui, TG_FONT_STRONG, 240, 174, cy, l->tel ? s : "VTX --", l->tel ? low_battery(l, c) ? RED : WHITE : OFF);
    }
    if (feed_space(ui, cols, 422, 176, cy)) {
        snprintf(s, sizeof s, "%.1f Mbps", l->kbps / 1000.0);
        hud_text(ui, TG_FONT_STRONG, 422, 176, cy, video ? s : "-- Mbps", video ? WHITE : OFF);
    }
    if (feed_space(ui, cols, 606, 106, cy)) {
        snprintf(s, sizeof s, "%d ms", l->ms);
        hud_text(ui, TG_FONT_STRONG, 606, 106, cy, video && l->ms >= 0 ? s : "-- ms", video && l->ms >= 0 ? WHITE : OFF);
    }
    uint32_t tone;
    const char *status = av_status(l, c, &tone, s, sizeof s);
    const int rec = av_records(l);
    int w = tg_ui_text_width(ui, TG_FONT_SMALL, status) + (rec ? 60 : 36);
    if (w < 240) w = 240;
    if (w > 536) w = 536;
    const int x = 984 - w / 2;
    if (feed_space(ui, cols, x, w, cy)) {
        tg_ui_rect(ui, x, cy - 22, w, 44, 15, 0xff162231u);
        tg_ui_outline(ui, x, cy - 22, w, 44, 15, 2, tone);
        if (rec) tg_ui_rect(ui, x + 16, cy - 7, 14, 14, 7, RED);
        hud_text(ui, TG_FONT_SMALL, x + (rec ? 32 : 8), w - (rec ? 40 : 16), cy, status, tone);
    }
    if (c->ranging && feed_space(ui, cols, 1260, 140, cy)) {
        snprintf(s, sizeof s, "%d m", l->dist);
        hud_text(ui, TG_FONT_STRONG, 1260, 140, cy, video && l->dist >= 0 ? s : "-- m", video && l->dist >= 0 ? WHITE : OFF);
    }
    if (feed_space(ui, cols, 1408, 252, cy)) {
        const int ch = chan(l);
        snprintf(s, sizeof s, "%s %d MHz", ch_name(l, ch), ml_channels[ch].mhz);
        hud_text(ui, TG_FONT_STRONG, 1408, 252, cy, s, GOLD);
    }
    if (feed_space(ui, cols, 1668, 172, cy)) {
        const uint32_t color = l->bars >= 3 ? GREEN : l->bars == 2 ? AMBER : RED;
        hud_bars(ui, 1684, cy, video ? l->bars : 0, color);
        snprintf(s, sizeof s, "%d%%", l->ok);
        hud_text(ui, TG_FONT_STRONG, 1724, 108, cy, video ? s : "--", video ? color : OFF);
    }
    if (debug) {
        snprintf(s, sizeof s, "%d fps    Level %d dB", l->fps, l->level);
        if (l->tel) snprintf(s + strlen(s), sizeof s - strlen(s), "    SNR %d dB    VTX %d°C", l->snr, l->temp);
        if (l->rad) snprintf(s + strlen(s), sizeof s - strlen(s), "    Radio %d°C", l->hot);
        const int dw = tg_ui_text_width(ui, TG_FONT_SMALL, s) + 40;
        tg_ui_rect(ui, (TG_UI_W - dw) / 2, AV_FEED_Y, dw, 38, 14, AV_BAR_BG);
        hud_text(ui, TG_FONT_SMALL, 0, TG_UI_W, AV_FEED_Y + 19, s, SOFT);
    }
}

void av_feed(tg_ui *ui, const av_live *l, const av_config *c)
{
    av_feed_at(ui, l, c, AV_FEED_USUAL);
}

void av_feed_again(const av_menu *m, tg_ui *ui, const av_live *l, const av_config *c)
{
    (void)m;
    av_clear(ui, 0, AV_FEED_Y, TG_UI_W, AV_FEED_H);
    if (c->feed) av_feed(ui, l, c);
}

void av_warning(tg_ui *ui, int x, int y, int w, int h, const char *title, const char *text, int lit)
{
    av_clear(ui, x, y, w, h);
    tg_ui_rect(ui, x, y, w, h, 28, lit ? 0xf08c2129u : 0xf0341822u);
    tg_ui_outline(ui, x, y, w, h, 28, 4, lit ? WHITE : RED);
    hud_text(ui, TG_FONT_TITLE, x + 24, w - 48, y + h / 2 - 30, title, WHITE);
    hud_text(ui, TG_FONT_BODY, x + 24, w - 48, y + h / 2 + 40, text, WHITE);
}

static void quick_notice(const av_menu *m, tg_ui *ui, const av_live *l)
{
    const int cy = AV_BAR_Y + 35;
    const char *note = m->note;
    uint32_t tone = m->note_tone;
    char text[64];
    if (m->ask == ASK_EXIT || m->ask == ASK_SCAN || l->hunt || l->scanning) {
        tone = AMBER;
        if (m->ask == ASK_EXIT) note = "Exit Avatar and restore DJI?    OK  confirm    Back  cancel";
        else if (m->ask == ASK_SCAN) note = "Search channels for the VTX?    OK  confirm    Back  cancel";
        else if (l->hunt) {
            snprintf(text, sizeof text, "Looking for the VTX on %s…", ch_name(l, chan(l)));
            note = text;
        } else note = "Scanning channels…";
    }
    int count = 0;
    if (!*note && l->scanned)
        for (int i = 0; i < AV_CHANNELS; i++) count += l->scan[i].have && mlc_allowed(i, l->fcc);
    if (count) {
        const int step = count > 4 ? 160 : 300;
        int x = (TG_UI_W - count * step) / 2;
        tg_ui_rect(ui, x, cy - 21, count * step, 42, 16, AV_BAR_BG);
        for (int i = 0; i < AV_CHANNELS; i++) {
            if (!l->scan[i].have || !mlc_allowed(i, l->fcc)) continue;
            const int busy = crowded(l, i);
            hud_bars(ui, x + 20, cy, busy, crowd_tone(busy));
            snprintf(text, sizeof text, "%s  %s", ch_name(l, i), count > 4 ? "" : CROWD[busy]);
            hud_text(ui, TG_FONT_SMALL, x + 60, step - 72, cy, text, crowd_tone(busy));
            x += step;
        }
    } else if (*note) {
        const int nw = tg_ui_text_width(ui, TG_FONT_SMALL, note) + 48;
        tg_ui_rect(ui, (TG_UI_W - nw) / 2, cy - 21, nw, 42, 16, AV_BAR_BG);
        hud_text(ui, TG_FONT_SMALL, 0, TG_UI_W, cy, note, tone);
    }
}

static void quick_draw(av_menu *m, tg_ui *ui, const av_live *l, const av_config *c)
{
    static const int widths[TILES] = { 180, 168, 206, 330, 154, 178, 232, 210 };
    static const char *const names[TILES] = { "EXIT AVATAR", "SEARCH", "CHANNEL", "MODE", "ISO", "SHUTTER", "WHITE BALANCE", "REC" };
    const int y = AV_BAR_Y + 78;
    quick_notice(m, ui, l);
    tg_ui_rect(ui, 64, y - 18, TG_UI_W - 128, 168, 28, AV_BAR_BG);
    tg_ui_outline(ui, 64, y - 18, TG_UI_W - 128, 168, 28, 1, AV_BAR_EDGE);
    int x = 82;
    for (int i = 0; i < TILES; i++) {
        const cell *k = &TILE[i];
        const int w = widths[i], sel = m->tile == i, edit = sel && m->edit;
        char value[48], detail[64] = "";
        uint32_t fg = edit ? AMBER : WHITE, sub = SOFT;
        if (k->kind == K_EXIT || k->kind == K_SCAN) {
            const int exit = k->kind == K_EXIT;
            const int ask = m->ask == (exit ? ASK_EXIT : ASK_SCAN);
            snprintf(value, sizeof value, "%s", ask ? "OK?" : exit ? "DJI" : l->scanning || l->hunt ? "…" : "Scan");
            snprintf(detail, sizeof detail, "%s", ask ? "Confirm" : exit ? "Return to O4" : "Find VTX");
            if (ask) fg = AMBER;
        } else if (k->kind == K_CH) {
            const int ch = edit ? m->pick : chan(l);
            snprintf(value, sizeof value, "%s", ch_name(l, ch));
            snprintf(detail, sizeof detail, "%d MHz%s", ml_channels[ch].mhz, !edit && c->autoch ? "  Auto" : "");
        } else if (k->kind == K_MODE) {
            const int at = edit ? m->pick : mode_now(m, l);
            const int size = edit ? MODE[at].size : l->size, fps = edit ? MODE[at].fps : l->cam;
            const int rate = edit ? rate_of(l, MODE[at].quality) : rate_now(l, c);
            snprintf(value, sizeof value, "%s", at >= 0 ? MODE[at].name : size && fps ? "Other" : "—");
            if (!edit && (m->big_id || m->mode_q)) {
                if (m->big_id && l->hold) snprintf(detail, sizeof detail, "%dp %d fps in %d s", m->big_size, m->big_fps, l->hold);
                else snprintf(detail, sizeof detail, "Setting…");
                sub = AMBER;
            } else if (size && fps) snprintf(detail, sizeof detail, "%dp  %d fps  %d Mbps", size, fps, rate);
            else snprintf(detail, sizeof detail, "VTX camera");
        } else if (k->kind == K_REC) {
            const int rec = av_records(l), no_card = l->tel && l->rec == 2 && c->recdev != MLV_GOGGLES;
            const int dest = !rec ? c->recdev : l->rec_gog ? l->rec_vtx ? MLV_BOTH : MLV_GOGGLES : MLV_VTX;
            snprintf(value, sizeof value, "%s", rec ? "Stop" : "Start");
            snprintf(detail, sizeof detail, "%s", !rec && no_card ? "No VTX card" :
                     dest == MLV_BOTH ? "VTX + goggles" : dest == MLV_VTX ? "VTX" : "Goggles");
            if (rec) fg = RED;
            else if (no_card) sub = AMBER;
        } else {
            value_text(m, l, c, k, edit ? m->pick : value_at(m, l, c, k), value, sizeof value);
            if (sel) snprintf(detail, sizeof detail, "%s", edit ? "OK  keep" : "Up / Down");
        }
        tg_ui_rect(ui, x, y, w, 132, 18, sel ? 0xff473724u : 0xff162231u);
        if (sel) tg_ui_outline(ui, x, y, w, 132, 18, 3, GOLD);
        hud_text(ui, TG_FONT_SMALL, x, w, y + 24, names[i], sel ? GOLD : SOFT);
        const int arrows = sel && (k->kind == K_CH || k->kind == K_MODE || k->kind == K_SET);
        hud_text(ui, TG_FONT_STRONG, x, w - (arrows ? 30 : 0), y + 65, value, fg);
        hud_text(ui, TG_FONT_SMALL, x, w, y + 106, detail, sub);
        if (arrows) {
            for (int r = 0; r < 9; r++) {
                const int left = x + w - 30 + r;
                tg_ui_rect(ui, left, y + 56 - r, 17 - 2 * r, 1, 0, fg);
                tg_ui_rect(ui, left, y + 74 + r, 17 - 2 * r, 1, 0, fg);
            }
        }
        x += w + 14;
    }
}
