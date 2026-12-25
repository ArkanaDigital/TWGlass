/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Inside DJI's UI: while a film runs, its idle manager is held busy, as Analog and HDZero do. With no aircraft linked and
 * no key pressed it would put the goggles to sleep in the middle of it. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/file.h>
#include <unistd.h>

#include "tg.h"
#include "tg_contract.h"
#include "tg_music_contract.h"

TG_MOD("music");

enum { ACTIVE = 0, SCREENSAVER = 1, BUSY = 3, AWAY = 4 };       /* MxPowerManagement::IdleManager's */

static const tg_host *H;
static const tg_display_api *display;
static char lock[256];
static int film, held, pending;
static struct {
    void *(*auto_object)(void *, void *), *idle, *idle_class;
    int (*state)(void *), (*has_reason)(void *);
    void (*become_busy)(void *), (*leave_busy)(void *);
} U;

/* on the UI's own thread */
static void apply(void *arg) {
    (void)arg;
    const int on = __atomic_load_n(&film, __ATOMIC_ACQUIRE);
    void *idle = on || held ? U.auto_object(U.idle, U.idle_class) : NULL;
    if (idle) {
        const int state = U.state(idle);
        if (on && (state == ACTIVE || state == SCREENSAVER || state == AWAY)) U.become_busy(idle);
        if (!on && state == BUSY && !(U.has_reason(idle) & 0xff)) U.leave_busy(idle);
        if (on != held) TG_LOG(H, TG_INFO, "a film %s: the goggles %s", on ? "runs" : "has ended", on ? "stay awake" : "may sleep again");
        held = on;
    }
    __atomic_store_n(&pending, 0, __ATOMIC_RELEASE);
}

/* the film's process holds the lock for as long as it lives */
static int running(void) {
    const int fd = open(lock, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const int taken = flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    close(fd);
    return taken;
}

static int find(void) {
    void *ew = dlopen("libew_gls.so", RTLD_NOW | RTLD_NOLOAD);
    if (!ew) ew = dlopen(TG_PATH_DJI_LIB_DIR "/libew_gls.so", RTLD_NOW | RTLD_NOLOAD);
    display = H->service_get(TG_SERVICE_DISPLAY, 2);
    if (!ew || !display) return 0;
    U.idle = dlsym(ew, "DuPowerManagementgIdleManager");
    U.idle_class = dlsym(ew, "__vmt_DuPowerManagementIdleManager");
    *(void **)&U.auto_object = dlsym(ew, "EwGetAutoObject");
    *(void **)&U.state = dlsym(ew, "MxPowerManagementIdleManager_OnGetState");
    *(void **)&U.has_reason = dlsym(ew, "MxPowerManagementIdleManager_Busy");
    *(void **)&U.become_busy = dlsym(ew, "MxPowerManagementIdleManager_onBecomeBusy");
    *(void **)&U.leave_busy = dlsym(ew, "MxPowerManagementIdleManager_onLeaveBusy");
    return U.idle && U.idle_class && U.auto_object && U.state && U.has_reason && U.become_busy && U.leave_busy;
}

static void *watch(void *arg) {
    (void)arg;
    for (int found = 0;; sleep(2)) {
        const int on = running();
        if ((!on && !__atomic_load_n(&held, __ATOMIC_RELAXED)) || __atomic_load_n(&pending, __ATOMIC_ACQUIRE)) continue;
        if (!found && !(found = find())) {              /* by the first film the UI is up */
            TG_LOG(H, TG_WARN, "the goggles may fall asleep during a film: DJI's idle manager is not found");
            return NULL;
        }
        __atomic_store_n(&film, on, __ATOMIC_RELEASE);
        __atomic_store_n(&pending, 1, __ATOMIC_RELAXED);
        if (display->ui_post(apply, NULL) < 0) __atomic_store_n(&pending, 0, __ATOMIC_RELAXED);
    }
    return NULL;
}

__attribute__((visibility("default")))
int tg_mod_init(const tg_host *host) {
    pthread_t t;
    char run[200];
    H = host;
    if (host->path(TG_PATH_KIND_RUN, NULL, run, sizeof run) <= 0) return 0;
    snprintf(lock, sizeof lock, "%s/" TG_MUSIC_FILM_LOCK, run);
    if (pthread_create(&t, NULL, watch, NULL) == 0) pthread_detach(t);
    return 0;
}
