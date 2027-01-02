/* Walksnail settings, telemetry and VTX acknowledgements from open-avatar
 * 0.9.4. Keep pending commands alive while navigating the TWGlass console.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
/* a channel's name in the list in use; one that is not in it has its FCC name */
static const char *ch_name(const av_live *l, int i) { return mlc_allowed(i, l->fcc) ? mlc_name(i, l->fcc) : mlc_name(i, 1); }

/* ---- what can be set on the VTX ---- */
typedef struct { int v; const char *s; } opt;
#define OPTS(...) (const opt[]){ __VA_ARGS__ }, (int)(sizeof((const opt[]){ __VA_ARGS__ }) / sizeof(opt))
#define ONE_TO_TEN OPTS({ 1, "1" }, { 2, "2" }, { 3, "3" }, { 4, "4" }, { 5, "5" }, { 6, "6" }, { 7, "7" }, { 8, "8" }, { 9, "9" }, { 10, "10" })
#define OFF_ON OPTS({ 0, "Off" }, { 1, "On" })
#define NOISE OPTS({ 0, "Off" }, { 1, "Low" }, { 2, "Mid" }, { 3, "High" })
static const struct { const char *key, *order; const opt *o; int n, first; } SET[AVS_COUNT] = {   /* first: where the choice starts while nothing is known */
    [AVS_SCENE]    = { "scene", "cam 1 %d", OPTS({ 0, "Day" }, { 1, "Race" }, { 2, "Night" }), 0 },
    [AVS_EV]       = { "ev", "cam 2 %d", OPTS({ -10, "-1.0" }, { -7, "-0.7" }, { -3, "-0.3" }, { 0, "0" }, { 3, "+0.3" }, { 7, "+0.7" }, { 10, "+1.0" }), 3 },
    [AVS_SAT]      = { "saturation", "cam 3 %d", ONE_TO_TEN, 4 },
    [AVS_SHARP]    = { "sharpness", "cam 4 %d", ONE_TO_TEN, 4 },
    [AVS_WB]       = { "wb", "cam 5 %d", OPTS({ 0, "Auto" }, { 3000, "3000 K" }, { 4000, "4000 K" }, { 5000, "5000 K" }, { 5600, "5600 K" }, { 6500, "6500 K" }, { 7500, "7500 K" }), 0 },
    [AVS_ROTATE]   = { "rotate", "cam 6 %d", OPTS({ 0, "0\xc2\xb0" }, { 180, "180\xc2\xb0" }), 0 },
    [AVS_RATIO]    = { "ratio", "cam 7 %d", OPTS({ 0, "4:3" }, { 1, "16:9" }, { 2, "4:3 Full" }), 1 },
    [AVS_DNR3]     = { "dnr3d", "cam 27 %d", NOISE, 1 },
    [AVS_SHUTTER]  = { "shutter", "cam 19 %d", OPTS({ 0, "Auto" }, { 60, "1/60" }, { 80, "1/80" }, { 100, "1/100" }, { 120, "1/120" }, { 160, "1/160" }, { 200, "1/200" }, { 240, "1/240" },
                       { 320, "1/320" }, { 400, "1/400" }, { 500, "1/500" }, { 640, "1/640" }, { 800, "1/800" }, { 1000, "1/1000" }, { 1250, "1/1250" }, { 1600, "1/1600" }, { 2000, "1/2000" },
                       { 2500, "1/2500" }, { 3200, "1/3200" }, { 4000, "1/4000" }, { 5000, "1/5000" }, { 6400, "1/6400" }, { 8000, "1/8000" }), 0 },
    [AVS_ISO]      = { "iso", "cam 20 %d", OPTS({ 0, "Auto" }, { 100, "100" }, { 200, "200" }, { 400, "400" }, { 800, "800" }, { 1600, "1600" }, { 3200, "3200" }, { 6400, "6400" }, { 8000, "8000" },
                       { 10000, "10000" }, { 12800, "12800" }, { 16000, "16000" }, { 20000, "20000" }, { 25600, "25600" }, { 51200, "51200" }), 0 },
    [AVS_ISOMODE]  = { "isomode", "cam 29 %d", OPTS({ 0, "Highest" }, { 1, "Fixed" }), 0 },
    [AVS_DNR2]     = { "dnr2d", "cam 28 %d", NOISE, 1 },
    [AVS_RECSIZE]  = { "recsize", "", OPTS({ 2160060, "4KP60" }, { 2160030, "4KP30" }, { 1520060, "2.7KP60" }, { 1520030, "2.7KP30" }, { 1080100, "1080P100" }, { 1080060, "1080P60" },
                       { 720100, "720P100" }, { 720060, "720P60" }), 5 },      /* height * 1000 + rate, in the order of mlc_rec[] */
    [AVS_LOOP]     = { "loop", "cam 11 %d", OFF_ON, 1 },
    [AVS_EIS]      = { "eis", "cam 21 %d", OFF_ON, 0 },
    [AVS_RECTIME]  = { "rectime", "cam 22 %d", OPTS({ 5, "5 min" }, { 10, "10 min" }, { 30, "30 min" }, { 255, "One file" }), 0 },
    [AVS_RSAT]     = { "recsaturation", "cam 25 %d", ONE_TO_TEN, 4 },
    [AVS_RSHARP]   = { "recsharpness", "cam 26 %d", ONE_TO_TEN, 4 },
    [AVS_FLICKER]  = { "antiflicker", "cam 31 %d", OFF_ON, 0 },
    [AVS_POWER]    = { "power", "power %d", OPTS({ 10, "25 mW" }, { 19, "200 mW" }, { 21, "350 mW" }, { 23, "500 mW" }, { 24, "700 mW" }, { 25, "1000 mW" }, { 26, "1200 mW" }), 0 },
    [AVS_STANDBY]  = { "standby", "standby %d", OFF_ON, 1 },
    [AVS_SIZE]     = { "size", "", OPTS({ 720, "720p" }, { 1080, "1080p" }), 1 },
    [AVS_FPS]      = { "fps", "", OPTS({ 60, "Standard" }, { 100, "High" }), 1 },
    [AVS_TYPE]     = { "type", "", OPTS({ MLT_UNKNOWN, "Not known" }, { MLT_MOONLIGHT, "Moonlight" }, { MLT_GT, "GT, GT2" }, { MLT_KIT, "Kit V2, Pro" }, { MLT_MINI, "Mini 1S" }, { MLT_NANO, "Nano V3" }), 1 },
};
/* The picture's modes. As in the stock menus 100 frames a second go with 720p and 1080p with 60; the stock's "Standard" and "High" bitrate are 25 Mbit/s in a
 * 20 MHz channel and 50 in 40 MHz. In 20 MHz the VTX has 8, 16 or 24 Mbit/s of video (QPSK, 16-QAM, 64-QAM), in 40 MHz about 16, 33 or 50; on which channels: ml_channel.h. The receiver asks for less by itself while the signal does not carry it (ml_rate.h), and for
 * 20 MHz if 40 cannot be received at all (ml_width.h) */
#define MODES 2
static const struct { const char *name; int size, fps, quality; } MODE[MODES] = { { "Standard", 1080, 60, 3 }, { "High Frame Rate", 720, 100, 2 } };
static int mode_at(const av_live *l) { for (int i = 0; i < MODES; i++) if (MODE[i].size == l->size && MODE[i].fps == l->cam) return i; return -1; }

/* ---- the mod's own ---- */
enum { C_QUALITY, C_OVERLAY, C_FEED, C_DEBUG, C_RANGING, C_WEAK, C_LOWBAT, C_ANTENNAS, C_FCC, C_AUTO, C_OSD, C_RECDEV, C_TAKEOFF, C_COUNT };
static const struct { const char *key; const char *const *shown, *const *stored; int n, restart; } CFG[C_COUNT] = {
#define L(...) (const char *const[]){ __VA_ARGS__ }
    [C_QUALITY]  = { "quality", L("8 Mbps", "16 Mbps", "24 Mbps", "50 Mbps"), L("QPSK", "16-QAM", "64-QAM", "40 MHz"), 4, 0 },
    [C_OVERLAY]  = { "overlay_logs", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_FEED]     = { "feed", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_DEBUG]    = { "debug", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_RANGING]  = { "ranging", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_WEAK]     = { "weak_signal", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_LOWBAT]   = { "low_battery", L("Off", "3.3 V", "3.4 V", "3.5 V", "3.6 V", "3.7 V"), L("Off", "3.3 V", "3.4 V", "3.5 V", "3.6 V", "3.7 V"), 6, 0 },
    [C_ANTENNAS] = { "antennas", L("All four", "Two", "Antenna 0", "Antenna 1"), L("All four", "Two", "Antenna 0", "Antenna 1"), 4, 1 },
    [C_FCC]      = { "fcc", L("Off", "On"), L("false", "true"), 2, 1 },
    [C_AUTO]     = { "auto_channel", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_OSD]      = { "osd", L("Off", "On"), L("false", "true"), 2, 0 },
    [C_RECDEV]   = { "rec_device", L("Both", "VTX", "Goggles"), L("Both", "VTX", "Goggles"), 3, 0 },      /* MLV_* */
    [C_TAKEOFF]  = { "takeoff_rec", L("Off", "On"), L("false", "true"), 2, 0 },
#undef L
};
static int cfg_at(const av_config *c, int k) {
    switch (k) {
    case C_QUALITY: return c->quality;
    case C_OVERLAY: return c->overlay;
    case C_FEED: return c->feed;
    case C_DEBUG: return c->debug;
    case C_RANGING: return c->ranging;
    case C_WEAK: return c->weak;
    case C_LOWBAT: return c->lowbat < 330 ? 0 : c->lowbat > 370 ? 5 : (c->lowbat - 330) / 10 + 1;
    case C_FCC: return c->fcc;
    case C_AUTO: return c->autoch;
    case C_OSD: return c->osd;
    case C_RECDEV: return c->recdev;
    case C_TAKEOFF: return c->takeoff;
    default: return c->antennas;
    }
}

/* ---- the feed row ---- */
static int cells(int mv) { int n = (mv + 4349) / 4350; return n < 1 ? 1 : n; }
/* A VTX on a 5 V supply or a USB plug reads 4.4 to 5.9 V: as two cells that would be under 3 V each, an empty battery (live 2026-12-29: 5.7 V, warned all the time). It is one only if it had more before */
static int low_battery(const av_live *l, const av_config *c) {
    const int n = cells(l->mv);
    return l->tel && c->lowbat && l->mv > 2500 && l->mv < n * c->lowbat * 10 && (l->mv >= n * 3000 || l->mv_top >= n * 3000);
}

static int chan(const av_live *l) { const int c = l->hunt ? l->hunt - 1 : l->channel; return c >= 0 && c < AV_CHANNELS ? c : MLC_CHP; }   /* the one we are on */

static const char *mode_name(int size, int fps, char *o, size_t n);
/* the channels on which the VTX has 40 MHz; what a choice comes to on this channel; and what is asked for right now, Mbit/s */
static int wide_here(const av_live *l) { return mlc_wide(chan(l), l->fcc); }
static int rate_of(const av_live *l, int q) { return q >= 3 ? wide_here(l) ? 50 : 24 : 8 * (q + 1); }
static int rate_now(const av_live *l, const av_config *c) { return !l->mod ? rate_of(l, c->quality) : l->wide == 1 ? l->mod == 6 ? 50 : l->mod == 4 ? 33 : 16 : 4 * l->mod; }
static int av_records(const av_live *l) { return l->rec_vtx || l->rec_gog || (l->tel && l->rec == 1); }
const char *av_status(const av_live *l, const av_config *c, uint32_t *tone, char *buf, size_t n) {
    static const char *const bind[] = { "", "Press the bind button", "Binding: VTX found", "Binding: pairing", "Binding: VTX restarts", "Binding: linking", "Bound", "Bind failed" };
    *tone = AMBER;
    if (l->hunt) return "Looking for the VTX";
    if (l->scanning) return "Scanning channels";
    if (l->bind == AV_BIND_LINK && l->fresh) return "Verifying video";
    if (l->bind >= AV_BIND_WAIT && l->bind < AV_BIND_OK) return bind[l->bind];
    if (l->two) { *tone = RED; return "Two VTXs on: switch one off"; }
    if (l->lost) { *tone = RED; snprintf(buf, n, "SIGNAL LOST  %d s", l->lost - 1); return buf; }
    if (l->heat == MLH_LAND) { *tone = RED; snprintf(buf, n, "Radio %d\xc2\xb0""C: land now", l->hot); return buf; }
    if (l->say[0]) { *tone = l->say_tone; return l->say; }
    if (!strcmp(l->link, "off")) return "Receiver starting";
    if (l->wide == 3) return c->quality >= 3 && wide_here(l) ? "Changing to 50 Mbps" : "Changing to 24 Mbps";
    if (!strcmp(l->link, "link")) return "Linking";
    if (strcmp(l->link, "video")) { *tone = GOLD; return l->saved[0] ? "Searching VTX" : "No VTX bound yet"; }
    if (l->to_size) {
        char nm[24]; const char *t = mode_name(l->to_size, l->to_fps, nm, sizeof nm);
        if (l->hold > 0) snprintf(buf, n, "%s in %d s", t, l->hold); else snprintf(buf, n, "Changing to %s", t);
        return buf;
    }
    if (l->heat == MLH_HOT) { *tone = RED; snprintf(buf, n, "Radio hot %d\xc2\xb0""C", l->hot); return buf; }
    if (l->tel && l->temp >= 90) { *tone = RED; snprintf(buf, n, "VTX Overheating %d\xc2\xb0""C", l->temp); return buf; }
    if (low_battery(l, c)) { *tone = RED; snprintf(buf, n, "VTX Low Battery %.1fV", l->mv / 1000.0); return buf; }
    if (c->weak && l->bars <= 1) { *tone = RED; return "Weak Signal"; }
    if (av_records(l)) { *tone = l->tel && l->armed ? GREEN : WHITE; snprintf(buf, n, "REC  %d:%02d", l->rec_s / 60, l->rec_s % 60); return buf; }
    if (l->tel && l->armed) { *tone = GREEN; return "Armed"; }
    if (l->tel && l->standby) { *tone = AMBER; return "Standby Mode, low RF power"; }
    *tone = GREEN;
    return "Connected";
}

int av_feed_where(const av_live *l, const av_config *c) {
    if (!c->osd || !l->osd) return AV_FEED_USUAL;
    return l->osd_low && !l->osd_top ? AV_FEED_TOP : AV_FEED_LOW;
}
static int find(int s, int v) { for (int i = 0; i < SET[s].n; i++) if (SET[s].o[i].v == v) return i; return -1; }
/* which option is in force: -1 not known */
static int set_at(const av_menu *m, const av_live *l, int s) {
    if (m->big_id && (s == AVS_SIZE || s == AVS_FPS)) return find(s, s == AVS_SIZE ? m->big_size : m->big_fps);      /* on its way: that is what was chosen */
    if (s == AVS_SIZE && l->size) return find(s, l->size);           /* these two are seen in the picture */
    if (s == AVS_FPS && l->cam) return find(s, l->cam);
    if (s == AVS_STANDBY && l->tel && l->standby) return 1;          /* and this in the VTX's report, while it stands by */
    if (m->goal[s]) return m->goal[s] - 1;                           /* being sent */
    if (m->sent_id && m->sent_what == s) return find(s, m->sent_value);
    return m->known[s] ? find(s, m->value[s]) : -1;
}
static void value_text(const av_menu *m, const av_live *l, const av_config *c, const cell *k, int at, char *out, size_t n) {
    out[0] = 0;
    (void)m; (void)c;
    if (k->kind == K_SET) snprintf(out, n, "%s", at < 0 ? "\xe2\x80\x94" : SET[k->arg].o[at].s);
    else if (k->kind == K_CFG) snprintf(out, n, "%s", CFG[k->arg].shown[at < 0 ? 0 : at]);
    if (k->kind == K_REC) snprintf(out, n, "%s", av_records(l) ? "Stop" : "Start");
    if (k->kind == K_CARD && l->tel && (l->rec == 0 || l->rec == 1)) snprintf(out, n, "%d.%d GB", l->room / 10, l->room % 10);      /* (free, as the VRX has it) */
    else if (k->kind == K_CARD) snprintf(out, n, "%s", l->tel && l->rec == 2 ? "No SD" : "\xe2\x80\x94");
    if (k->kind == K_CFG && k->arg == C_QUALITY && at == 3 && !wide_here(l)) snprintf(out, n, "50 (here 24)");
}
static int value_at(const av_menu *m, const av_live *l, const av_config *c, const cell *k) { return k->kind == K_SET ? set_at(m, l, k->arg) : k->kind == K_CFG ? cfg_at(c, k->arg) : -1; }
static int value_n(const av_live *l, const cell *k) { return k->kind == K_SET ? k->arg == AVS_POWER && !l->fcc ? 1 : SET[k->arg].n : k->kind == K_CFG ? CFG[k->arg].n : 0; }

/* What this VTX records (ml_rec.h): by its kind and by the rate its camera runs at */
_Static_assert(MLC_RECS == 8, "the options of AVS_RECSIZE are mlc_rec[]");
static int type_of(const av_menu *m) { return m->known[AVS_TYPE] ? m->value[AVS_TYPE] : MLT_UNKNOWN; }
static int may(const av_menu *m, const av_live *l, const cell *k, int at) { return k->kind != K_SET || k->arg != AVS_RECSIZE || mlt_records(type_of(m), at, l->cam); }
/* the next option that may be chosen, from `at` on */
static int next_may(const av_menu *m, const av_live *l, const cell *k, int at, int by, int n) { for (int i = 0; i < n && !may(m, l, k, at); i++) at = (at + by + n) % n; return at; }

static void values_path(const av_menu *m, const av_host *h, char *out, size_t n) { snprintf(out, n, "%s/vtx-%s.conf", h->data_dir ? h->data_dir : ".", m->vtx); }
static void values_load(av_menu *m, const av_host *h) {
    char p[300], s[80];
    memset(m->known, 0, sizeof m->known);
    values_path(m, h, p, sizeof p);
    FILE *f = fopen(p, "re");
    while (f && fgets(s, sizeof s, f)) {
        char *e = strchr(s, '=');
        if (!e) continue;
        *e = 0;
        const int v = atoi(e + 1);
        for (int i = 0; i < AVS_COUNT; i++) if (!strcmp(SET[i].key, s) && find(i, v) >= 0) { m->value[i] = v; m->known[i] = 1; }
    }
    if (f) fclose(f);
}
static void values_save(const av_menu *m, const av_host *h) {
    char p[300], t[310];
    if (!m->vtx[0]) return;
    values_path(m, h, p, sizeof p);
    snprintf(t, sizeof t, "%s.new", p);
    FILE *f = fopen(t, "we");
    if (!f) return;
    for (int i = 0; i < AVS_COUNT; i++) if (m->known[i]) fprintf(f, "%s=%d\n", SET[i].key, m->value[i]);
    if (fclose(f) == 0) (void)rename(t, p); else (void)remove(t);
}

/* ---- the menu's own state ---- */
static void note(av_menu *m, const char *s, uint32_t tone, int64_t until) { snprintf(m->note, sizeof m->note, "%s", s); m->note_tone = tone; m->note_until = until; }

/* a size and rate by the name of their mode */
static const char *mode_name(int size, int fps, char *o, size_t n) {
    for (int i = 0; i < MODES; i++) if (MODE[i].size == size && MODE[i].fps == fps) return MODE[i].name;
    snprintf(o, n, "%dp %d fps", size, fps);
    return o;
}
/* the mode chosen, also while the VTX does not have it yet */
static int mode_now(const av_menu *m, const av_live *l) {
    if (!m->big_id) return mode_at(l);
    for (int i = 0; i < MODES; i++) if (MODE[i].size == m->big_size && MODE[i].fps == m->big_fps) return i;
    return -1;
}

/* Camera settings are tried on the picture while they are being chosen (2026-12-29): the VTX is sent a value once the choice has rested on it for TRY_MS
 * (it stores each one, so not every step), a press keeps it, Back sends the one from before. */
#define TRY_MS 250
static int tried(int s) { return s == AVS_SCENE || s == AVS_EV || s == AVS_SAT || s == AVS_SHARP || s == AVS_WB || s == AVS_DNR3 || s == AVS_DNR2 || s == AVS_SHUTTER || s == AVS_ISO; }
static int tried_cell(const cell *k) { return k && k->kind == K_SET && tried(k->arg); }
static int trying(const av_menu *m, int s);
static void try_begin(av_menu *m, const cell *k, int at) { if (tried_cell(k)) m->orig = at; }
static void try_pick(av_menu *m, const av_live *l, const cell *k, int64_t now) {
    if (!tried_cell(k) || strcmp(l->link, "video")) return;
    m->goal[k->arg] = m->pick + 1; m->due[k->arg] = now + TRY_MS;
}
static void try_undo(av_menu *m, const cell *k, int64_t now) {
    if (!tried_cell(k)) return;
    const int s = k->arg, sent = m->sent_id && m->sent_what == s;
    m->goal[s] = 0;
    if (m->orig >= 0) { if (sent || !m->known[s] || m->value[s] != SET[s].o[m->orig].v) { m->goal[s] = m->orig + 1; m->due[s] = now; note(m, "Back to what it was", SOFT, now + 3000); } }
    else if (sent || m->known[s]) note(m, "Stays as shown: the value before is not known", AMBER, now + 5000);
}
static int send_order(av_menu *m, const av_host *h, int s, int at, int64_t now) {
    char o[64];
    if (s == AVS_RECSIZE) snprintf(o, sizeof o, "recsize %d %d", SET[s].o[at].v / 1000, SET[s].o[at].v % 1000);
    else snprintf(o, sizeof o, SET[s].order, SET[s].o[at].v);
    const int id = h->order(o);
    if (id <= 0) { note(m, "The receiver is not running", RED, now + 4000); return 0; }
    m->sent_id = id; m->sent_what = s; m->sent_value = SET[s].o[at].v; m->sent_at = now;
    if (s == AVS_RECSIZE || s == AVS_EIS) m->still = now + 12000;
    return 1;
}
/* what is due now, one order at a time */
static int try_step(av_menu *m, const av_host *h, const av_live *l, int64_t now) {
    if (m->sent_id) return 0;
    for (int s = 0; s < AVS_COUNT; s++) if (m->goal[s] && now >= m->due[s]) {
        const int at = m->goal[s] - 1;
        if (strcmp(l->link, "video") || (m->known[s] && m->value[s] == SET[s].o[at].v)) { m->goal[s] = 0; continue; }
        if (!send_order(m, h, s, at, now)) { m->goal[s] = 0; continue; }
        return 1;
    }
    return 0;
}
int av_track(av_menu *m, const av_host *h, const av_live *l, int64_t now) {
    int changed = 0;
    if (l->vtx[0] && strcmp(l->vtx, m->vtx)) { snprintf(m->vtx, sizeof m->vtx, "%s", l->vtx); values_load(m, h); m->low = 0; m->low_at = 0; changed = 1; }
    if (m->sent_id && l->cmd_id == m->sent_id && l->cmd_state != AV_SENDING) {
        if (l->cmd_state == AV_DONE) {
            m->value[m->sent_what] = m->sent_value; m->known[m->sent_what] = 1;
            const int quiet = m->low == 1 && m->sent_what == AVS_POWER;      /* (the 25 mW nobody pressed for) */
            if (m->sent_what == AVS_POWER && m->sent_value == 10) m->low = 2;
            values_save(m, h);
            if (quiet) { }
            else if (trying(m, m->sent_what)) note(m, "Press to keep it, Back to undo", GOLD, now + 10000);
            else note(m, "Done", GREEN, now + 3000);
        } else { note(m, l->cmd_state == AV_NO_ANSWER ? "No answer from the VTX" : "Not possible now", RED, now + 5000); m->goal[m->sent_what] = 0; }
        m->sent_id = 0;
        changed = 1;
    }
    if (m->low == 1 && !m->sent_id) { m->low = 0; m->low_at = now + 10000; }     /* not answered: again */
    if (m->sent_id && now - m->sent_at > (m->sent_what == AVS_RECSIZE ? 30000 : 9000)) {      /* (a size waits up to 20 s for the one before) */
        note(m, "No answer from the VTX", RED, now + 5000); m->goal[m->sent_what] = 0; m->sent_id = 0; changed = 1; }   /* (the receiver started again meanwhile) */
    /* without FCC the VTX may still have the power an earlier setting or another receiver gave it, and it keeps that: 25 mW is sent once to each, four seconds after its picture came. Not in the air */
    if (l->fcc) m->low = 0, m->low_at = 0;
    else if (strcmp(l->link, "video") || !l->vtx[0]) { if (m->low != 2) m->low_at = 0; }
    else if (!m->low_at) m->low_at = now + 4000;
    else if (!m->low && now >= m->low_at && !m->sent_id && !m->big_id && l->tel && !l->armed && !m->edit && send_order(m, h, AVS_POWER, 0, now)) m->low = 1;
    changed |= try_step(m, h, l, now);
    /* a size or rate: the VTX sets its camera up anew, and takes the next one 20 s after the last (the receiver waits with it) */
    if (m->big_id) {
        const int there = !strcmp(l->link, "video") && l->size == m->big_size && l->cam == m->big_fps, mine = l->cmd_id == m->big_id && l->cmd_state != AV_SENDING;
        if (there || (mine && l->cmd_state == AV_DONE)) { note(m, "Done", GREEN, now + 3000); m->big_id = 0; changed = 1; }
        else if (mine && l->cmd_state == AV_NO_ANSWER && !m->big_late) { m->big_late = now; note(m, "Waiting for the picture", AMBER, now + 8000); changed = 1; }   /* (seen live: done all the same) */
        else if ((mine && l->cmd_state != AV_NO_ANSWER) || (m->big_late && now - m->big_late > 8000) || now - m->big_at > 40000) {
            note(m, mine && l->cmd_state != AV_NO_ANSWER ? "Not possible now" : "No answer from the VTX", RED, now + 5000); m->big_id = m->mode_q = 0; changed = 1;
        }
        else if (l->hold > 0) {
            char s[64];
            char nm[24];
            snprintf(s, sizeof s, "%s in %d s: the VTX needs a pause", mode_name(m->big_size, m->big_fps, nm, sizeof nm), l->hold);
            if (strcmp(s, m->note)) changed = 1;
            note(m, s, AMBER, now + 2500);
        }
    }
    /* a mode's bitrate, once the picture has the mode's size and rate (only then the VTX has all it needs to go on) */
    if (m->mode_q && !m->big_id) {
        if (!strcmp(l->link, "video") && l->size == m->big_size && l->cam == m->big_fps) {
            const int q = m->mode_q - 1;
            m->mode_q = 0; changed = 1;                     /* (first: while it is set the session sends no other bitrate) */
            h->config(CFG[C_QUALITY].key, CFG[C_QUALITY].stored[q], 0);
        } else if (now - m->big_at > 60000) m->mode_q = 0;
    }
    /* what the picture shows is what the VTX has: kept, the next start opens the decoder for it */
    if (m->vtx[0] && !strcmp(l->vtx, m->vtx) && !strcmp(l->link, "video") && !m->big_id) {
        const int v[2] = { l->size, l->cam }, k[2] = { AVS_SIZE, AVS_FPS };
        int other = 0;
        for (int i = 0; i < 2; i++) if (v[i] && find(k[i], v[i]) >= 0 && (!m->known[k[i]] || m->value[k[i]] != v[i])) { m->value[k[i]] = v[i]; m->known[k[i]] = 1; other = 1; }
        if (other) values_save(m, h);
    }
    if (m->was_hunt && !l->hunt && l->hunted) {
        char s[64];
        snprintf(s, sizeof s, l->hunted == 1 ? "VTX found on %s" : "No VTX answered: calling on %s", ch_name(l, chan(l)));
        note(m, s, l->hunted == 1 ? GREEN : RED, now + (l->hunted == 1 ? 5000 : 9000));
    }
    if (m->was_hunt != l->hunt) { m->was_hunt = l->hunt; changed = 1; }
    if (m->quick && m->ask && now >= m->confirm_until) { m->ask = ASK_NONE; changed = 1; }
    if (m->note[0] && m->note_until && now > m->note_until) { m->note[0] = 0; changed = 1; }
    return changed;
}

/* the picture stops for these: not while the VTX says it is armed */
static int flying(av_menu *m, const av_live *l, int64_t now) {
    if (!l->tel || !l->armed) return 0;
    note(m, "Not while armed", RED, now + 4000);
    return 1;
}
/* size and rate: one order for both; a later one takes the place of one that still waits */
static int send_big(av_menu *m, const av_host *h, const av_live *l, int hh, int f, int64_t now) {
    char o[64];
    if (m->big_id && m->big_size == hh && m->big_fps == f) {            /* chosen already, on its way */
        if (l->hold > 0) { char nm[24]; snprintf(o, sizeof o, "%s in %d s: the VTX needs a pause", mode_name(hh, f, nm, sizeof nm), l->hold); note(m, o, AMBER, now + 2500); }
        else note(m, "Still sending", AMBER, now + 3000);
        return 0;
    }
    if (m->big_id && !l->hold) { note(m, "Still sending", AMBER, now + 3000); return 0; }
    snprintf(o, sizeof o, "size %d %d %d", hh == 720 ? 1280 : 1920, hh, f);
    const int big = h->order(o);
    if (big <= 0) { note(m, "The receiver is not running", RED, now + 4000); return 0; }
    m->big_id = big; m->big_size = hh; m->big_fps = f; m->big_at = now; m->big_late = 0; m->mode_q = 0;
    note(m, "Sending\xe2\x80\xa6", AMBER, now + 8000);
    return 1;
}
static void send_mode(av_menu *m, const av_host *h, const av_live *l, const av_config *c, int at, int64_t now) {
    const int q = MODE[at].quality, other = q != c->quality || (q == 3 && l->wide == 2);      /* (40 MHz did not hold: asked for again) */
    if (strcmp(l->link, "video")) { note(m, "No VTX connected", RED, now + 4000); return; }
    if (flying(m, l, now)) return;
    if (!m->big_id && MODE[at].size == l->size && MODE[at].fps == l->cam) {
        if (other) h->config(CFG[C_QUALITY].key, CFG[C_QUALITY].stored[q], 0);
        if (other && q == 3 && !wide_here(l)) note(m, "This channel has 24 Mbps: 50 on others", AMBER, now + 5000);
        else note(m, other ? "Done" : "The camera is set to this", other ? GREEN : SOFT, now + 2500);
        return;
    }
    if (send_big(m, h, l, MODE[at].size, MODE[at].fps, now) && other) m->mode_q = q + 1;
}
static void send_set(av_menu *m, const av_host *h, const av_live *l, int s, int at, int64_t now) {
    const int v = SET[s].o[at].v;
    if (s == AVS_TYPE) {                        /* kept here, with the VTX's number: it cannot be read from the VTX yet */
        if (!m->vtx[0]) { note(m, "No VTX connected", RED, now + 4000); return; }
        m->value[s] = v; m->known[s] = 1; values_save(m, h);
        note(m, v == MLT_MOONLIGHT ? "Done" : v ? "Done. Recording is not tested on this one yet" : "Then only 1080P60 and 720P60", v == MLT_MOONLIGHT ? GREEN : AMBER, now + 6000);
        return;
    }
    if (s == AVS_POWER && !mlc_power_ok(v, l->fcc)) { note(m, "More than 25 mW needs FCC Mode", RED, now + 4000); return; }
    if (strcmp(l->link, "video")) { note(m, "No VTX connected", RED, now + 4000); return; }
    if (s == AVS_SIZE || s == AVS_FPS) {        /* as in the stock menus: 1080p has the standard frame rate, the high one 720p; back from there it is 1080p again */
        int hh = s == AVS_SIZE ? v : m->big_id ? m->big_size : l->size ? l->size : 1080, f = s == AVS_FPS ? v : m->big_id ? m->big_fps : l->cam ? l->cam : 60;
        if (s == AVS_SIZE && hh == 1080) f = 60;
        if (s == AVS_FPS && f == 100) hh = 720;
        if (s == AVS_FPS && f == 60 && (m->big_id ? m->big_fps : l->cam) == 100) hh = 1080;
        if (!m->big_id && hh == l->size && f == l->cam) { note(m, "The camera is set to this", SOFT, now + 2500); return; }   /* (the VTX would not answer) */
        (void)send_big(m, h, l, hh, f, now);
        return;
    }
    if (s == AVS_RECSIZE || s == AVS_EIS) {     /* its picture stops for 2 to 4 s */
        if (flying(m, l, now)) return;
        if (l->rec_vtx || (l->tel && l->rec == 1)) { note(m, "Stop the recording first", RED, now + 4000); return; }
        if (s == AVS_EIS && v && m->known[AVS_RECSIZE] && m->value[AVS_RECSIZE] / 1000 != 1520) { note(m, "Only when recording at 2.7K", RED, now + 4000); return; }
        if (!m->sent_id && send_order(m, h, s, at, now)) { note(m, "Sending\xe2\x80\xa6 the picture stops for some 3 s", AMBER, now + 12000); return; }
    }
    if (tried(s)) {                             /* kept: the VTX may have it already, or gets it after the one under way */
        if (!m->sent_id && m->known[s] && m->value[s] == v) { m->goal[s] = 0; note(m, "Done", GREEN, now + 3000); return; }
        m->goal[s] = at + 1; m->due[s] = now;
        note(m, "Sending\xe2\x80\xa6", AMBER, now + 8000);
        (void)try_step(m, h, l, now);
        return;
    }
    if (m->sent_id) { note(m, "Still sending", AMBER, now + 3000); return; }
    if (send_order(m, h, s, at, now)) note(m, "Sending\xe2\x80\xa6", AMBER, now + 8000);
}
static void apply(av_menu *m, const av_host *h, const av_live *l, const cell *k, int at, int64_t now) {
    if (k->kind == K_SET) {
        if ((k->arg == AVS_SIZE || k->arg == AVS_FPS) && flying(m, l, now)) return;
        send_set(m, h, l, k->arg, at, now);
    } else if (k->kind == K_CFG) {
        if (CFG[k->arg].restart && flying(m, l, now)) return;
        h->config(CFG[k->arg].key, CFG[k->arg].stored[at], CFG[k->arg].restart);
        if (k->arg == C_QUALITY && at == 3 && !wide_here(l)) note(m, "This channel has 24 Mbps: 50 on others", AMBER, now + 5000);
        else if (k->arg == C_FCC && !at) note(m, "FCC off: 4 channels, 25 mW", GREEN, now + 5000);
        else if (k->arg == C_AUTO) note(m, at ? "The quietest channel is used" : "The channel stays as it is", GREEN, now + 4000);
        else note(m, CFG[k->arg].restart ? "Receiver starts again" : "Done", GREEN, now + 3000);
    }
}
static void rec_press(av_menu *m, const av_host *h, const av_live *l, int64_t now) {
    if (m->sent_id && m->sent_what == AVS_RECSIZE) { note(m, "The VTX is changing its recording", AMBER, now + 3000); return; }
    note(m, av_records(l) ? "Stopping\xe2\x80\xa6" : "Starting\xe2\x80\xa6", AMBER, now + 1500);
    h->record();
}
/* how busy a channel was: 0 (free) .. 4 */
static int crowded(const av_live *l, int ch) {
    double low = 1e9;
    for (int i = 0; i < AV_CHANNELS; i++) if (l->scan[i].have && l->scan[i].low < low) low = l->scan[i].low;
    /* by the share of the time in which someone sends; one who sends all the time shows in the quietest moments, against the other channels */
    const double over = l->scan[ch].low - low;
    const int a = over >= 12 ? 4 : over >= 8 ? 3 : over >= 5 ? 2 : 0, b = l->scan[ch].busy >= 50 ? 4 : l->scan[ch].busy >= 25 ? 3 : l->scan[ch].busy >= 10 ? 2 : l->scan[ch].busy >= 3 ? 1 : 0;
    return a > b ? a : b;
}
static const char *const CROWD[] = { "Free", "Quiet", "Some traffic", "Busy", "Very busy" };
static uint32_t crowd_tone(int n) { return n <= 1 ? GREEN : n == 2 ? AMBER : RED; }

/* ---- ml-status key=value ... ---- */
void av_parse(av_live *l, const char *s) {
    l->tel = 0; l->rec = -1; l->bind = 0; l->hold = 0; l->fresh = 0; l->two = 0; l->osd = 0; l->rad = 0;
    while ((s = strchr(s, ' '))) {
        char k[12], v[16];
        s++;
        if (sscanf(s, "%11[a-z]=%15[^ \n]", k, v) != 2) continue;
        const int n = atoi(v);
        if (!strcmp(k, "link")) snprintf(l->link, sizeof l->link, "%.11s", v);
        else if (!strcmp(k, "ok")) l->ok = n;
        else if (!strcmp(k, "kbps")) l->kbps = n;
        else if (!strcmp(k, "mod")) l->mod = n;
        else if (!strcmp(k, "wide")) l->wide = n;
        else if (!strcmp(k, "fps")) l->fps = n;
        else if (!strcmp(k, "gap")) l->gap = n;
        else if (!strcmp(k, "ms")) l->ms = n;
        else if (!strcmp(k, "dist")) l->dist = n;
        else if (!strcmp(k, "bars")) l->bars = n;
        else if (!strcmp(k, "level")) l->level = n;
        else if (!strcmp(k, "mv")) { l->mv = n; l->tel = 1; if (n > l->mv_top) l->mv_top = n; }
        else if (!strcmp(k, "temp")) l->temp = n;
        else if (!strcmp(k, "amp")) l->amp = n;
        else if (!strcmp(k, "chip")) { l->chip = n; l->rad = 1; }
        else if (!strcmp(k, "snr")) l->snr = n;
        else if (!strcmp(k, "standby")) l->standby = n;
        else if (!strcmp(k, "armed")) l->armed = n;
        else if (!strcmp(k, "rec")) l->rec = n;
        else if (!strcmp(k, "room")) l->room = n;
        else if (!strcmp(k, "vtx")) { if (strncmp(l->vtx, v, 8)) l->mv_top = l->mv; snprintf(l->vtx, sizeof l->vtx, "%.8s", v); }
        else if (!strcmp(k, "size")) l->size = n;
        else if (!strcmp(k, "cam")) l->cam = n;
        else if (!strcmp(k, "bind")) l->bind = n;
        else if (!strcmp(k, "hold")) l->hold = n;
        else if (!strcmp(k, "two")) l->two = n;
        else if (!strcmp(k, "osd")) l->osd = n;
        else if (!strcmp(k, "top")) l->osd_top = strtoull(v, NULL, 16);
        else if (!strcmp(k, "low")) l->osd_low = strtoull(v, NULL, 16);
        else if (!strcmp(k, "new")) l->fresh = 1, snprintf(l->bound, sizeof l->bound, "%.8s", v);
        else if (!strcmp(k, "cmd")) (void)sscanf(v, "%d:%d", &l->cmd_id, &l->cmd_state);
    }
    /* The first frames carry the new ID before the receiver confirms a stable link. */
    if (l->bind != AV_BIND_OK) l->bound[0] = 0;
    if (l->rad) l->heat = mlh_level(l->heat, l->amp, l->chip, &l->hot);      /* (else as it was: the session forgets it after a while) */
}
