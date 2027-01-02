// SPDX-License-Identifier: AGPL-3.0-or-later
/* N3 keeps input and the overlay in this process. The child owns the decoder
 * and radio so a blocked USB transfer cannot block the exit controls. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "avatar_menu.h"
#include "tg_avatar_contract.h"
#include "tg_contract.h"
#include "tg_music_contract.h"
#include "tgc.h"
#include "ui_internal.h"

#define DATA_DIR N3_DIR "/" TG_AVATAR_N3_DIRECTORY
#define CONFIG DATA_DIR "/" TG_FPVOS_CONF_FILE
#define TABLES "ml_tables.bin"

int n3_target(pid_t daemon);
int n3_link(int argc, char **argv, pid_t owner, pid_t daemon);
int fpvos_radio_stock(void);
uint32_t avatar_frame(void);

/* The host console state protocol is only present on G3. */
void ui_state_pane(tg_ui *ui, const tg_ui_screen *s) {}
void ui_state_dialog(tg_ui *ui, const char *title, const char *text, const char *ok, const char *alt, int danger, int focus) {}
void ui_state_modal_end(tg_ui *ui) {}

static av_live L;
static av_config C;
static av_menu M;
static pid_t owner, daemon_pid;
static tg_ui *screen;
static int g_other_size, g_moving;
static const int g_dry = 0, g_lease = 0;
static int64_t mono_ms(void) { return tgc_mono_ms(); }

static char events[4096];
static void logf_(const char *fmt, ...) {
    char line[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    while (strlen(events) + strlen(line) + 2 > sizeof events) {
        char *next = strchr(events, '\n') + 1;
        memmove(events, next, strlen(next) + 1);
    }
    strcat(events, line);
    strcat(events, "\n");
}
static void event(const char *text) { logf_("%s", text); }
static int log_tail(char *out, size_t n) {
    if (!n) return 0;
    size_t len = strlen(events);
    return snprintf(out, n, "%s", events + (len < n ? 0 : len - n + 1));
}

static struct { char key[24], value[24]; } fields[TG_LIMIT_SETTINGS_FIELDS];
static int count, changed;
static void save_later(const char *key, const char *value) {
    int i = 0;
    while (i < count && strcmp(fields[i].key, key)) i++;
    if (i == TG_LIMIT_SETTINGS_FIELDS) return;
    if (i == count) count++;
    snprintf(fields[i].key, sizeof fields[i].key, "%s", key);
    snprintf(fields[i].value, sizeof fields[i].value, "%s", value);
    changed = 1;
}
static void read_config(const char *key, char *out, size_t n, const char *fallback) {
    const char *v = fallback;
    for (int i = 0; i < count; i++) if (!strcmp(fields[i].key, key)) v = fields[i].value;
    if (!strcmp(key, "fcc") || !strcmp(key, "osd") || !strcmp(key, "takeoff_rec") || !strcmp(key, "overlay_logs")) v = "false";
    if (!strcmp(key, "rec_device")) v = "VTX";
    snprintf(out, n, "%s", v);
}
static int flush_settings(void) {
    if (!changed) return 0;
    char out[sizeof fields + 1];
    size_t len = 0;
    for (int i = 0; i < count; i++)
        len += snprintf(out + len, sizeof out - len, "%s=%s\n", fields[i].key, fields[i].value);
    return tgc_write_atomic(CONFIG, out, len, 0600);
}

#include "../avatar_settings.inc"

static int init_storage(void) {
    struct stat st;
    if ((mkdir(DATA_DIR, 0700) && errno != EEXIST) || lstat(DATA_DIR, &st) || !S_ISDIR(st.st_mode)) return -1;
    const char *id = own_read();
    char saved[32], line[80], key[24], value[24];
    if (tgc_read(DATA_DIR "/own", saved, sizeof saved) < 8 || strncmp(saved, id, 8)) return -1;
    FILE *file = fopen(CONFIG, "re");
    if (file) {
        while (fgets(line, sizeof line, file))
            if (sscanf(line, "%23[^=]=%23[^\r\n]", key, value) == 2) save_later(key, value);
        fclose(file);
    }
    changed = 0;
    return 0;
}
static int n3_receive(int argc, char **argv) {
    for (int i = 0; i < 2; i++) if (screen->key_fd[i] > 2) close(screen->key_fd[i]);
    return n3_link(argc, argv, owner, daemon_pid);
}
#include "../avatar_link.inc"
#include "../avatar_tune.inc"

static void record(void) {
    if (!L.tel || L.armed || strcmp(L.link, "video")) return;
    if (L.rec == 0) do_order("cam 9 0");
    if (L.rec == 1) do_order("cam 10 0");
}
static const av_host HOST = { do_order, do_config, do_channel, do_scan, record, log_tail, DATA_DIR, AVATAR_VERSION };

static int64_t said;
static void receive_line(const char *line) {
    int a, b;
    double db, low;
    if (!strncmp(line, "ml-status ", 10)) {
        av_parse(&L, line);
        said = mono_ms();
        if (!vtx_ok(L.vtx)) L.vtx[0] = 0;
        static int64_t recording;
        if (L.rec != 1) recording = 0;
        else if (!recording) recording = said;
        L.rec_vtx = L.rec == 1;
        L.rec_s = recording ? (int)((said - recording) / 1000) : 0;
        if (L.bound[0]) { saved_use(L.bound); L.bound[0] = 0; }
        else if ((!L.bind || L.bind == AV_BIND_OK) && !strcmp(L.link, "video")) saved_use(L.vtx);
    } else if (sscanf(line, "ml-channel mhz=%d", &a) == 1) channel_said(a, line);
    else if (sscanf(line, "ml-hunt mhz=%d", &a) == 1) hunt_said(a - 3, line);
    else if (sscanf(line, "ml-size %d", &a) == 1 && (a == 720 || a == 1080)) {
        L.size = a;
        g_other_size = 1;
    } else if (sscanf(line, "ml-scan mhz=%d db=%lf low=%lf busy=%d", &a, &db, &low, &b) == 4) {
        for (int i = 0; i < AV_CHANNELS; i++) if (ml_channels[i].mhz + 3 == a) {
            L.scan[i].have = 1; L.scan[i].db = db; L.scan[i].low = low; L.scan[i].busy = b;
        }
    } else if (!strncmp(line, "ml-scan ", 8) && strstr(line, "done")) {
        L.scanning = 0; L.scanned = 1; event("Channels scanned");
    }
}
static void drain(int fd, char *buf, size_t *used, size_t cap) {
    ssize_t n = read(fd, buf + *used, cap - *used - 1);
    if (n <= 0) return;
    *used += n;
    buf[*used] = 0;
    char *line = buf, *end;
    while ((end = strchr(line, '\n'))) {
        *end = 0;
        receive_line(line);
        line = end + 1;
    }
    *used -= line - buf;
    if (*used == cap - 1) *used = 0;
    memmove(buf, line, *used);
}

static void background(void) { tg_ui_rect(screen, 0, 0, TG_UI_W, TG_UI_H, 0, 0xff090e16u); }
static void notice(const char *text) {
    background();
    av_hello(screen, 360, 470, 1200, 140, 255, text);
    tg_ui_present(screen);
}

static int menu;
static int64_t key_at;
static int input(int k, int64_t now) {
    if (k == TG_UI_EXIT) return 1;
    if (k != TG_UI_NONE) key_at = now;
    if (!menu) {
        if (k == TG_UI_OK || k == TG_UI_UP || k == TG_UI_BACK) {
            av_open(&M, k != TG_UI_OK);
            if (k == TG_UI_BACK) M.tile = 0;
            menu = 1;
        }
    } else {
        int seen = av_bound(&M, &L, now);
        int action = k == TG_UI_NONE || !seen ? AV_STAY : av_key(&M, &HOST, &L, &C, k, now);
        if (action == AV_EXIT) return 1;
        int binding = L.bind >= AV_BIND_WAIT && L.bind <= AV_BIND_LINK;
        if (!seen || action == AV_CLOSE || (!binding && now - key_at > (M.quick ? N3_QUICK_MS : TG_AVATAR_N3_MENU_MS))) {
            av_leave(&M, now);
            menu = 0;
        }
    }
    return 0;
}
static void draw(int64_t now, int video) {
    if (video) av_clear(screen, 0, 0, TG_UI_W, TG_UI_H);
    else background();
    if (!video && (!menu || M.quick))
        av_hello(screen, 360, 470, 1200, 140, 255, !said ? "Starting Open Avatar..." :
            L.scanning ? "Checking channels..." : L.hunt ? "Looking for the VTX..." : "No video. Press OK to bind a VTX.");
    if (menu) {
        screen->popup = 1;
        screen->pop_x = M.quick ? 0 : POP_X; screen->pop_y = M.quick ? AV_BAR_Y : POP_Y;
        screen->pop_w = M.quick ? TG_UI_W : POP_W; screen->pop_h = M.quick ? AV_BAR_H : POP_H;
        av_draw(&M, screen, &L, &C, &HOST, now);
        screen->popup = 0;
    } else if (C.feed) av_feed(screen, &L, &C);
    tg_ui_present(screen);
}

/* A radio status line alone cannot tell us that the decoder is still delivering frames. */
static int run_receiver(void) {
    int fd, status = 0, stop = 0, failed = 0;
    const int size = L.size;
    L = (av_live){ .link = "off", .battery = -1, .ms = -1, .dist = -1, .gap = -1, .rec = -1, .channel = MLC_CHP, .size = size };
    saved_load();
    config_load();
    said = 0;
    uint32_t frame = avatar_frame();
    pid_t pid = start(&fd, TG_AVATAR_N3_SESSION_S);
    if (pid < 0) return -1;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    int64_t began = mono_ms(), stopping = 0, drawn = 0, picture = 0;
    char buf[16384];
    size_t used = 0;
    for (;;) {
        drain(fd, buf, &used, sizeof buf);
        int done = waitpid(pid, &status, WNOHANG);
        if (done == pid) { drain(fd, buf, &used, sizeof buf); break; }
        if (done < 0 && errno != EINTR) {
            close(fd);
            close(g_ctl);
            return -2;  /* Never reset the radio before its owner has exited. */
        }
        int k = tg_ui_key(screen, 50);
        int64_t now = mono_ms();
        if (k == TG_UI_EXIT || getppid() != daemon_pid) stop = 1;
        if (stopping) {
            if (now - stopping > TG_AVATAR_N3_STOP_MS) { kill(pid, SIGKILL); failed = 1; }
            if (k == TG_UI_EXIT) tgc_sleep_ms(50);
            continue;
        }
        const int timeout = said ? now - said > TG_AVATAR_LINK_GRACE_MS : now - began > TG_AVATAR_N3_START_MS;
        if (L.heat == MLH_LAND || (L.tel && L.armed) || timeout) failed = 1;
        if (!stop && !failed) {
            av_track(&M, &HOST, &L, now);
            stop = input(k, now);
            if (C.autoch != g_with.autoch && do_order(C.autoch ? "auto 1" : "auto 0")) g_with.autoch = C.autoch;
        }
        if (failed || stop || g_restart || g_other_size) {
            kill(pid, SIGINT);
            stopping = now;
            notice(stop || failed ? "Returning to DJI O4..." : "Restarting the receiver...");
            continue;
        }
        uint32_t current = avatar_frame();
        if (current != frame) { picture = now; frame = current; }
        if (k != TG_UI_NONE || now - drawn >= TG_AVATAR_GUARD_MS) {
            int video = picture && now - picture <= TG_AVATAR_SAMPLE_AGE_MS && said &&
                now - said <= TG_AVATAR_SAMPLE_AGE_MS && !strcmp(L.link, "video");
            draw(now, video);
            drawn = now;
        }
    }
    close(fd);
    close(g_ctl);
    g_ctl = -1;
    if (fpvos_radio_stock()) return -2;
    if (failed || !WIFEXITED(status)) return -1;
    if (stop) return 0;
    if (g_other_size && L.size == size) return -1;
    if (g_other_size || g_restart) return 1;
    return WEXITSTATUS(status) ? -1 : 0;
}

int main(void) {
    owner = getpid();
    daemon_pid = getppid();
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || !n3_target(daemon_pid) || getppid() != daemon_pid ||
        !access(TG_N3_UI_SHM, F_OK) || !access(TG_N3_FLAG, F_OK)) return 1;
    signal(SIGPIPE, SIG_IGN);
    screen = tg_ui_open("avatar");
    if (!screen) return 1;
    int result = 0;
    background();
    if (screen->key_fd[0] < 0 || screen->key_fd[1] < 0 ||
        tg_ui_dialog(screen, "Start Open Avatar Alpha?", "Bench only. Confirm aircraft is off. Stops DJI O4 and transmits on 5.8 GHz.", "Start", "Cancel", 1) != 1) goto out;
    if (init_storage()) { result = -1; goto out; }
    av_init(&M);
    notice("Starting Open Avatar...");
    do {
        if (getppid() != daemon_pid || !n3_target(daemon_pid)) { result = -1; break; }
        result = run_receiver();
    } while (result == 1);
    if (flush_settings() && !result) result = -1;
out:
    if (result < 0) {
        notice(result == -2 ? "DJI O4 restore unconfirmed. Power-cycle the goggles." : "Open Avatar stopped. Check the goggles and VTX.");
        tg_ui_key(screen, TG_AVATAR_CONFIRM_MS);
    }
    tg_ui_close(screen);
    return result < 0;
}
