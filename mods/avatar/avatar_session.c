/*
 * avatar_session.c — a Walksnail Avatar session, from the AVATAR row in Select Aircraft (or the mod's page) until it is left. Runs
 * `fpvos_view ml-link` (the receiver: it stops DJI's radio, beacons, links, decodes on the DSP and shows the picture), again if it stops,
 * reads what it prints and shows it: a log file, Home's status row, and over the picture (core.display's overlay card) the feed row, with
 * "Overlay Logs" also the log. The joystick pushed up opens the quick bar, pressed the menu (avatar_menu.c, popups): their orders go to the
 * receiver's stdin, or it starts again with other options (channel, scan, modulation). The GUI's lease, with these keys, is held here.
 * Left by holding Back, or on run/avatar/leave (another aircraft chosen, the page's Stop). DJI's firmware is put back in every case;
 * if this process is killed, preload/guard.c does it. run/avatar/session.lock is held from the start until DJI's radio is back.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "avatar_menu.h"
#include "avatar_radio.h"
#include "ml_four.h"
#include "radio_fpvos.h"
#include "tg_contract.h"
#include "tg_popup.h"
#include "tg_status.h"
#include "tg_ui.h"
#include "tgc.h"

#define VIEW TG_PATH_CURRENT TG_AVATAR_VIEW
#define ASSETS TG_PATH_CURRENT TG_AVATAR_ASSETS
#define TABLES ASSETS "/ml_tables.bin"
#define STOP_MS 45000
#define RUN_S 3600                          /* the receiver's longest run; then it is started again */
#define FAILS 3                             /* ends within a minute of a start, in a row, until the session gives up */
#define BACK_MS 1500                        /* Back held this long leaves (as in tinkerglass's apps) */
#define DATA_DIR TG_PATH_DATA "/avatar"     /* the bound VTX, and what each VTX was sent */
#define IDLE_QUICK 10000                    /* the quick bar and the menu close by themselves */
#define IDLE_MENU 30000
#ifndef AVATAR_VERSION
#define AVATAR_VERSION "0.9.4"
#endif

static char g_run[256], g_root[256];
static int g_radio = -1;
static FILE *g_log;
static volatile sig_atomic_t g_quit;
static av_live L = { .link = "off", .battery = -1, .ms = -1, .dist = -1, .gap = -1, .rec = -1, .channel = MLC_CHP };
static av_config C;
static av_menu M;
static int64_t g_said;                      /* the last ml-status line */
static int g_dry;                   /* --dry: the transmitter stays off (no --live-tx), for tests from the shell */

static void on_signal(int s) { (void)s; g_quit = 1; }

static int64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void path_in(char *out, size_t n, const char *dir, const char *name) { snprintf(out, n, "%s/%s", dir, name); }

static int lock_held(const char *path) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const int held = flock(fd, LOCK_SH | LOCK_NB) != 0;
    close(fd);
    return held;
}

/* ---- log ---- */

static int64_t g_t0;

/* Goes on in run/avatar/avatar.log; the full ones before it are kept as avatar.log.1 (the latest) to .4: one was 7 minutes of a flight, and the next flight pushed it out */
static void log_open(void) {
    char p[320], old[336], older[336];
    struct stat st;
    path_in(p, sizeof p, g_run, TG_FPVOS_LOG_FILE);
    if (g_log || (stat(p, &st) == 0 && st.st_size > TG_AVATAR_LOG_MAX_BYTES / 2)) {
        if (g_log) fclose(g_log);
        for (int i = TG_AVATAR_LOGS_KEPT; i > 0; i--) {
            snprintf(older, sizeof older, "%s.%d", p, i);
            if (i > 1) snprintf(old, sizeof old, "%s.%d", p, i - 1); else snprintf(old, sizeof old, "%s", p);
            (void)rename(old, older);
        }
    }
    g_log = fopen(p, "ae");
}

static void logf_(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    const double t = (mono_ms() - g_t0) / 1000.0;
    if (g_log) {
        if (ftell(g_log) > TG_AVATAR_LOG_MAX_BYTES) log_open();
        fprintf(g_log, "%8.2f  %s\n", t, line);
        fflush(g_log);
    }
    printf("%8.2f  %s\n", t, line);
    fflush(stdout);
}

/* ---- what the receiver says, digested ---- */

#define EVENTS 6
static struct {
    const char *state;          /* one word */
    uint32_t tone;              /* the card's dot */
    char ev[EVENTS][96];        /* the last events, newest last */
    int nev;
    int banks, ok, kb[4];       /* the last second's decode */
    double carrier;
    int gain0, gain1;
    int lag;
    int have_dec;
    char why[96];               /* why it ended */
} D = { .state = "Starting", .tone = TG_UI_DOT_AMBER };

static void event(const char *s) {
    if (D.nev == EVENTS) { memmove(D.ev[0], D.ev[1], sizeof D.ev[0] * (EVENTS - 1)); D.nev--; }
    snprintf(D.ev[D.nev++], sizeof D.ev[0], "%s", s);
}

static void hunt_said(int mhz, const char *what);
static void channel_said(int mhz, const char *what);
static int g_other_size;            /* the receiver could not open the decoder for a new picture size: it starts again with it */

/* Fewer antennas than were asked for (ml_four.h): the receiver starts again, which loads the radio's program anew, but never while armed */
static ml_four g_four;
static int g_two;                   /* it is to start again for that */
static void ants_said(int now, int want) {
    const int few = mln_few(&g_four);
    mln_said(&g_four, now, want, mono_ms());
    if (mln_few(&g_four) && !few) { logf_("Only %d of %d antennas receive", now, want); event("Only two antennas receive"); }
}
static void ants_look(int64_t t) {
    if (!mln_due(&g_four, t, L.tel, L.armed)) return;
    g_two = 1;
    logf_("Two antennas only, %d were asked for: the receiver starts again", g_four.want); event("Two antennas only: the receiver starts again");
}
static void digest(const char *line) {
    const char *p;
    double t;
    int a, b, c, d;
    if (sscanf(line, "ml-hunt mhz=%d", &a) == 1) { hunt_said(a - 3, line); return; }
    if (sscanf(line, "ml-channel mhz=%d", &a) == 1) { channel_said(a, line); return; }
    if (sscanf(line, "ml-size %d", &a) == 1) { L.size = a; g_other_size = 1; event("Another picture size: the receiver starts again"); return; }
    if (sscanf(line, "ml-ants %d of %d", &a, &b) == 2) { ants_said(a, b); return; }
    if (!strncmp(line, "ml-scan ", 8)) {
        double db, low;
        if (sscanf(line, "ml-scan mhz=%d db=%lf low=%lf busy=%d", &a, &db, &low, &b) == 4) {
            for (int i = 0; i < AV_CHANNELS; i++) if (ml_channels[i].mhz + 3 == a) { L.scan[i].have = 1; L.scan[i].db = db; L.scan[i].low = low; L.scan[i].busy = b; }
        } else if (strstr(line, "done")) { L.scanning = 0; L.scanned = 1; event("Channels scanned"); }
        return;
    }
    if (sscanf(line, "ml-decode: %lf s  gain %d/%d dB, carrier %lf", &t, &a, &b, &D.carrier) == 4) {
        D.gain0 = a, D.gain1 = b;
        if ((p = strstr(line, "| banks ")) && sscanf(p, "| banks %d: corrected %d", &a, &b) == 2) D.banks = a, D.ok = b, D.have_dec = 1;
        return;
    }
    if ((p = strstr(line, "corrected by bank of the cycle:")) && sscanf(p, "corrected by bank of the cycle: %d %d %d %d", &a, &b, &c, &d) == 4) {
        D.kb[0] = a, D.kb[1] = b, D.kb[2] = c, D.kb[3] = d;
        return;
    }
    if (!strncmp(line, "ml-view:", 8) || !strncmp(line, "ml-decode:", 10) || !strncmp(line, "ml-capture:", 11) || !strncmp(line, "ml-lost:", 8)) return;   /* every second: not events */
    if (strstr(line, "state 04,")) { D.state = "Linked"; D.tone = TG_UI_DOT_GREEN; }
    if (strstr(line, "Moonlight mode on")) { D.state = "Video"; D.tone = TG_UI_DOT_GREEN; if ((p = strstr(line, "lag "))) D.lag = atoi(p + 4); }
    if (strstr(line, "schedule running")) { D.state = "Beacon"; D.tone = TG_UI_DOT_AMBER; }
    if (strstr(line, "not heard")) { D.state = "Lost"; D.tone = TG_UI_DOT_AMBER; }
    if (strstr(line, "FAILED") || strstr(line, "NOT restored")) { D.state = "Error"; D.tone = TG_UI_DOT_RED; snprintf(D.why, sizeof D.why, "%.90s", line); }
    if (strstr(line, "DJI's radio restored")) { D.state = "Ended"; D.tone = TG_UI_DOT_GREY; }
    /* an event: shortened, without the tool's prefix and the time it gives */
    const char *s = line;
    if (!strncmp(s, "ml-link: ", 9)) s += 9;
    while (*s == ' ' || (*s >= '0' && *s <= '9') || *s == '.') s++;
    if (*s == 's' && s[1] == ' ') s += 2;
    while (*s == ' ') s++;
    if (*s) event(s);
}

/* ---- Home ---- */

static void home(void) {
    static char last[1024];
    char path[300], text[1024], value[64], detail[160];
    if (D.have_dec && D.banks) snprintf(value, sizeof value, "%s, %d%%", D.state, 100 * D.ok / D.banks);
    else snprintf(value, sizeof value, "%s", D.state);
    snprintf(detail, sizeof detail, "%s", D.nev ? D.ev[D.nev - 1] : "");
    const char *tone = D.tone == TG_UI_DOT_GREEN ? "green" : D.tone == TG_UI_DOT_RED ? "red" : D.tone == TG_UI_DOT_GREY ? "grey" : "amber";
    int n = tg_status_self(text, sizeof text);
    if (n < 0 || (size_t)n >= sizeof text) return;
    static int64_t reported;
    static char video[128];
    const int live = !strcmp(L.link, "video") && L.gap >= 0 && L.gap < 500 && L.fps > 0 &&
        (!strcmp(D.state, "Video") || !strcmp(D.state, "Linked") || !strcmp(D.state, "Beacon"));
    if (!live) video[0] = 0;
    else if (!video[0] || g_said - reported >= TG_AVATAR_VIDEO_REPORT_MS) {
        reported = g_said;
        snprintf(video, sizeof video, "video=%lld %d %d %d %d %d %d %d %d\n", (long long)reported,
                 ml_channels[L.channel].mhz, L.size, L.cam, L.fps, L.kbps, L.ms, L.bars, L.heat);
    }
    snprintf(text + n, sizeof text - (size_t)n, "tone=%s\nvalue=%s\ndetail=%s\nshort=%s\npill=picture %s -\n%s", tone, value, detail, D.state, tone, video);
    if (!strcmp(text, last)) return;
    path_in(path, sizeof path, g_run, TG_HOME_STATUS);
    if (tg_status_store(path, text) == 0) snprintf(last, sizeof last, "%s", text);
}

/* ---- the settings ---- */

/* Storing waits until the value is in the flash, which took 4 s while something else was writing there (2026-12-29); the menu and the row must not stand still for that.
 * So a thread stores, and until it is done a value is taken from here */
static struct { pthread_mutex_t mu; pthread_cond_t cv; int runs, n; struct { char key[24], value[24]; } it[TG_LIMIT_SETTINGS_FIELDS]; char bad[120]; } g_sv = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static void *saver(void *u) {
    (void)u;
    pthread_mutex_lock(&g_sv.mu);
    for (;;) {
        while (!g_sv.n) pthread_cond_wait(&g_sv.cv, &g_sv.mu);
        char k[24], v[24], bad[64] = ""; int reload = 0; const char *const kp = k, *const vp = v;
        snprintf(k, sizeof k, "%s", g_sv.it[0].key); snprintf(v, sizeof v, "%s", g_sv.it[0].value);
        pthread_mutex_unlock(&g_sv.mu);
        const int bad_ = tgc_cfg_set("avatar", 1, &kp, &vp, &reload, bad, sizeof bad) < 0, why = errno;
        pthread_mutex_lock(&g_sv.mu);
        if (bad_) snprintf(g_sv.bad, sizeof g_sv.bad, "%s=%s could not be stored (%s %s)", k, v, strerror(why), bad);
        if (!strcmp(g_sv.it[0].value, v)) memmove(&g_sv.it[0], &g_sv.it[1], (size_t)--g_sv.n * sizeof g_sv.it[0]);     /* (else it was changed again meanwhile: once more) */
    }
    return NULL;
}
static void save_later(const char *key, const char *value) {
    pthread_mutex_lock(&g_sv.mu);
    int i = 0; pthread_t t;
    while (i < g_sv.n && strcmp(g_sv.it[i].key, key)) i++;
    if (i < (int)(sizeof g_sv.it / sizeof g_sv.it[0])) {
        snprintf(g_sv.it[i].key, sizeof g_sv.it[i].key, "%s", key); snprintf(g_sv.it[i].value, sizeof g_sv.it[i].value, "%s", value);
        if (i == g_sv.n) g_sv.n++;
    } else snprintf(g_sv.bad, sizeof g_sv.bad, "%s=%s could not be stored (too many at once)", key, value);
    if (!g_sv.runs && pthread_create(&t, NULL, saver, NULL) == 0) { pthread_detach(t); g_sv.runs = 1; }
    pthread_cond_broadcast(&g_sv.cv);
    pthread_mutex_unlock(&g_sv.mu);
}
static void save_said(void) {
    char t[120] = "";
    pthread_mutex_lock(&g_sv.mu);
    if (g_sv.bad[0]) { snprintf(t, sizeof t, "%s", g_sv.bad); g_sv.bad[0] = 0; }
    pthread_mutex_unlock(&g_sv.mu);
    if (t[0]) logf_("menu: %s", t);
}
/* the session ends: what is still to be stored, for 10 s at most */
static void save_all(void) {
    const int64_t until = mono_ms() + 10000; int left = 1;
    while (left) {
        pthread_mutex_lock(&g_sv.mu); left = g_sv.runs ? g_sv.n : 0; pthread_mutex_unlock(&g_sv.mu);
        if (left && mono_ms() > until) { logf_("%d values could not be stored in time", left); break; }
        if (left) usleep(20000);
    }
    save_said();
}
static int read_config(const char *key, char *out, size_t cap, const char *dflt) {
    char line[160];
    const size_t n = strlen(key);
    int waits = 0;                              /* looked for before the file is read: what is gone from the list is in the file */
    pthread_mutex_lock(&g_sv.mu);
    for (int i = 0; i < g_sv.n; i++) if (!strcmp(g_sv.it[i].key, key)) { snprintf(out, cap, "%s", g_sv.it[i].value); waits = 1; }
    pthread_mutex_unlock(&g_sv.mu);
    if (waits) return 0;
    FILE *f = fopen(TG_PATH_CONFIG "/" TG_FPVOS_CONF_FILE, "re");
    snprintf(out, cap, "%s", dflt);
    while (f && fgets(line, sizeof line, f)) {
        if (strncmp(line, key, n) || line[n] != '=') continue;
        line[strcspn(line, "\r\n")] = 0;
        snprintf(out, cap, "%s", line + n + 1);
    }
    if (f) fclose(f);
    return 0;
}
#include "avatar_settings.inc"

/* ---- the lease of the GUI: shown over the picture as it is, the joystick's press and its push up are ours ---- */

static int g_lease = -1;
static char g_lease_path[300];
static int lease_take(void) {
    char ack[300];
    path_in(g_lease_path, sizeof g_lease_path, g_root, TG_FILE_GUI_HIDE);
    path_in(ack, sizeof ack, g_root, TG_FILE_GUI_HIDDEN);
    for (int tries = 0; tries < 10; tries++) {
        const int fd = open(g_lease_path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
        if (fd < 0) return -1;
        if (flock(fd, LOCK_EX | LOCK_NB) < 0) { close(fd); return -1; }          /* another app shows its picture */
        struct stat a, b;                       /* core.display removes unheld files: is ours still the named one? */
        if (fstat(fd, &a) || stat(g_lease_path, &b) || a.st_ino != b.st_ino || a.st_dev != b.st_dev) { close(fd); continue; }
        char line[64];
        memset(line, ' ', sizeof line);
        const int n = snprintf(line, sizeof line, "%d alpha=255 keys=%d,%d,%d", (int)getpid(), TG_KEY_UP_CODE, TG_KEY_OK_CODE, TG_KEY_BACK_CODE);
        line[n] = ' ';
        line[sizeof line - 1] = '\n';
        if (ftruncate(fd, 0) < 0 || pwrite(fd, line, sizeof line, 0) < 0) { close(fd); return -1; }
        for (int i = 0; i < 50; i++) {
            if (access(ack, F_OK) == 0) { g_lease = fd; return 0; }
            usleep(20000);
        }
        unlink(g_lease_path);
        close(fd);
        return -1;
    }
    return -1;
}
static void lease_give(void) {
    if (g_lease < 0) return;
    unlink(g_lease_path);
    close(g_lease);
    g_lease = -1;
}

/* ---- over the picture ---- */

#define CARD_X 48
#define CARD_Y 48
#define CARD_W 820
#define CARD_H 330
enum { O_OFF, O_MSG, O_FEED, O_LOGS, O_LOST, O_TOP, O_HEAT };
#define LOST_X 460                              /* the warning, in the middle of the picture (the log's card is above it) */
#define LOST_Y 410
#define LOST_W 1000
#define LOST_H 190
#define HEAT_Y 780                              /* the heat warning, low in the picture */
static const struct { int x, y, w, h; } BOX[] = {
    [O_MSG] = { 360, 600, 1200, 140 }, [O_FEED] = { 0, AV_FEED_Y, TG_UI_W, AV_FEED_H }, [O_LOGS] = { 0, CARD_Y, TG_UI_W, TG_UI_H - CARD_Y },
    [O_LOST] = { 0, LOST_Y, TG_UI_W, TG_UI_H - LOST_Y }, [O_TOP] = { 0, 0, TG_UI_W, 54 }, [O_HEAT] = { 0, HEAT_Y, TG_UI_W, TG_UI_H - HEAT_Y } };

static struct {
    tg_ui *ui;
    int lock, mode;
    tg_popup_hdr *map;
    size_t len;
    char path[300];
} O = { .lock = -1 };

static void overlay_off(void) {
    if (O.map) { munmap(O.map, O.len); O.map = NULL; unlink(O.path); }
    if (O.lock >= 0) { close(O.lock); O.lock = -1; }
    O.mode = O_OFF;
}
static int overlay_open(int mode) {
    char lock[300];
    if (O.mode == mode) return 0;
    overlay_off();
    if (mode == O_OFF) return 0;
    if (!O.ui && !(O.ui = tg_ui_open_canvas("avatar_overlay"))) return -1;
    path_in(lock, sizeof lock, g_root, TG_FILE_OVERLAY_LOCK);
    path_in(O.path, sizeof O.path, g_root, TG_FILE_OVERLAY);
    if ((O.lock = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644)) < 0) return -1;
    if (flock(O.lock, LOCK_EX | LOCK_NB) < 0) { close(O.lock); O.lock = -1; return -1; }   /* another card (Analog's HUD): try later */
    char tmp[310];
    snprintf(tmp, sizeof tmp, "%s.new", O.path);
    const size_t len = sizeof(tg_popup_hdr) + (size_t)BOX[mode].w * (size_t)BOX[mode].h * 4;
    /* TWGlass opens overlays with O_NOFOLLOW. Publish a fully allocated frame as Analog does. */
    unlink(tmp);
    const int fd = open(tmp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) { overlay_off(); return -1; }
    tg_popup_hdr *m = posix_fallocate(fd, 0, (off_t)len) == 0 ? mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (m == MAP_FAILED) { unlink(tmp); overlay_off(); return -1; }
    *m = (tg_popup_hdr){ .magic = TG_POPUP_MAGIC, .x = BOX[mode].x, .y = BOX[mode].y, .w = BOX[mode].w, .h = BOX[mode].h };
    if (rename(tmp, O.path) < 0) { munmap(m, len); unlink(tmp); overlay_off(); return -1; }
    O.map = m;
    O.len = len;
    O.mode = mode;
    av_clear(O.ui, 0, 0, TG_UI_W, TG_UI_H);
    return 0;
}
/* only x, y, w, h of the screen can have changed */
static void overlay_push(int x, int y, int w, int h) {
    if (!O.map) return;
    const tg_popup_rect r = { x - O.map->x, y - O.map->y, x - O.map->x + w, y - O.map->y + h };
    tg_popup_write_region(O.map, tg_ui_pixels(O.ui) + (size_t)O.map->y * TG_UI_W + O.map->x, TG_UI_W, r, O.map->h);
}

static void message_draw(const char *text, int alpha) {
    if (O.mode != O_MSG) return;
    const int w = tg_ui_text_width(O.ui, TG_FONT_TITLE, text) + 200 < 700 ? 700 : BOX[O_MSG].w;
    av_hello(O.ui, 960 - w / 2, BOX[O_MSG].y, w, BOX[O_MSG].h, alpha, text);
    overlay_push(BOX[O_MSG].x, BOX[O_MSG].y, BOX[O_MSG].w, BOX[O_MSG].h);
}
static void feed_draw(void) {
    if (O.mode == O_TOP) {
        av_clear(O.ui, 0, 0, TG_UI_W, 54);
        if (C.feed) av_feed_at(O.ui, &L, &C, AV_FEED_TOP);
        overlay_push(0, 0, TG_UI_W, 54);
        return;
    }
    if (O.mode != O_FEED && O.mode != O_LOGS && O.mode != O_LOST && O.mode != O_HEAT) return;
    av_clear(O.ui, 0, AV_FEED_Y, TG_UI_W, AV_FEED_H);
    if (C.feed) av_feed_at(O.ui, &L, &C, av_feed_where(&L, &C) == AV_FEED_USUAL ? AV_FEED_USUAL : AV_FEED_LOW);
    overlay_push(0, AV_FEED_Y, TG_UI_W, AV_FEED_H);
}
static void logs_draw(int64_t ran_ms) {
    if (O.mode != O_LOGS) return;
    av_clear(O.ui, CARD_X, CARD_Y, CARD_W, CARD_H);
    tg_ui_rect(O.ui, CARD_X, CARD_Y, CARD_W, CARD_H, 18, 0xe6090e16u);
    char s[160], b[64];
    uint32_t tone = D.tone;
    const char *state = strcmp(L.link, "off") ? av_status(&L, &C, &tone, b, sizeof b) : D.state;      /* as in the feed row */
    tg_ui_rect(O.ui, CARD_X + 22, CARD_Y + 26, 18, 18, 9, tone);
    snprintf(s, sizeof s, "OPEN AVATAR   %s   %d:%02d", state, (int)(ran_ms / 60000), (int)(ran_ms / 1000 % 60));
    tg_ui_text(O.ui, TG_FONT_STRONG, CARD_X + 54, CARD_Y + 16, s, 0xfff6f3ecu);
    int y = CARD_Y + 62;
    const int lh = tg_ui_line_height(O.ui, TG_FONT_SMALL) + 2;
    if (D.have_dec) {
        snprintf(s, sizeof s, "banks/s %d of %d (%d%%)   by bank %d %d %d %d", D.ok, D.banks, D.banks ? 100 * D.ok / D.banks : 0,
                 D.kb[0], D.kb[1], D.kb[2], D.kb[3]);
        tg_ui_text(O.ui, TG_FONT_SMALL, CARD_X + 22, y, s, 0xfff6f3ecu);
        y += lh;
        snprintf(s, sizeof s, "carrier %+.0f Hz   gain %+d / %+d dB   lag %d", D.carrier, D.gain0, D.gain1, D.lag);
        tg_ui_text(O.ui, TG_FONT_SMALL, CARD_X + 22, y, s, 0xffb0bac9u);
        y += lh;
    }
    tg_ui_text(O.ui, TG_FONT_SMALL, CARD_X + 22, CARD_Y + CARD_H - lh - 8, "Hold Back to return to DJI", 0xffffb020u);
    y += 6;
    for (int i = D.nev > 4 ? D.nev - 4 : 0; i < D.nev && y + 2 * lh < CARD_Y + CARD_H; i++, y += lh) {
        char e[72];
        snprintf(e, sizeof e, "%.70s", D.ev[i]);
        tg_ui_text(O.ui, TG_FONT_SMALL, CARD_X + 22, y, e, i == D.nev - 1 ? 0xfff6f3ecu : 0xffb0bac9u);
    }
    overlay_push(CARD_X, CARD_Y, CARD_W, CARD_H);
}
/* The picture is gone: said over it, whatever else is shown (a frozen picture looks like a good one). Once a second brighter */
static void lost_draw(int64_t now) {
    static int shown;
    if (O.mode != O_LOST && O.mode != O_LOGS) { shown = 0; return; }
    if (!L.lost) { if (shown) { av_clear(O.ui, LOST_X, LOST_Y, LOST_W, LOST_H); overlay_push(LOST_X, LOST_Y, LOST_W, LOST_H); } shown = 0; return; }
    char s[96];
    snprintf(s, sizeof s, "No picture from the VTX for %d s  -  calling it on %s", L.lost - 1, mlc_name(L.channel, L.fcc));
    av_warning(O.ui, LOST_X, LOST_Y, LOST_W, LOST_H, "SIGNAL LOST", s, now / 500 % 2 == 0);
    overlay_push(LOST_X, LOST_Y, LOST_W, LOST_H);
    shown = 1;
}
/* The goggles' radio is critically hot: said over the picture, a while and again and again (mlh_box()); the link goes on as it is. The row under the picture says it all the time */
static int g_heat_box;
static void heat_draw(int64_t now) {
    static int shown;
    if (O.mode != O_HEAT && O.mode != O_LOST && O.mode != O_LOGS) { shown = 0; return; }
    if (!g_heat_box) { if (shown) { av_clear(O.ui, LOST_X, HEAT_Y, LOST_W, LOST_H); overlay_push(LOST_X, HEAT_Y, LOST_W, LOST_H); } shown = 0; return; }
    char s[96];
    snprintf(s, sizeof s, "Radio at %d \xc2\xb0""C: land now, then let it cool", L.hot);
    av_warning(O.ui, LOST_X, HEAT_Y, LOST_W, LOST_H, "RADIO OVERHEATING", s, now / 500 % 2 == 0);
    overlay_push(LOST_X, HEAT_Y, LOST_W, LOST_H);
    shown = 1;
}
static void heat_look(int64_t now) {
    static int was; static int64_t since, known;
    if (L.rad) known = now;
    else if (L.heat != MLH_FINE && now - known > 10000) { L.heat = was = MLH_FINE; logf_("the radio's temperature is not known any more"); }
    if (L.heat != was) {
        if (L.heat == MLH_LAND) { since = now; event("The goggles' radio is overheating: land now"); }
        else if (L.heat == MLH_HOT && was == MLH_FINE) event("The goggles' radio is hot");
        logf_("the goggles' radio: %d C, %s (amplifiers %d C, chip %d C); the link goes on", L.hot, L.heat == MLH_LAND ? "critical, the pilot is told to land" : L.heat ? "hot, said in the feed row" : "not hot any more", L.amp, L.chip);
        was = L.heat;
    }
    g_heat_box = L.heat == MLH_LAND && mlh_box(now - since);
}
/* Is it? It was there for 2 s, and nothing good has come for half a second. Not while we took it away ourselves (another channel, a scan, pairing) or
 * the VTX changes its picture's size or its channel's width, until the picture is back from that. At 40 MHz a change of channel is no excuse: it takes 0.01 s,
 * and Avatar looks for an unplugged VTX on another channel first (the warning came 6 s late, rehearsal 2026-12-29) */
static int g_moving;                            /* it is being taken to another channel */
static void lost_look(int64_t now, int away) {
    static int64_t since, last, busy;           /* the picture is there since; was there last; we were at it last */
    static int back;                            /* the picture has come back from the change under way */
    const int there = !strcmp(L.link, "video") && L.gap >= 0 && L.gap < 500, was = L.lost, change = L.to_size || L.wide == 3 || now < M.still;
    if (away || L.hunt || L.scanning || (L.bind >= AV_BIND_WAIT && L.bind < AV_BIND_OK)) since = busy = 0;                    /* it counts anew */
    if (!change) back = 0;
    else if (there && now - last > 500) back = 1, busy = 0;
    if ((change && !back) || (g_moving && L.wide != 1)) busy = now;
    g_moving = 0;
    if (there) { if (!since || now - last > 2000) since = now; last = now; }
    if (there || !since || (!was && (last - since < 2000 || (busy && now - busy < 6000)))) L.lost = 0;
    else L.lost = (int)((now - last) / 1000) + 1;
    if (!was && L.lost) { logf_("the VTX's signal is lost: warning shown"); event("The VTX's signal is lost"); }
    else if (was && !L.lost) logf_("the warning is gone after %d s%s", was - 1, there ? ": the picture is back" : "");
}
static int file_in_root(const char *name) {
    char p[320];
    path_in(p, sizeof p, g_root, name);
    return access(p, F_OK) == 0;
}
/* A message that stays for a while: what went wrong */
static void message_for(const char *text, int ms) {
    for (int i = 0; i < 40 && file_in_root(TG_FILE_UI_BUSY); i++) usleep(100000);   /* (no card shows while a menu of DJI's is open) */
    if (overlay_open(O_MSG) != 0) return;
    message_draw(text, 255);
    usleep((useconds_t)ms * 1000u);
    overlay_off();
}
/* DJI's own battery sign goes while ours is there (preload/stock_osd.c looks for this file) */
static void feed_flag(int on) {
    static int was = -1;
    char p[320];
    if (on == was) return;
    path_in(p, sizeof p, g_run, TG_AVATAR_FEED_ROW);
    if (on) { const int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644); if (fd >= 0) close(fd); } else (void)unlink(p);
    was = on;
}

#include "avatar_link.inc"

/* ---- recording: ml_rec.h says when, here is what it needs to know and what it asks for ----
 * The goggles' own recorder runs in DJI's UI (preload/record.c). In the run folder: rec_on is ours, it is to record; rec_runs is its answer; rec_press: the goggles'
 * record button, or Record in DJI's shortcut bar, was pressed */
static mlv_state V;
static int g_rec_press, g_rec_id;               /* pressed in our menu; the order that is out */
static int64_t g_rec_at, g_say_at;
static void rec_press_menu(void) { g_rec_press = 1; }
static int run_file(const char *name, int make) {       /* 1 make it, 0 take it away, -1 is it there? */
    char p[320];
    path_in(p, sizeof p, g_run, name);
    if (make < 0) return access(p, F_OK) == 0;
    if (!make) return unlink(p) == 0;
    const int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) close(fd);
    return fd >= 0;
}
static void say(const char *s, uint32_t tone, int ms, int64_t now) { snprintf(L.say, sizeof L.say, "%s", s); L.say_tone = tone; g_say_at = now + ms; }
/* The goggles' card. DJI's software takes it out and gives it to the PC while the USB cable is in one: their recorder then refuses (-1008) */
static int gog_nocard(void) {
    static const char *at; char b[8] = "";
    if (!at && !(at = getenv("AVATAR_CARD"))) at = TG_AVATAR_CARD;
    if (access(at, F_OK) == 0) return 0;
    const int fd = open(TG_AVATAR_USB_CARD, O_RDONLY | O_CLOEXEC);
    const int n = fd >= 0 ? (int)read(fd, b, sizeof b) : 0;
    if (fd >= 0) close(fd);
    return n > 0 && b[0] == '/' ? 2 : 1;
}
static void rec_begin(void) { mlv_init(&V); (void)run_file("rec_on", 0); (void)run_file("rec_press", 0); }
static void rec_look(int64_t now) {
    static const char *const word[] = { "", "No VTX to record with", "No recording in Standby Mode", "No card in the VTX, or it is full", "Recording: no answer from the VTX", "The VTX does not record", "The VTX stopped recording", "The goggles do not record", "The goggles have no card", "The PC has the goggles' card: unplug USB" };
    static int gog; static int64_t since;
    const int was = V.vtx, wasg = V.gog, press = run_file("rec_press", 0), video = !strcmp(L.link, "video");
    mlv_now n = { .link = video && g_ctl >= 0, .tel = L.tel, .armed = L.armed, .standby = L.standby, .rec = L.tel ? L.rec : -1, .gog = run_file("rec_runs", -1), .nocard = C.recdev == MLV_VTX ? 0 : gog_nocard(),
                  .device = C.recdev, .takeoff = C.takeoff, .press = press || g_rec_press, .busy = M.sent_id || M.big_id };
    if (g_rec_id) {                             /* (another order's number: this one is over, and its answer was missed) */
        if (L.cmd_id == g_rec_id) n.answer = L.cmd_state == AV_DONE ? MLV_ANSWERED : L.cmd_state == AV_SENDING ? MLV_WAITS : MLV_FAILED;
        else if (L.cmd_id > g_rec_id) n.answer = MLV_ANSWERED;
        if (n.answer == MLV_WAITS && now - g_rec_at > 9000) n.answer = MLV_FAILED;
        if (n.answer != MLV_WAITS) g_rec_id = 0;
    }
    if (n.press) logf_("record pressed: %s", press ? "the goggles' button" : "our menu");
    g_rec_press = 0;
    const int act = mlv_look(&V, &n, now);
    if (act) {
        g_rec_id = do_order(act == MLV_START ? "cam 9 0" : "cam 10 0"); g_rec_at = now;
        if (!g_rec_id) g_rec_id = 1 << 30, g_rec_at = now - 8500;             /* (not taken: again in half a second) */
    }
    if (V.gog != gog) { gog = V.gog; (void)run_file("rec_on", gog); }
    const int runs = V.vtx && V.told && n.rec != 2;                            /* (shown only once the VTX has answered) */
    if ((runs || V.gog) && !since) since = now; else if (!runs && !V.gog) since = 0;
    if (V.vtx != was || V.gog != wasg) logf_("recording: VTX %s, goggles %s (armed %d, the VTX says %d)", V.vtx ? "on" : "off", V.gog ? "on" : "off", n.tel ? n.armed : -1, n.rec);
    if (V.say) { logf_("recording: %s", word[V.say]); event(word[V.say]); say(word[V.say], 0xffffc23du, 5000, now); V.say = 0; }
    else if ((was || wasg) && !V.vtx && !V.gog && L.rec_s) say("Recording stopped", 0xfff6f3ecu, 2500, now);
    if (L.say[0] && now > g_say_at) L.say[0] = 0;
    L.rec_vtx = runs; L.rec_gog = V.gog; L.rec_s = since ? (int)((now - since) / 1000) : 0;
}
/* Leaving on the ground: the VTX would go on until its battery is taken out, and its last file is lost then */
static void rec_leave(int64_t now) { if (V.gog) mlv_gog(&V, 0, now); if ((V.vtx || V.told) && !(L.tel && L.armed)) mlv_vtx(&V, 0, L.rec, now); }
/* the bitrate: the receiver changes it while the link goes on */
#include "avatar_tune.inc"

static int do_log_tail(char *out, size_t n) {
    char p[320];
    path_in(p, sizeof p, g_run, TG_FPVOS_LOG_FILE);
    FILE *f = fopen(p, "re");
    if (!f || n < 2) { if (f) fclose(f); return 0; }
    (void)fseek(f, 0, SEEK_END);
    const long size = ftell(f), from = size > (long)n - 1 ? size - (long)n + 1 : 0;
    (void)fseek(f, from, SEEK_SET);
    size_t r = fread(out, 1, n - 1, f);
    fclose(f);
    out[r] = 0;
    char *nl = from ? strchr(out, '\n') : NULL;       /* the first line is cut */
    if (nl) { r -= (size_t)(nl + 1 - out); memmove(out, nl + 1, r + 1); }
    return (int)r;
}
static const av_host HOST = { do_order, do_config, do_channel, do_scan, rec_press_menu, do_log_tail, DATA_DIR, AVATAR_VERSION };

static int stock(void) {
    if (!run_file(TG_FPVOS_RADIO_FILE, -1)) return 0;
    logf_("putting DJI's radio firmware back (fpvos_view stock)");
    const pid_t pid = fork();
    if (pid == 0) {
        if (avatar_pass_radio(g_radio) == 0) execl(VIEW, "fpvos_view", "stock", (char *)NULL);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) < 0) return -1;
    logf_("fpvos_view stock: %d", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* DJI's screen copy (dji_media_server, for its recorder and the phone) uses the 2D engine 53 times a second, the one that enlarges our 720p pictures. Its thread is an ordinary one: put aside
 * by our error correction while the engine is its own, it kept our pictures waiting for up to 99 ms (bench 2026-12-29: 78 of 100 pictures a second seen; with it before the error correction 91,
 * 21 ms at most). So it goes first too while we run, and is put back at the end. The kernel's list of the engine's users takes a second to read: in a thread of its own.
 * DJI's fan likewise: a thread of dji_sys sets it every second by switching it off, setting its speed and switching it on again. Put aside in between, it left the fan off: heard as a short stop, 7,520 -> 6,231
 * turns a minute (bench 2026-12-29). It works for less than a thousandth of the time */
static struct { pthread_t t; int runs, n, fan; pid_t pid[9], tid[9]; } g_copy;
/* Is it (still) a thread of DJI's? The list names every user of the engine */
static int copy_theirs(int pid, int tid) {
    char p[64], name[32] = "";
    snprintf(p, sizeof p, TG_AVATAR_PROC "/%d/task/%d", pid, tid);
    if (access(p, F_OK) != 0) return 0;
    snprintf(p, sizeof p, TG_AVATAR_PROC "/%d/comm", pid);
    FILE *f = fopen(p, "r");
    if (f) { if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f); }
    return !strncmp(name, "dji_media_serve", 15) || !strcmp(name, "dji_sys\n");       /* (the kernel keeps 15 letters) */
}
static void first_too(int pid, int tid) {
    const struct sched_param rt = { .sched_priority = 2 };
    struct sched_param is;
    if (g_copy.n == (int)(sizeof g_copy.tid / sizeof g_copy.tid[0])) return;
    const int how = sched_getscheduler(tid), left = how == SCHED_FIFO && sched_getparam(tid, &is) == 0 && is.sched_priority == 2;     /* left: raised by a session that was killed; DJI's own is ordinary */
    if (left || (how == SCHED_OTHER && sched_setscheduler(tid, SCHED_FIFO, &rt) == 0)) { g_copy.pid[g_copy.n] = pid; g_copy.tid[g_copy.n++] = tid; }
}
/* the thread that sets the fan: of dji_sys, by its name */
static void fan_first(void) {
    char p[64], name[32];
    DIR *all = opendir(TG_AVATAR_PROC);
    for (struct dirent *e; all && (e = readdir(all));) {
        const int pid = atoi(e->d_name);
        if (pid <= 0) continue;
        snprintf(p, sizeof p, TG_AVATAR_PROC "/%d/comm", pid);
        FILE *f = fopen(p, "r");
        const int is = f && fgets(name, sizeof name, f) && !strcmp(name, "dji_sys\n");
        if (f) fclose(f);
        if (!is) continue;
        snprintf(p, sizeof p, TG_AVATAR_PROC "/%d/task", pid);
        DIR *its = opendir(p);
        for (struct dirent *t; its && (t = readdir(its));) {
            const int tid = atoi(t->d_name);
            if (tid <= 0) continue;
            snprintf(p, sizeof p, TG_AVATAR_PROC "/%d/task/%d/comm", pid, tid);
            if (!(f = fopen(p, "r"))) continue;
            if (fgets(name, sizeof name, f) && !strcmp(name, "scc_gss_master_\n")) { const int n = g_copy.n; first_too(pid, tid); g_copy.fan += g_copy.n - n; }
            fclose(f);
        }
        if (its) closedir(its);
        break;
    }
    if (all) closedir(all);
}
static void *copy_first(void *u) {
    char line[512];
    if (!getenv("AVATAR_FAN_PLAIN")) fan_first();
    FILE *f = fopen(TG_AVATAR_DISPLAY_STATUS, "r");
    while (f && fgets(line, sizeof line, f))
        for (const char *s = line; (s = strchr(s, '[')); s++) {
            int pid, tid;
            if (sscanf(s, "[%d-%d]", &pid, &tid) == 2 && pid != tid && copy_theirs(pid, tid)) first_too(pid, tid);
        }
    if (f) fclose(f);
    return u;
}
static void copy_start(void) { g_copy.runs = !getenv("AVATAR_COPY_PLAIN") && pthread_create(&g_copy.t, NULL, copy_first, NULL) == 0; }
static void copy_back(void) {
    const struct sched_param none = { 0 };
    struct sched_param is;
    if (!g_copy.runs) return;
    pthread_join(g_copy.t, NULL);
    int n = 0;
    for (int i = 0; i < g_copy.n; i++)
        if (copy_theirs(g_copy.pid[i], g_copy.tid[i]) && sched_getscheduler(g_copy.tid[i]) == SCHED_FIFO && sched_getparam(g_copy.tid[i], &is) == 0 && is.sched_priority == 2) n += sched_setscheduler(g_copy.tid[i], SCHED_OTHER, &none) == 0;
    logf_("DJI's screen copy (%d) and fan (%d) went first, back to ordinary: %d", g_copy.n - g_copy.fan, g_copy.fan, n);
}

static int leave_asked(void) {
    char p[320];
    path_in(p, sizeof p, g_run, TG_FPVOS_LEAVE_FILE);
    return unlink(p) == 0;
}

/* ---- keys and popups ---- */

static struct { tg_ui *ui; int64_t key_at, drawn; } P;     /* the quick bar or the menu, while it is open (deaf for its first 0.4 s: the kit) */
/* the flight controller's OSD: whether, and which of its rows the menu leaves free. Not in the log: it comes with every opening of the menu */
static void osd_order(void) {
    const int want = !C.osd ? -1 : (int)av_osd_rows(&M, P.ui != NULL);
    char line[40];
    if (g_ctl < 0 || want + 2 == g_osd_said) return;
    const int n = want < 0 ? snprintf(line, sizeof line, "%d osd off\n", ++g_orders) : snprintf(line, sizeof line, "%d osd %x\n", ++g_orders, (unsigned)want);
    if (write(g_ctl, line, (size_t)n) == n) g_osd_said = want + 2;
}
static int g_kfd[2] = { -1, -1 };                          /* Back and the joystick's press; its directions */

/* Somebody else has the buttons: a menu or panel of DJI's, or a popup */
static int buttons_taken(void) {
    char p[320];
    path_in(p, sizeof p, g_root, TG_FILE_POPUP_LOCK);
    return file_in_root(TG_FILE_UI_BUSY) || lock_held(p);
}
enum { G_NONE, G_LEAVE, G_QUICK, G_MENU, G_EXIT_TILE };
/* Tap Back for Exit, hold Back to leave. Stock menus retain their buttons. */
static int glance(int64_t now) {
    static int64_t since;
    struct input_event ev[16];
    ssize_t n;
    int r = G_NONE;
    for (int d = 0; d < 2; d++)
        while (g_kfd[d] >= 0 && (n = read(g_kfd[d], ev, sizeof ev)) > 0)
            for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++) {
                if (ev[i].type != EV_KEY) continue;
                if (P.ui) { since = 0; continue; }          /* the popup's */
                if (d == 0 && ev[i].code == TG_KEY_BACK_CODE) {
                    if (ev[i].value == 1) {
                        since = buttons_taken() ? 0 : now;
                    } else if (ev[i].value == 0) {
                        if (since && !buttons_taken()) r = now - since >= BACK_MS ? G_LEAVE : G_EXIT_TILE;
                        since = 0;
                    }
                } else if (ev[i].value == 1 && g_lease >= 0 && ((d == 0 && ev[i].code == TG_KEY_OK_CODE) || (d == 1 && ev[i].code == TG_KEY_UP_CODE)) && !buttons_taken())
                    r = d ? G_QUICK : G_MENU;
            }
    if (!P.ui && since && now - since >= BACK_MS) { since = 0; return G_LEAVE; }
    return r;
}
static void popup_draw(int64_t now, int all) {
    const int64_t t = mono_ms();
    if (all || !M.quick) av_draw(&M, P.ui, &L, &C, &HOST, now); else av_feed_again(&M, P.ui, &L, &C);
    const int64_t u = mono_ms();
    tg_ui_present(P.ui);
    P.drawn = now;
    static int64_t worst;
    if (mono_ms() - t > worst) { worst = mono_ms() - t; logf_("menu: drawn in %d ms, shown in %d", (int)(u - t), (int)(mono_ms() - u)); }
}
static void popup_open(int action, int64_t now) {
    const int quick = action != G_MENU;
    const int64_t t = mono_ms();
    av_open(&M, quick);
    if (action == G_EXIT_TILE) M.tile = 0;
    P.ui = quick ? tg_ui_open_popup_at("avatar_menu", 0, AV_BAR_Y, TG_UI_W, TG_UI_H - AV_BAR_Y) : tg_ui_open_popup_at("avatar_menu", 340, 70, 1240, 940);
    const int64_t shown = mono_ms();
    signal(SIGINT, on_signal);                  /* (opening it set the toolkit's own) */
    signal(SIGTERM, on_signal);
    signal(SIGHUP, SIG_IGN);
    if (!P.ui) { logf_("the menu could not be shown"); return; }
    overlay_off();
    tg_ui_key_sounds(P.ui);
    tg_ui_key_sound(P.ui, action == G_EXIT_TILE ? TG_UI_BACK : quick ? TG_UI_UP : TG_UI_OK);
    P.key_at = now;
    popup_draw(now, 1);
    logf_("menu: %s open after %d ms, %d of them until DJI's UI had it on the panel", quick ? "quick bar" : "menu", (int)(mono_ms() - t), (int)(shown - t));
}
static void popup_close(void) {
    if (!P.ui) return;
    av_leave(&M, mono_ms());                    /* (also when it closes by itself: what was only tried goes back) */
    tg_ui_close(P.ui);
    P.ui = NULL;
}

/* the lines of the receiver in buf; what is left of the last one stays */
static size_t take_lines(char *buf, size_t have, size_t cap) {
    char *s = buf, *nl;
    buf[have] = 0;
    while ((nl = strchr(s, '\n'))) {
        *nl = 0;
        if (!strncmp(s, "ml-status ", 10)) { av_parse(&L, s); g_said = mono_ms(); }     /* four a second: not for the log */
        else if (!strstr(s, "DUSS") && !strstr(s, "ml-link: own ") && !strstr(s, "VTX ") && !strstr(s, "ml-bind:")) {
            logf_("%s", s);
            digest(s);
        }
        s = nl + 1;
    }
    have = strlen(s);
    memmove(buf, s, have + 1);
    return have > cap / 2 ? 0 : have;           /* a line too long: dropped */
}

int main(int argc, char **argv) {
    int dry_secs = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dry")) g_dry = 1;
        else if (!strncmp(argv[i], "--seconds=", 10)) dry_secs = atoi(argv[i] + 10);
    }
    const char *run = getenv("TG_RUN_DIR"), *root = getenv("TG_RUN_ROOT");
    snprintf(g_root, sizeof g_root, "%s", root && *root ? root : TG_PATH_RUN);
    snprintf(g_run, sizeof g_run, "%s", run && *run ? run : TG_PATH_RUN "/avatar");
    mkdir(g_run, 0771);
    g_t0 = mono_ms();
    log_open();
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    logf_("---- Avatar session ----");
    /* Hold the common radio lock before publishing a session to the UI. */
    char lock[320];
    const char *why = NULL;
    path_in(lock, sizeof lock, g_root, TG_FPVOS_OPEN_OFDM_LOCK);
    if (lock_held(TG_PATH_ANALOG_DIR "/" TG_FPVOS_ANALOG_LOCK)) why = "Analog has the radio";
    else if (lock_held(lock)) why = "OpenOFDM has the radio";
    else if (radio_fpvos(g_root)) why = "fpvOS has the radio";
    path_in(lock, sizeof lock, g_root, TG_FPVOS_RAVEN_LOCK);
    if (!why && (lock_held(lock) || lock_held(TG_FPVOS_RAVEN_STANDALONE_LOCK))) why = "Raven has the radio";
    if (!why && !avatar_permitted(AVATAR_READY)) why = "O4 armed or idle status unavailable";
    if (!why && (g_radio = tg_radio_claim()) < 0) why = "Another receiver has the radio";
    if (!why) {
        g_kfd[0] = open(TG_PATH_INPUT_DIR "/" TG_KEY_BACK_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        g_kfd[1] = open(TG_PATH_INPUT_DIR "/" TG_KEY_UP_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (g_kfd[0] < 0 || g_kfd[1] < 0) why = "Buttons unavailable";
        else if (lease_take() != 0) why = "Display unavailable";
    }
    if (why) {
        char t[96];
        logf_("not started: %s", why);
        snprintf(t, sizeof t, "Open Avatar not started: %s", why);
        message_for(t, 4000);
        return 1;
    }
    path_in(lock, sizeof lock, g_run, TG_AVATAR_SESSION_LOCK);
    const int lfd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    int mine = 0;
    for (int i = 0; lfd >= 0 && !mine && i < 20; i++) if (!(mine = flock(lfd, LOCK_EX | LOCK_NB) == 0)) usleep(10000);   /* who only looks holds it for a moment */
    if (!mine) { lease_give(); logf_("not started: a session runs already"); return 1; }
    (void)leave_asked();                        /* a stale request: not for this session */
    /* At 50 Mbit/s the error correction takes half of the processor, before all ordinary programs: the menu needs 16 ms of it a second and waited 380, so it opened after 2 to 5 s (live and
     * bench 2026-12-29). Beside the correction it opens after 0.7 to 1.3. What is started from here (the receiver) is ordinary again */
    const struct sched_param first = { .sched_priority = 1 };
    if (!getenv("AVATAR_PLAIN") && sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &first) != 0) logf_("ordinary priority: %s", strerror(errno));
    copy_start();
    if (tgc_mkdirs(DATA_DIR, 0755) < 0) logf_("%s: %s", DATA_DIR, strerror(errno));
    saved_load();
    config_load();
    av_init(&M);
    rec_begin();
    event("Taking DJI's radio, tuning to Avatar");
    home();

    static char buf[8192];
    size_t have = 0;
    int rfd = -1, st = 0, fails = 0, asked = 0;
    pid_t child = 0;
    int64_t t_run = 0, next_draw = 0, next_logs = 0, next_cfg = 0, next_bat = 0, stop_at = 0, ask_at = 0;
    const int64_t end = dry_secs > 0 ? g_t0 + (int64_t)dry_secs * 1000 : INT64_MAX;   /* (tests) */
    int taken = 0;                                              /* fpvOS has the radio now */
    int64_t next_other = 0;
    for (;;) {
        /* fpvOS was started from its own page: it does not know us and loads the radio anew within a second. Two that want it would put each other out by turns, so the later wish counts */
        if (!stop_at && mono_ms() >= next_other) {
            next_other = mono_ms() + 200;
            if (radio_fpvos(g_root)) {
                taken = 1;
                logf_("leaving: fpvOS takes the radio");
                event("Leaving: fpvOS takes the radio");
                D.state = "Leaving"; D.tone = TG_UI_DOT_AMBER;
                popup_close();
                if (!child) break;
                kill(child, SIGINT);
                stop_at = mono_ms();
                next_draw = next_logs = 0;
            }
        }
        if (!child && !stop_at) {
            t_run = mono_ms();
            have = 0;
            asked = 0;
            child = start(&rfd, RUN_S);
            if (child < 0) { logf_("cannot start the receiver: %s", strerror(errno)); child = 0; snprintf(D.why, sizeof D.why, "The receiver did not start"); break; }
        }
        struct pollfd pf[3] = { { rfd, POLLIN, 0 }, { g_kfd[0], POLLIN, 0 }, { g_kfd[1], POLLIN, 0 } };   /* (a negative fd is left out) */
        poll(pf, 3, P.ui ? 0 : 100);
        if (rfd >= 0 && (pf[0].revents & (POLLIN | POLLHUP))) {
            const ssize_t r = read(rfd, buf + have, sizeof buf - 1 - have);
            if (r <= 0) { close(rfd); rfd = -1; }
            else have = take_lines(buf, have + (size_t)r, sizeof buf);
        }
        int64_t now = mono_ms();
        if (now - g_said > 1500 && strcmp(L.link, "off")) { snprintf(L.link, sizeof L.link, "off"); L.tel = L.rad = 0; L.bars = 0; L.bind = L.fresh = 0; L.gap = -1; }   /* the receiver is not running */
        const int track = av_track(&M, &HOST, &L, now);
        L.to_size = M.big_id ? M.big_size : 0; L.to_fps = M.big_fps;
        if (L.bound[0]) { saved_use(L.bound); L.bound[0] = 0; }
        else if (L.vtx[0] && !strcmp(L.link, "video") && (L.bind == 0 || L.bind == AV_BIND_OK)) saved_use(L.vtx);
        lost_look(now, stop_at || g_restart || asked);
        heat_look(now);
        rec_look(now);

        /* the buttons */
        int leave = 0;
        const int g = glance(now);
        if (g == G_LEAVE) leave = 1;
        else if (g != G_NONE && !stop_at) popup_open(g, now);
        if (P.ui) {
            const int key = tg_ui_key(P.ui, 60), busy = L.scanning || L.hunt || (L.bind >= AV_BIND_WAIT && L.bind < AV_BIND_OK);
            now = mono_ms();
            if (key != TG_UI_NONE || busy) P.key_at = now;
            const int seen = av_bound(&M, &L, now);
            const int action = key == TG_UI_NONE || key == TG_UI_EXIT || !seen ? AV_STAY : av_key(&M, &HOST, &L, &C, key, now);
            if (key == TG_UI_EXIT || action == AV_EXIT) { popup_close(); leave = !g_quit; }
            else if (!seen || action == AV_CLOSE || now - P.key_at > (M.quick ? IDLE_QUICK : IDLE_MENU)) popup_close();
            else if (key != TG_UI_NONE || track || (busy && now - P.drawn >= 400)) popup_draw(now, 1);
            else if (now - P.drawn >= 500) popup_draw(now, 0);
            if (!P.ui) next_draw = next_logs = 0;
        }

        /* the end, or another start */
        static const char *by; static int64_t by_at;
        if (!stop_at && !by && (g_quit || leave || now >= end || leave_asked())) {
            by = g_quit ? "a signal" : leave ? "Exit requested" : now >= end ? "the test's length" : "another aircraft, or Stop"; by_at = now;
            rec_leave(now);
        }
        if (!stop_at && by && (!(V.due || V.out) || strcmp(L.link, "video") || now - by_at > 1200)) {      /* (a VTX that records hears first that it is to stop) */
            logf_("leaving: %s", by);
            event("Leaving: DJI's radio comes back");
            D.state = "Leaving"; D.tone = TG_UI_DOT_AMBER;
            popup_close();
            if (child) kill(child, SIGINT);
            stop_at = now;
            next_draw = next_logs = 0;
        }
        if (g_other_size && !stop_at) g_restart = 1;
        if (child && !stop_at && !asked) ants_look(now);
        if (g_two && !stop_at) { g_two = 0; g_restart = 1; }
        if (g_restart && !stop_at && child && !asked) {
            logf_("the receiver ends, to start again%s", g_scan == 2 ? " and call the VTX on each channel" : g_scan ? " with a scan" : g_other_size ? " for another picture size" : "");
            event(g_scan ? "Scanning the channels" : "Starting the receiver again");
            asked = 1;
            ask_at = now;
            kill(child, SIGINT);
        }
        if (child && ((stop_at && now - stop_at > STOP_MS) || (asked && now - ask_at > STOP_MS))) {
            logf_("the receiver did not stop: killed");
            kill(child, SIGKILL);
            if (stop_at) stop_at = now;
            ask_at = now;
        }
        if (child && waitpid(child, &st, WNOHANG) == child) {
            child = 0;
            if (rfd >= 0) {                     /* what is left in the pipe */
                ssize_t r;
                while ((r = read(rfd, buf + have, sizeof buf - 1 - have)) > 0) have = take_lines(buf, have + (size_t)r, sizeof buf);
                close(rfd);
                rfd = -1;
            }
            logf_("the receiver ended: %s %d after %d s", WIFEXITED(st) ? "exit" : "signal", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st), (int)((now - t_run) / 1000));
            if (stop_at) break;
            if (!asked) {
                L.scanning = L.hunt = 0;
                fails = now - t_run < 60000 ? fails + 1 : 0;
                if (fails >= FAILS) { event("The receiver keeps stopping: giving up"); logf_("the receiver keeps stopping: giving up"); snprintf(D.why, sizeof D.why, "The receiver keeps stopping"); break; }
                D.state = "Again"; D.tone = TG_UI_DOT_AMBER;
                event("The receiver stopped: starting it again");
            }
        }

        /* over the picture */
        if (now >= next_bat) {
            int soc, ch, temp;
            next_bat = now + 10000;
            if (tgc_battery(&soc, &ch, &temp) && soc >= 0 && soc <= 100) { L.battery = soc; L.charging = ch; }
            else L.battery = -1;
        }
        if (now >= next_cfg) {                  /* (also set on the console's page: what the receiver was started with must stay what is shown) */
            next_cfg = now + 2000;
            save_said();
            config_load();
            if (child && !asked) rate_order(0);
            if (child && !asked && C.autoch != g_with.autoch && do_order(C.autoch ? "auto 1" : "auto 0")) g_with.autoch = C.autoch;
            if (child && !asked && (L.channel != g_with.channel || C.antennas != g_with.antennas || C.fcc != g_with.fcc)) g_restart = 1;
        }
        if (!P.ui || L.lost || O.mode == O_LOST || g_heat_box || O.mode == O_HEAT) {
            static int64_t next_lost, next_heat;
            const int want = C.overlay ? O_LOGS : L.lost ? O_LOST : g_heat_box ? O_HEAT : !C.feed ? O_OFF : av_feed_where(&L, &C) == AV_FEED_TOP ? O_TOP : O_FEED;
            if (want != O.mode && now >= next_draw) { if (overlay_open(want) != 0) next_draw = now + 1000; else next_draw = next_logs = 0; }
            if (O.mode == O_LOGS && now >= next_logs + 250) { next_logs = now + 500; logs_draw(now - g_t0); }     /* (overdue: the other three can take every turn; until 0.8.9 the card stayed empty then) */
            else if (now >= next_draw) { next_draw = now + 250; feed_draw(); }
            else if (now >= next_lost) { next_lost = now + 250; lost_draw(now); }
            else if (now >= next_heat) { next_heat = now + 250; heat_draw(now); }
            else if (now >= next_logs) { next_logs = now + 500; logs_draw(now - g_t0); }     /* never both at once: a frame names one changed part */
        }
        feed_flag(C.feed && L.battery >= 0 && (P.ui ? M.quick : !!O.map));
        if (child && !asked) osd_order();
        { static int64_t next_home; if (now >= next_home) { next_home = now + 500; home(); } }
    }
    popup_close();
    copy_back();
    const int back = stock();
    D.state = back ? "Radio NOT restored" : D.why[0] && !stop_at ? "Failed" : "Off";
    D.tone = back || (D.why[0] && !stop_at) ? TG_UI_DOT_RED : TG_UI_DOT_GREY;
    event(back ? "DJI's radio NOT restored: restart the goggles" : taken ? "fpvOS has the radio" : "DJI's radio is back");
    home();
    feed_flag(0);
    overlay_off();
    if (back) message_for("DJI's radio is NOT back: restart the goggles", 8000);
    else if (!stop_at && !taken) { char t[128]; snprintf(t, sizeof t, "Open Avatar ended: %.90s", D.why[0] ? D.why : "the receiver stopped"); message_for(t, 5000); }
    if (O.ui) tg_ui_close(O.ui);
    lease_give();
    save_all();
    logf_("---- session ended ----");
    close(lfd);
    close(g_radio);
    return back == 0 ? 0 : 1;
}
