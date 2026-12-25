// SPDX-License-Identifier: AGPL-3.0-or-later
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <sys/wait.h>
#include <unistd.h>

#include "music.h"
#include "tg_contract.h"
#include "tg_status.h"
#include "tgc.h"
#include "wifi.h"

extern char **environ;

static pid_t starter;               /* `network up` while it runs */
static int own;                     /* of the hotspot: the second try */
static int answer = -1;             /* what it prints */
static char ours[48];               /* the link it has brought up for us, as `network down` takes it */
static char failed[200];

/* the value of `key` in lines of key=value; "": it is not there */
static void value(const char *text, const char *key, char *out, size_t n) {
    const size_t k = strlen(key);
    out[0] = 0;
    for (const char *l = text; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, key, k) && l[k] == '=') { snprintf(out, n, "%.*s", (int)strcspn(l + k + 1, "\r\n"), l + k + 1); return; }
}

/* ours, with the Network mod's own folder and settings */
static char **its_environment(void) {
    static char mod[] = "TG_MOD_ID=" TG_NETWORK_MOD, run[TGC_PATH_MAX], conf[TGC_PATH_MAX], *env[256];
    const char *folder = getenv("TG_RUN_DIR"), *config = getenv("TG_CONFIG_FILE");
    int n = 0;
    snprintf(run, sizeof run, "TG_RUN_DIR=%.*s" TG_NETWORK_MOD, (int)(strrchr(folder, '/') + 1 - folder), folder);
    if (config && strrchr(config, '/')) snprintf(conf, sizeof conf, "TG_CONFIG_FILE=%.*s" TG_NETWORK_MOD ".conf", (int)(strrchr(config, '/') + 1 - config), config);
    else snprintf(conf, sizeof conf, "TG_CONFIG_FILE=" TG_PATH_CONFIG "/" TG_NETWORK_MOD ".conf");
    for (char **e = environ; *e && n < 252; e++)
        if (strncmp(*e, "TG_MOD_ID=", 10) && strncmp(*e, "TG_RUN_DIR=", 11) && strncmp(*e, "TG_CONFIG_FILE=", 15)) env[n++] = *e;
    env[n++] = mod;
    env[n++] = run;
    env[n++] = conf;
    env[n] = NULL;
    return env;
}

/* the process, and at `out` where what it says is read; -1 */
static pid_t ask(const char *what, const char *more, int *out) {
    const char *its = getenv("TG_NETWORK_BIN");
    char *const argv[] = { (char *)(its && *its ? its : TG_PATH_CURRENT "/" TG_NETWORK_BIN), (char *)what, (char *)more, NULL };
    char **env = its_environment();
    int pair[2];
    if (pipe(pair) < 0) return -1;
    const pid_t parent = getpid(), pid = fork();
    if (pid == 0) {                 /* as film.c's: this process has other threads, nothing here may take a lock */
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
        if (getppid() != parent) _exit(1);
        dup2(open("/dev/null", O_RDONLY), 0);
        dup2(pair[1], 1);
        dup2(pair[1], 2);
        for (int i = 3; i < 1024; i++) close(i);
        execve(argv[0], argv, env);
        _exit(127);
    }
    close(pair[1]);
    if (pid < 0) { close(pair[0]); return -1; }
    fcntl(pair[0], F_SETFD, FD_CLOEXEC);
    fcntl(pair[0], F_SETFL, O_NONBLOCK);        /* the link's keeper may hold the other end */
    *out = pair[0];
    return pid;
}

static void try_with(const char *mode) {
    starter = ask("up", mode, &answer);
    if (starter < 0) { starter = 0; snprintf(failed, sizeof failed, "%s", strerror(errno)); }
}

/* the starter has; `more`: another try is wanted */
static void ended(int status, int more) {
    char said[2048], v[32], pid[16], start[32];
    const ssize_t n = read(answer, said, sizeof said - 1);
    said[n > 0 ? n : 0] = 0;
    close(answer);
    answer = -1;
    starter = 0;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        failed[0] = 0;
        value(said, "changed", v, sizeof v);
        value(said, "pid", pid, sizeof pid);
        value(said, "start", start, sizeof start);
        if (!strcmp(v, "1")) snprintf(ours, sizeof ours, "--holder=%s:%s", pid, start);
        return;
    }
    /* the last thing it said: "network: the reason" */
    char *line = strrchr(said, '\n');
    if (line && !line[1]) { *line = 0; line = strrchr(said, '\n'); }
    line = line ? line + 1 : said;
    if (!strncmp(line, "network: ", 9)) line += 9;
    const int missing = WIFEXITED(status) && WEXITSTATUS(status) == 127;
    snprintf(failed, sizeof failed, "%s", missing ? "Install the Network mod too: it brings the goggles' Wi-Fi." :
             line[0] ? line : "The Network mod gave no reason. Its log may have one.");
    if (failed[0] >= 'a' && failed[0] <= 'z') failed[0] -= 32;
    say("wifi: %s", failed);
    if (!more || missing || own) return;
    own = 1;
    try_with("hotspot");
}

void wifi_on(void) {
    if (starter > 0) return;
    failed[0] = 0;
    own = 0;
    try_with(NULL);
}

void wifi_look(wifi_view *v) {
    char path[TGC_PATH_MAX], text[1024], state[16], mode[16];
    tg_status s = { 0 };
    int status;
    memset(v, 0, sizeof *v);
    if (starter > 0 && waitpid(starter, &status, WNOHANG) == starter) ended(status, 1);
    tgc_join(path, sizeof path, getenv("TG_RUN_DIR"), "../" TG_NETWORK_MOD "/network.state");
    if (tg_status_read(path, text, sizeof text) == 0) {
        tg_status_parse(text, &s);
        value(text, "state", state, sizeof state);
        if (s.pid > 1 && tg_status_writer_alive(&s)) v->phase = !strcmp(state, "up") ? WIFI_ON : WIFI_STARTING;
    }
    /* with new settings the Network mod brings it up anew, in another process; between the two it is never off */
    if (ours[0] && starter <= 0) {
        if (v->phase == WIFI_OFF) ours[0] = 0;
        else snprintf(ours, sizeof ours, "--holder=%ld:%llu", s.pid, s.start);
    }
    if (v->phase != WIFI_ON || starter > 0) {       /* until the starter has said whose link it is */
        v->phase = starter > 0 ? WIFI_STARTING : failed[0] ? WIFI_FAILED : v->phase;
        snprintf(v->why, sizeof v->why, "%s", failed);
        return;
    }
    value(text, "mode", mode, sizeof mode);
    value(text, "ssid", v->name, sizeof v->name);
    value(text, "address", v->address, sizeof v->address);
    v->hotspot = !strcmp(mode, "hotspot");
    if (v->hotspot) tgc_cfg_get(TG_NETWORK_MOD, "ap_psk", v->password, sizeof v->password);
}

static int gone(pid_t pid, int *status) {
    for (int ms = 0; ms < TG_NETWORK_STOP_WAIT_MS; ms += 20, usleep(20000)) if (waitpid(pid, status, WNOHANG) == pid) return 1;
    kill(pid, SIGKILL);
    waitpid(pid, status, 0);
    return 0;
}

void wifi_off(void) {
    int status, out;
    if (starter > 0) {
        kill(starter, SIGTERM);     /* it undoes what it has begun, unless it was just ready */
        gone(starter, &status);
        ended(status, 0);
    }
    failed[0] = 0;
    if (!ours[0]) return;
    const pid_t pid = ask("down", ours, &out);
    if (pid > 0) { gone(pid, &status); close(out); }
    ours[0] = 0;
}
