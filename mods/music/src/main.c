// SPDX-License-Identifier: AGPL-3.0-or-later
/* music [show|pair|songs|films|phone|toggle|stop|play|next|previous]
 * One of them runs, however often it is started: a later start hands it the word and ends. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "bt.h"
#include "drive.h"
#include "film.h"
#include "music.h"
#include "player.h"
#include "screen.h"
#include "tg_contract.h"
#include "tg_music_contract.h"
#include "tg_status.h"
#include "tgc.h"

static FILE *g_log;
static int g_words = -1, g_signals = -1;
static enum { STAYS, ENDS, KILLED } g_end;
static int g_played;

void say(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!g_log) return;
    fprintf(g_log, "%lld %s\n", (long long)time(NULL), line);
    fflush(g_log);
}

static const char *in_run(char out[TGC_PATH_MAX], const char *file) {
    tgc_join(out, TGC_PATH_MAX, getenv("TG_RUN_DIR"), file);
    return out;
}

/* never through a symlink planted in the run dir */
static void log_open(void) {
    char path[TGC_PATH_MAX], old[TGC_PATH_MAX];
    struct stat st;
    if (stat(in_run(path, TG_MUSIC_LOG), &st) == 0 && st.st_size > TG_MUSIC_LOG_MAX_BYTES) rename(path, in_run(old, TG_MUSIC_LOG ".1"));
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd >= 0) g_log = fdopen(fd, "a");
}

static int is_set(const char *key, const char *value) {
    char v[32] = "";
    tgc_cfg_get(TG_MUSIC_MOD, key, v, sizeof v);
    return !strcmp(v, value);
}

static int place(void) { return is_set("position", "Left") ? PLACE_LEFT : is_set("position", "Right") ? PLACE_RIGHT : PLACE_BOTTOM; }

/* What Home and the note by DJI's readouts show. Written only when it changes, so without the song's time. The
 * headphones' name stays out: people name them after themselves. */
static void tell(void) {
    static char last[TG_HOME_STATUS_MAX];
    const char *film = film_shown();
    char text[TG_HOME_STATUS_MAX], path[TGC_PATH_MAX];
    player_view p;
    bt_view b;
    player_look(&p);
    bt_look(&b);
    g_played |= p.playing && !film;
    const int heard = film || p.output != PLAYER_NOWHERE, waits = !heard && bt_waiting(&b);
    const char *now = heard && p.playing ? "Playing" : waits ? "Connecting" : heard || b.phase == BT_CONNECTED ? "Paused" : "No headphones";
    const char *why = film ? "" : p.why[0] ? p.why : b.phase == BT_FAILED ? b.why : !p.songs ? "Copy MP3 files to the SD card's Music folder" : "";
    const char *tone = why[0] || waits ? "amber" : heard && p.playing ? "green" : "grey";
    const int n = tg_status_self(text, sizeof text);
    const int artist = !film && !why[0] && p.artist[0];
    snprintf(text + n, sizeof text - (size_t)n, "tone=%s\nvalue=%s\ndetail=%s%s%s\nshort=%s\npill=music %s -\n", tone,
             film ? film : p.songs ? p.title : "No songs yet", why[0] ? why : now, artist ? "  ·  " : "", artist ? p.artist : "", now, tone);
    if (!strcmp(text, last)) return;
    if (tg_status_store(in_run(path, TG_HOME_STATUS), text) == 0) memcpy(last, text, sizeof last);
}

/* Does what the word says; the screen it asks for, or -1. */
static int obey(const char *word) {
    static const char *const screens[] = { [SCREEN_PLAYER] = "show", [SCREEN_PAIR] = "pair", [SCREEN_SONGS] = "songs", [SCREEN_FILMS] = "films",
                                         [SCREEN_PHONE] = "phone" };
    for (int i = SCREEN_PLAYER; i <= SCREEN_PHONE; i++) if (!strcmp(word, screens[i])) return i;
    player_view p;
    player_look(&p);
    if (!strcmp(word, "play")) player_play(!p.playing);
    else if (!strcmp(word, "next")) player_skip(1);
    else if (!strcmp(word, "previous")) player_skip(-1);
    else if (!strcmp(word, "toggle") || !strcmp(word, "stop")) g_end = ENDS;
    return -1;
}

static int next_word(char word[16]) {
    const ssize_t n = recv(g_words, word, 15, MSG_DONTWAIT);
    word[n > 0 ? n : 0] = 0;
    return n > 0;
}

/* screen.h: every frame of an open screen, and every second without one */
static int turn(void) {
    static int drives;
    struct signalfd_siginfo s;
    char word[16];
    int screen = -1;
    while (next_word(word)) {
        const int k = obey(word);
        if (k >= 0) screen = k;
    }
    if (read(g_signals, &s, sizeof s) > 0) g_end = KILLED;
    if (drive_look() != drives) {
        drives = drive_look();
        player_scan(is_set("shuffle", "1"));
    }
    tell();
    return g_end ? SCREEN_NONE : screen;
}

/* The headset's own buttons. Most have one for both and send PLAY each time; PAUSE also comes when it is taken off. */
static void on_key(int key) {
    player_view p;
    player_look(&p);
    if (key == BT_KEY_NEXT) player_skip(1);
    else if (key == BT_KEY_PREVIOUS) player_skip(-1);
    else player_play(key == BT_KEY_PLAY && !p.playing);
}

int main(int argc, char **argv) {
    /* DJI keeps its recordings beside those on the card, so there it is one folder; of a drive it is all */
    static const char *const folders[] = { TG_MUSIC_FOLDER_SD, TG_MUSIC_FOLDER_INTERNAL, TG_MUSIC_DRIVE };
    static const char *const films[] = { TG_MUSIC_FILMS_SD, TG_MUSIC_FILMS_INTERNAL, TG_MUSIC_DRIVE };
    if (argc == 5 && !strcmp(argv[1], "film")) {
        log_open();
        _exit(film_main(atoi(argv[2]), atoll(argv[3]), argv[4]));   /* what its threads and DJI's libraries hold goes with it */
    }
    const char *word = argc > 1 ? argv[1] : "show";
    const struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "\0" TG_MUSIC_SOCKET };
    const socklen_t len = offsetof(struct sockaddr_un, sun_path) + sizeof TG_MUSIC_SOCKET;
    g_words = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    while (bind(g_words, (const struct sockaddr *)&a, len) < 0) {
        if (errno == EADDRINUSE && sendto(g_words, word, strlen(word), MSG_DONTWAIT, (const struct sockaddr *)&a, len) > 0) return 0;
        if (errno != EADDRINUSE && errno != ECONNREFUSED) { perror("music"); return 1; }    /* refused: it has just ended */
    }
    if (!strcmp(word, "stop")) return 0;

    sigset_t ends;                  /* taken from here before a thread or the UI library's handler gets them */
    sigemptyset(&ends);
    sigaddset(&ends, SIGTERM);
    sigaddset(&ends, SIGINT);
    sigprocmask(SIG_BLOCK, &ends, NULL);
    g_signals = signalfd(-1, &ends, SFD_NONBLOCK | SFD_CLOEXEC);

    char volume[8] = "40", text[96], path[TGC_PATH_MAX];
    setenv("TG_RUN_DIR", TG_PATH_RUN "/" TG_MUSIC_MOD, 0);      /* started from a shell */
    setenv("TG_DATA_DIR", TG_PATH_DATA "/" TG_MUSIC_MOD, 0);
    log_open();
    tg_status_self(text, sizeof text);
    tg_status_store(in_run(path, TG_MUSIC_STATE), text);
    tgc_cfg_get(TG_MUSIC_MOD, "volume", volume, sizeof volume);
    drive_look();
    player_start(folders, 3, atoi(volume));
    say("started: %d songs", player_scan(is_set("shuffle", "1")));
    films_in(films, 3);
    bt_on_key(on_key);
    bt_reconnect();

    int screen = obey(!strcmp(word, "toggle") ? "play" : word);
    while (!g_end) {
        if (screen > SCREEN_NONE) {
            player_scan(is_set("shuffle", "1"));
            screen = screen_show(screen, place(), turn);
            /* opened and closed without playing, and no headphones to start it from: not worth a radio that stays on */
            bt_view b;
            bt_look(&b);
            if (screen == SCREEN_NONE && !g_played && b.phase != BT_CONNECTED && !bt_waiting(&b)) break;
            continue;
        }
        struct pollfd f[] = { { g_words, POLLIN, 0 }, { g_signals, POLLIN, 0 } };
        poll(f, 2, 1000);
        screen = turn();
    }
    unlink(in_run(path, TG_MUSIC_STATE));
    unlink(in_run(path, TG_HOME_STATUS));
    player_stop();
    drive_off();
    bt_off();
    say("ended");
    char late[16];                  /* switched on again meanwhile */
    if (g_end != KILLED && next_word(late)) execl("/proc/self/exe", argv[0], late, (char *)NULL);
    return 0;
}
