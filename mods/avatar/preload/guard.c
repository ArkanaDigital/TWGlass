/*
 * guard.c — what the session cannot do for itself:
 *
 *   an armed O4 aircraft   only a live idle sample permits a session
 *   a session was killed   run/avatar/radio without its lock: starts `fpvos_view stock`, which puts DJI's firmware back
 *
 *                          unless fpvOS has the radio by now: it does that itself when it ends
 *
 *   DJI's UI               told whether a session runs (stock_osd.c, record.c)
 *
 * After entry.c of the Analog mod and of OpenOFDM.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fpvos_session.h"
#include "osd.h"
#include "avatar_radio.h"
#include "tg_status.h"

static const tg_host *H;
static char g_run[200], g_bin[300];

static int file(char *out, size_t cap, const char *name) {
    const int n = snprintf(out, cap, "%s/%s", g_run, name);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

/* As the menu starts a program: not our child, in its own session, without our preloads. Only exec-safe calls after
 * the fork: this process has many threads. */
static void run_stock(void) {
    extern char **environ;
    static char *env[256];
    int n = 0;
    for (int i = 0; environ[i] && n < 255; i++)
        if (strncmp(environ[i], "LD_PRELOAD=", 11)) env[n++] = environ[i];
    env[n] = NULL;
    char *argv[] = { g_bin, (char *)"stock", NULL };
    const pid_t pid = fork();
    if (pid == 0) {
        if (fork() != 0) _exit(0);
        setsid();
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        for (int fd = 3; fd < 1024; fd++) close(fd); /* the UI's devices */
        execve(g_bin, argv, env);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
}

static void restore_step(const char *radio, const char *lock) {
    static int wait, tries;
    if (wait > 0) { wait--; return; }
    if (access(radio, F_OK) != 0) { tries = 0; return; }
    if (fpvos_lock_held(lock) || fpvos_lock_held(TG_RADIO_LOCK)) return;
    /* Only the recovery process may check and clear the boot marker under the radio lock. */
    if (tries >= TG_AVATAR_RESTORE_TRIES) return;
    if (++tries == TG_AVATAR_RESTORE_TRIES) TG_LOG(H, TG_ERROR, "last try to put DJI's radio firmware back; if O4 stays away restart the goggles");
    else TG_LOG(H, TG_WARN, "a session was killed: putting DJI's radio firmware back");
    run_stock();
    wait = TG_AVATAR_RESTORE_ROUNDS;
}

static void *guard_thread(void *arg) {
    (void)arg;
    char radio[256], lock[256], status[256];
    if (file(radio, sizeof radio, TG_FPVOS_RADIO_FILE) || file(lock, sizeof lock, TG_AVATAR_SESSION_LOCK) ||
        file(status, sizeof status, TG_HOME_STATUS)) return NULL;
    int ready = open(AVATAR_READY, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (ready < 0) TG_LOG(H, TG_ERROR, "Open Avatar disabled: cannot publish O4 status");
    int held = 0;
    if (!fpvos_lock_held(lock)) (void)unlink(status); /* why an earlier session failed */
    int ui = 0;
    for (;;) {
        if (!ui && stock_osd_start(H) == 0) {
            ui = 1;
            record_start(H);
        }
        const int on = fpvos_lock_held(lock);
        stock_osd_session(on);
        if (ui) {
            stock_osd_watch();
            record_step(on);
        }
        const int idle = ui && stock_osd_idle();
        if (ready >= 0 && held != idle) {
            struct flock lk = { .l_type = idle ? F_WRLCK : F_UNLCK, .l_whence = SEEK_SET };
            if (fcntl(ready, F_SETLK, &lk) == 0) held = idle;
            else if (held) { close(ready); ready = -1; }
        }
        restore_step(radio, lock);
        usleep(TG_AVATAR_GUARD_MS * 1000);
    }
    return NULL;
}

void guard_start(const tg_host *host) {
    H = host;
    char files[200];
    pthread_t t;
    if (H->path(TG_PATH_KIND_RUN, NULL, g_run, sizeof g_run) <= 0 ||
        H->path(TG_PATH_KIND_FILES, NULL, files, sizeof files) <= 0) return;
    snprintf(g_bin, sizeof g_bin, "%s/bin/fpvos_view", files);
    if (pthread_create(&t, NULL, guard_thread, NULL) == 0) pthread_detach(t);
    else TG_LOG(H, TG_ERROR, "no guard: a killed session would keep the radio until a restart");
}
