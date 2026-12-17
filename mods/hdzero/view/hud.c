// SPDX-License-Identifier: AGPL-3.0-or-later
/* The overlay lifecycle and temperature advisories follow TWGlass Analog FPV. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hud.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include "tg_contract.h"
#include "tg_temperature.h"
#include "g3_analog_hud.h"
#include "tg_popup.h"

typedef struct { char path[256]; tg_popup_hdr *map; size_t len; } hud_out_t;
typedef struct { int db, evm10, ant_db[4]; } hud_shown_t;

static void settle(int *shown, int now, int by) {
    if (now > *shown + by || now < *shown - by) *shown = now;
}

/* Share Analog's display, but colour the link by HDZero EVM rather than analog sync. */
static void hud_params(const hud_in_t *in, const hdz_settings_t *set, hud_shown_t *shown, g3h_params_t *out) {
    static const int row[4] = { G3H_R0, G3H_R1, G3H_A2, G3H_A3 };
    memset(out, 0, sizeof *out);
    out->side = set->hud_side;
    out->size = set->hud_size;
    out->is_4_3 = in->bars_beside && set->hud_side != HDZ_HUD_CENTER;
    snprintf(out->channel, sizeof out->channel, "%.2s", in->channel[0] ? in->channel : "--");
    uint32_t peak = 0;
    for (int a = 0; a < 4; a++) {
        if (!(in->ants >> a & 1u)) continue;
        out->used |= 1u << row[a];
        if (in->ant_pwr[a] > peak) peak = in->ant_pwr[a];
    }
    const unsigned a23 = 1u << G3H_A2 | 1u << G3H_A3, r01 = 1u << G3H_R0 | 1u << G3H_R1;
    out->shown = out->used & (out->used - 1u) ? out->used : out->used & r01 ? r01 : a23;
    out->quality = 1;
    if (!in->locked || !in->video) return;
    out->cvbs_ok = 1;
    settle(&shown->db, in->signal_db, 1);
    settle(&shown->evm10, in->evm_db_x10, 10);
    out->sig_db = shown->db;
    out->quality = shown->evm10 < -165 ? 4 : shown->evm10 < -135 ? 3 : shown->evm10 < -105 ? 2 : 1;
    for (int a = 0; a < 4; a++) {
        if (!(in->ants >> a & 1u)) continue;
        /* DSP reports one combined link. Use its EVM if per-antenna power isn't available. */
        if (!peak) { out->bars[row[a]] = out->quality; continue; }
        if (!in->ant_pwr[a]) continue;
        const float diff = 10.0f * log10f((float)in->ant_pwr[a] / (float)peak);
        settle(&shown->ant_db[a], in->signal_db + (int)lrintf(diff), 2);
        int db = shown->ant_db[a];
        out->bars[row[a]] = db >= -55 ? 4 : db >= -65 ? 3 : db >= -75 ? 2 : db >= -85 ? 1 : 0;
    }
}

/* Preserve the old Center option. Auto keeps the exact Analog layout in each shape. */
static void hud_place(g3h_cache_t *c, const hdz_settings_t *set) {
    if (!c->main_valid) return;
    int pos = set->hud_vpos;
    if (set->hud_side == HDZ_HUD_CENTER) {
        c->main_x = (TG_SCREEN_W - c->main_w) / 2;
        if (pos != HDZ_HUD_BOTTOM) pos = HDZ_HUD_TOP;
    }
    if (pos == HDZ_HUD_TOP) c->main_y = 36;
    if (pos == HDZ_HUD_MIDDLE) c->main_y = (TG_SCREEN_H - c->main_h) / 2;
    if (pos == HDZ_HUD_BOTTOM) c->main_y = TG_SCREEN_H - c->main_h - (set->hud_side == G3H_SIDE_RIGHT ? 130 : 36);
}

static void hud_withdraw(hud_out_t *o) {
    if (unlink(o->path) == 0 || errno == ENOENT) {
        if (o->map) { munmap(o->map, o->len); o->map = NULL; }
    }
}

static int hud_publish(hud_out_t *o, const g3h_cache_t *c) {
    if (!c->main_valid) {
        const int u = unlink(o->path);
        if (u < 0 && errno != ENOENT) return -1;                 /* the next call tries again */
        if (o->map) { munmap(o->map, o->len); o->map = NULL; return 1; }
        return u == 0 ? 1 : 0;
    }
    tg_popup_hdr *m = o->map;
    if (m && m->x == c->main_x && m->y == c->main_y && m->w == c->main_w && m->h == c->main_h)
        return tg_popup_write_card(m, c->main_px, c->main_w, 1);
    /* a new place or size: a new file, complete before it is renamed into place */
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.new", o->path);
    const size_t len = sizeof(tg_popup_hdr) + (size_t)c->main_w * (size_t)c->main_h * 4;
    const int fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        if (o->map && !c->last_main.cvbs_ok) hud_withdraw(o);    /* NO SIG: do not leave stale bars */
        return -1;
    }
    /* blocks reserved, not a sparse file: a full run directory fails here, not as SIGBUS on a write to the map */
    m = posix_fallocate(fd, 0, (off_t)len) == 0 ? mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (m == MAP_FAILED) {
        unlink(tmp);
        if (o->map && !c->last_main.cvbs_ok) hud_withdraw(o);
        return -1;
    }
    *m = (tg_popup_hdr){ .magic = TG_POPUP_MAGIC, .x = c->main_x, .y = c->main_y, .w = c->main_w, .h = c->main_h };
    tg_popup_write_card(m, c->main_px, c->main_w, 1);
    if (rename(tmp, o->path) < 0) {
        munmap(m, len);
        unlink(tmp);
        if (o->map && !c->last_main.cvbs_ok) hud_withdraw(o);
        return -1;
    }
    if (o->map) munmap(o->map, o->len);
    o->map = m;
    o->len = len;
    return 1;
}

static struct {
    pthread_t th;
    int on, lock;
    int quit;                       /* an eventfd: a stop does not wait for the next look */
    hud_sample_fn sample;
    hud_settings_fn on_settings;
    const char *config;
} R = { .quit = -1, .lock = -1 };

/* 200 ms; 1 at once when the HUD is to stop */
static int wait_quit(void) { return poll(&(struct pollfd){ R.quit, POLLIN, 0 }, 1, 200) > 0; }
static g3h_cache_t g_cache;                         /* 0.9 MB */

static void hud_temperature(g3h_params_t *p, const tg_temperatures *t) {
    static const char *const name[] = { "CPU", "RAD", "RF", "LCD L", "LCD R", "BATT" };
    int i = tg_temp_primary(t);
    if (i < 0) return;
    snprintf(p->sensor, sizeof p->sensor, "%s", name[i]);
    p->degrees = t->sensor[i].c10 / 10;
    p->heat = t->sensor[i].level;
}

static void run_path(char *out, size_t n, const char *name) {
    const char *root = getenv("TG_RUN_ROOT");
    snprintf(out, n, "%s/%s", root && *root ? root : TG_PATH_RUN, name);
}

static void *run(void *arg) {
    (void)arg;
    const struct sched_param sp = { 0 };            /* not the viewer's real-time priority: last in line */
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    setpriority(PRIO_PROCESS, 0, 10);
    hud_out_t out = { .map = NULL };
    run_path(out.path, sizeof out.path, TG_FILE_OVERLAY);
    /* The lock is what core.display shows the card for; it goes with this process, also when it crashes. Taken here,
     * not on the viewer's way, and tried again: core.display's look holds it shared for a moment every 20 ms, and a
     * viewer that is restarting may still hold it. */
    for (int warned = 0; flock(R.lock, LOCK_EX | LOCK_NB) < 0; warned = 1) {
        if (!warned) fprintf(stderr, "hud: the overlay is taken, trying again\n");
        if (wait_quit()) return NULL;
    }
    unlink(out.path);                               /* a previous writer's, e.g. after a crash; core.display drops it */
    hdz_settings_t set = { 0 };
    hud_shown_t shown = { 0 };
    tg_temperatures temps = { 0 };
    for (unsigned tick = 0;; tick++) {
        if (tick % 5 == 0) {
            const int previous = set.hud_vpos;
            hdz_settings_read(R.config, &set);
            if (set.hud_vpos != previous) g_cache.main_valid = 0;
            if (R.on_settings) R.on_settings(&set);
        }
        hud_in_t in;
        g3h_params_t p;
        R.sample(&in);
        hud_params(&in, &set, &shown, &p);
        if (p.side != G3H_SIDE_OFF) {
            struct timespec ts;
            clock_gettime(CLOCK_BOOTTIME, &ts);
            tg_temp_poll(&temps, TG_PATH_BLACKBOX_LOG, (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
            hud_temperature(&p, &temps);
        }
        g3h_update_cache(&g_cache, &p);
        hud_place(&g_cache, &set);
        hud_publish(&out, &g_cache);
        if (wait_quit()) break;
    }
    g_cache.main_valid = 0;
    hud_publish(&out, &g_cache);                    /* the card goes with the picture */
    return NULL;
}

void hud_start(hud_sample_fn sample, const char *config, hud_settings_fn on_settings) {
    char lock[300];
    run_path(lock, sizeof lock, TG_FILE_OVERLAY_LOCK);
    R.lock = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644);   /* locked by the thread */
    if (R.lock < 0) {
        fprintf(stderr, "hud: no overlay (no run directory)\n");
        return;
    }
    R.sample = sample;
    R.on_settings = on_settings;
    R.config = config;
    R.quit = eventfd(0, EFD_CLOEXEC);
    R.on = R.quit >= 0 && pthread_create(&R.th, NULL, run, NULL) == 0;
    if (!R.on) hud_stop();                          /* no writer: no lock kept either */
}

void hud_stop(void) {
    if (R.on) {
        eventfd_write(R.quit, 1);
        pthread_join(R.th, NULL);
        R.on = 0;
    }
    if (R.quit >= 0) close(R.quit);
    if (R.lock >= 0) close(R.lock);
    R.quit = R.lock = -1;
}
