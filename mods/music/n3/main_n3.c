// SPDX-License-Identifier: AGPL-3.0-or-later
/* Goggles N3 Music: one process runs while Music is on, and a later start hands it a word over a
 * socket and ends. The songs, their order and the sound are mods/music's own; this wrapper uses
 * N3 paths and the audio service, and publishes what it plays in a status file for the console. */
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
#include "film_notes.h"
#include "music.h"
#include "player.h"
#include "screen.h"
#include "song.h"
#include "tg_music_contract.h"
#include "tgc.h"

static FILE *g_log;
static int g_words = -1, g_signals = -1;
static enum { STAYS, ENDS, KILLED } g_end;
#define N3_SCREEN_FILM 100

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

static void log_open(void) {
    char path[TGC_PATH_MAX], old[TGC_PATH_MAX];
    struct stat st;
    if (stat(in_run(path, TG_MUSIC_LOG), &st) == 0 && st.st_size > TG_MUSIC_LOG_MAX_BYTES)
        rename(path, in_run(old, TG_MUSIC_LOG ".1"));
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd >= 0) g_log = fdopen(fd, "a");
}

static int is_set(const char *key, const char *value) {
    char v[32] = "";
    if (tgc_cfg_get(TG_MUSIC_MOD, key, v, sizeof v) < 0) return 0;
    return !strcmp(v, value);
}

static void clean(char *dst, size_t n, const char *src) {
    size_t k = 0;
    for (; src && *src && k + 1 < n; src++) dst[k++] = *src == '\n' || *src == '\r' ? ' ' : *src;
    if (n) dst[k] = 0;
}

/* Written only when state or the half second of the song changes; the file is in RAM. */
static void tell(int force) {
    static char last[1024];
    static int last_half = -1, last_playing = -1, last_output = -1;
    player_view p;
    char out[1024], title[SONG_TEXT], artist[SONG_TEXT], why[96], where[8];
    player_look(&p);
    const int half = (int)(p.position * 2);
    if (!force && half == last_half && p.playing == last_playing && p.output == last_output) return;
    last_half = half;
    last_playing = p.playing;
    last_output = p.output;
    clean(title, sizeof title, p.title);
    clean(artist, sizeof artist, p.artist);
    clean(why, sizeof why, p.why);
    snprintf(where, sizeof where, "%s", p.output == PLAYER_USB ? "usb" : p.output == PLAYER_BT ? "bt" : "none");
    snprintf(out, sizeof out,
             "playing=%d\noutput=%s\nsong=%d\nsongs=%d\ntitle=%s\nartist=%s\nposition=%.2f\nlength=%.2f\nvolume=%d\nwhy=%s\n",
             p.playing, where, p.song, p.songs, title, artist, p.position, p.length, p.volume, why);
    if (!strcmp(out, last)) return;
    char path[TGC_PATH_MAX], tmp[TGC_PATH_MAX + 32];
    tgc_path(path, sizeof path, TG_N3_STATUS);
    snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    const size_t n = strlen(out);
    int ok = write(fd, out, n) == (ssize_t)n;
    if (close(fd) != 0) ok = 0;
    if (ok && rename(tmp, path) == 0) memcpy(last, out, sizeof last);
    else unlink(tmp);
}

static int parse_number(const char *s) {
    if (!s || !*s) return -1;
    char *end;
    long v = strtol(s, &end, 10);
    return *end || v < 0 || v > 100 ? -1 : (int)v;
}

static int place(void) {
    return is_set("position", "Left") ? PLACE_LEFT : is_set("position", "Right") ? PLACE_RIGHT : PLACE_BOTTOM;
}

static int obey(const char *word) {
    player_view p;
    player_look(&p);
    if (!strcmp(word, "show")) return SCREEN_PLAYER;
    else if (!strcmp(word, "songs")) return SCREEN_SONGS;
    else if (!strcmp(word, "films")) return SCREEN_FILMS;
    else if (!strcmp(word, "filmreq")) return N3_SCREEN_FILM;
    else if (!strcmp(word, "play")) player_play(!p.playing);
    else if (!strcmp(word, "pause")) player_play(0);
    else if (!strcmp(word, "resume")) player_play(1);
    else if (!strcmp(word, "next")) player_skip(1);
    else if (!strcmp(word, "previous")) player_skip(-1);
    else if (!strncmp(word, "volume=", 7)) {
        const int v = parse_number(word + 7);
        if (v >= 0) player_volume(v);
    } else if (!strncmp(word, "pick=", 5)) {
        const int v = parse_number(word + 5);
        if (v >= 0 && v < p.songs) player_pick(v);
    } else if (!strcmp(word, "stop") || !strcmp(word, "toggle")) {
        g_end = ENDS;
    }
    return -1;
}

static int next_word(char word[32]) {
    const ssize_t n = recv(g_words, word, 31, MSG_DONTWAIT);
    word[n > 0 ? n : 0] = 0;
    return n > 0;
}

static int turn(void) {
    static int drives;
    struct signalfd_siginfo s;
    char word[32];
    int screen = -1, changed = 0;
    while (next_word(word)) {
        const int k = obey(word);
        if (k >= 0) screen = k;
        changed = 1;
    }
    if (read(g_signals, &s, sizeof s) > 0) g_end = KILLED;
    if (drive_look() != drives) {
        drives = drive_look();
        player_scan(is_set("shuffle", "true") || is_set("shuffle", "1") || is_set("shuffle", "on"));
        changed = 1;
    }
    tell(changed);
    return g_end != STAYS ? SCREEN_NONE : screen;
}

static void on_key(int key) {
    player_view p;
    player_look(&p);
    if (key == BT_KEY_NEXT) player_skip(1);
    else if (key == BT_KEY_PREVIOUS) player_skip(-1);
    else player_play(key == BT_KEY_PLAY && !p.playing);
}

static void status_command(void) {
    char path[TGC_PATH_MAX], text[1024];
    tgc_path(path, sizeof path, TG_N3_STATUS);
    if (tgc_read(path, text, sizeof text) > 0) fputs(text, stdout);
    else puts("playing=0\noutput=none\nsong=0\nsongs=0\ntitle=\nartist=\nposition=0.00\nlength=0.00\nvolume=40\nwhy=stopped");
}

static int list_command(const char *kind) {
    const int films = !strcmp(kind, "films");
    const char *folders[3] = { films ? TG_MUSIC_FILMS_SD : TG_MUSIC_FOLDER_SD, films ? TG_MUSIC_FILMS_INTERNAL : TG_MUSIC_FOLDER_INTERNAL, TG_MUSIC_DRIVE };
    songs_t s = { .n = 0 };
    const int n = songs_scan(&s, folders, 3, films ? FILM_ENDINGS : SONG_ENDINGS);
    for (int i = 0; i < n; i++) {
        if (films) puts(s.path[i]);
        else {
            char name[SONG_TEXT];
            song_name(s.path[i], name, sizeof name);
            printf("%d\t%s\n", i, name);
        }
    }
    songs_free(&s);
    return 0;
}

static int read_film_request(char out[TGC_PATH_MAX]) {
    char path[TGC_PATH_MAX];
    tgc_path(path, sizeof path, TG_N3_FILM_REQUEST);
    long n = tgc_read(path, out, TGC_PATH_MAX);
    unlink(path);
    if (n <= 0) return 0;
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = 0;
    return out[0] != 0;
}

int main(int argc, char **argv) {
    const char *word = argc > 1 ? argv[1] : "show";
    if (argc == 5 && !strcmp(argv[1], "film")) {
        log_open();
        _exit(film_main(atoi(argv[2]), atoll(argv[3]), argv[4]));
    }
    if (!strcmp(word, "filmfile")) {
        if (argc < 3) { fprintf(stderr, "usage: tw-music filmfile <path>\n"); return 2; }
        char req[TGC_PATH_MAX];
        tgc_path(req, sizeof req, TG_N3_FILM_REQUEST);
        if (tgc_write_str(req, argv[2]) < 0) return 1;
        word = "filmreq";
    }
    if (!strcmp(word, "status")) { status_command(); return 0; }
    if (!strcmp(word, "list")) {
        const char *kind = argc > 2 ? argv[2] : "songs";
        return list_command(!strcmp(kind, "films") ? "films" : "songs");
    }
    const struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "\0" TG_MUSIC_SOCKET };
    const socklen_t len = offsetof(struct sockaddr_un, sun_path) + sizeof TG_MUSIC_SOCKET;
    g_words = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    while (bind(g_words, (const struct sockaddr *)&a, len) < 0) {
        if (errno == EADDRINUSE && sendto(g_words, word, strlen(word), MSG_DONTWAIT, (const struct sockaddr *)&a, len) > 0) return 0;
        if (errno != EADDRINUSE && errno != ECONNREFUSED) { perror("music"); return 1; }
    }
    if (!strcmp(word, "stop")) return 0;

    sigset_t ends;
    sigemptyset(&ends);
    sigaddset(&ends, SIGTERM);
    sigaddset(&ends, SIGINT);
    sigprocmask(SIG_BLOCK, &ends, NULL);
    g_signals = signalfd(-1, &ends, SFD_NONBLOCK | SFD_CLOEXEC);

    char volume[8] = "40", path[TGC_PATH_MAX], rundir[TGC_PATH_MAX];
    tgc_path(rundir, sizeof rundir, TG_N3_RUN);
    if (!getenv("TG_RUN_DIR")) setenv("TG_RUN_DIR", rundir, 1);
    if (!getenv("TG_DATA_DIR")) setenv("TG_DATA_DIR", rundir, 1);
    tgc_mkdirs(rundir, 0755);
    log_open();
    tgc_cfg_get(TG_MUSIC_MOD, "volume", volume, sizeof volume);
    const char *folders[3] = { TG_MUSIC_FOLDER_SD, TG_MUSIC_FOLDER_INTERNAL, TG_MUSIC_DRIVE };
    static const char *const films[] = { TG_MUSIC_FILMS_SD, TG_MUSIC_FILMS_INTERNAL, TG_MUSIC_DRIVE };
    drive_look();
    player_start(folders, 3, atoi(volume));
    films_in(films, 3);
    say("started: %d songs", player_scan(is_set("shuffle", "true") || is_set("shuffle", "1") || is_set("shuffle", "on")));
    bt_on_key(on_key);
    bt_reconnect();

    /* A fresh start with "toggle" plays; a running one ends on "toggle". */
    char first[32];
    snprintf(first, sizeof first, "%s", !strcmp(word, "toggle") ? "play" : word);
    int screen = obey(first);
    tell(1);
    while (!g_end) {
        if (screen == N3_SCREEN_FILM) {
            char film[TGC_PATH_MAX], why[128] = "";
            if (!read_film_request(film)) { screen = -1; continue; }
            say("film: %s", film);
            playlist:
            if (screen == N3_SCREEN_FILM) {
                int last = 0;
                const int64_t left = film_left(film, &last);
                int go = film_show(film, left, turn, why);
                if (why[0]) say("film: %s", why);
                unlink(TG_N3_FLAG);
                if (go == N3_SCREEN_FILM) {
                    if (!read_film_request(film)) { screen = -1; continue; }
                    say("film: %s", film);
                    goto playlist;
                }
                screen = go > SCREEN_NONE ? go : -1;
            }
            continue;
        }
        if (screen > SCREEN_NONE) {
            player_scan(is_set("shuffle", "true") || is_set("shuffle", "1") || is_set("shuffle", "on"));
            screen = screen_show(screen, place(), turn);
            continue;
        }
        struct pollfd f[] = { { g_words, POLLIN, 0 }, { g_signals, POLLIN, 0 } };
        poll(f, 2, 200);
        screen = turn();
    }
    tgc_path(path, sizeof path, TG_N3_STATUS);
    unlink(path);
    unlink(TG_N3_FLAG);
    player_stop();
    drive_off();
    bt_off();
    say("ended");
    char late[32];
    if (g_end != KILLED && next_word(late)) execl("/proc/self/exe", argv[0], late, (char *)NULL);
    return 0;
}
