// SPDX-License-Identifier: AGPL-3.0-or-later
/* The way to the page for phones, told on a card, and the films that are chosen there. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "bt.h"
#include "film.h"
#include "film_notes.h"
#include "parts.h"
#include "phone.h"
#include "screen.h"
#include "tg_music_contract.h"
#include "tgc.h"
#include "wifi.h"

#ifndef IDLE_MS                     /* the tests' is shorter */
#define IDLE_MS (10 * 60 * 1000)    /* neither a phone nor a key */
#endif

static void line(tg_ui *ui, int y, int font, const char *what, const char *is, uint32_t argb) {
    const int x = CARD.x + IN + 200;
    tg_ui_text(ui, TG_FONT_SMALL, CARD.x + IN + 20, y - tg_ui_line_height(ui, TG_FONT_SMALL) / 2, what, C_SOFT);
    text(ui, font, x, y - tg_ui_line_height(ui, font) / 2, is, CARD.x + CARD.w - IN - x, argb);
}

/* `failed`: why the last film ended by itself, or the page cannot be served */
static void phone_still(tg_ui *ui, const wifi_view *w, int here, const char *failed) {
    const int on = w->phase == WIFI_ON, off = w->phase == WIFI_OFF || w->phase == WIFI_FAILED;
    const box b = { CARD.x + IN, CARD.y + 300, CARD.w - 2 * IN, 0 };
    const char *more = "";
    char head[128];
    card(ui, "Movies from phone", off ? "Try again" : NULL, NULL, NULL, "");
    pair_of(ui, G_PHONE, STAGE_Y, here);
    if (off) snprintf(head, sizeof head, "Wi-Fi is off"), more = w->why;
    else if (failed[0]) more = first_sentence(failed, head, sizeof head);
    else if (!on) snprintf(head, sizeof head, "%s", w->why[0] ? "Starting the goggles' own Wi-Fi" : "Starting Wi-Fi"), more = w->why;
    else if (here) snprintf(head, sizeof head, "Your phone is here"), more = "Choose a film on its page.";
    else if (w->hotspot) snprintf(head, sizeof head, "On your phone"), more = "Join the goggles' Wi-Fi, then open this address in the browser.";
    else snprintf(head, sizeof head, "On your phone"), more = "Join the same Wi-Fi, then open this address in the browser.";
    const int lines = wrapped(ui, TG_FONT_STRONG, b, head, 2, 1, failed[0] || off ? C_AMBER : C_TEXT);
    wrapped(ui, TG_FONT_SMALL, (box){ b.x, b.y + 4 + lines * 48, b.w, 0 }, more, 3, 1, C_SOFT);
    if (!on) return;                                /* there may be another phone */
    int y = CARD.y + 500;
    line(ui, y, TG_FONT_STRONG, "Wi-Fi", w->name, C_TEXT);
    if (w->password[0]) line(ui, y += 78, TG_FONT_STRONG, "Password", w->password, C_TEXT);
    line(ui, y + 92, TG_FONT_TITLE, "Address", w->address, C_CHOSEN);
}

/* 1: a film has been chosen; else `go` is what follows */
static int wait_for_film(phone_view *v, const char *failed, int *go, int (*turn)(void)) {
    phone_look(v);
    if (v->film) return 1;
    tg_ui *ui = open_at(CARD);
    if (!ui) { *go = SCREEN_NONE; return 0; }
    static wifi_view w, drawn;
    char lock[TGC_PATH_MAX];
    int phase = -1, fresh = 1;
    int64_t next = tgc_mono_ms(), used = next, since = next;
    tgc_join(lock, sizeof lock, getenv("TG_RUN_DIR"), TG_MUSIC_FILM_LOCK);
    const int awake = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (awake >= 0) flock(awake, LOCK_EX);              /* awake.c: whoever types an address wears no goggles */
    while (*go < 0) {
        const int64_t now = tgc_mono_ms();
        wifi_look(&w);
        phone_look(v);
        if (v->film) break;
        const int is = w.phase == WIFI_STARTING ? BT_STARTING : w.phase != WIFI_ON ? BT_FAILED : v->here ? BT_CONNECTED : BT_SEARCHING;
        if (is != phase) { phase = is; since = now; fresh = 1; }
        if (fresh || memcmp(&w, &drawn, sizeof w)) {
            phone_still(ui, &w, v->here, failed);
            keep(ui, CARD);
            drawn = w;
            fresh = 0;
        } else {
            put_back(ui, CARD, STAGE_Y - CARD.y - 116, STAGE_Y - CARD.y + 116);
        }
        between(ui, phase, STAGE_Y, now, now - since, BROKEN_MS);
        const int k = frame_key(ui, &next);
        if ((*go = turn()) == SCREEN_PHONE) *go = -1;
        if (*go >= 0) break;
        if (k != TG_UI_NONE || v->here) used = now;
        if (k == TG_UI_OK && phase == BT_FAILED) wifi_on();
        if (k == TG_UI_BACK || k == TG_UI_EXIT || now - used > IDLE_MS) *go = SCREEN_NONE;
    }
    if (awake >= 0) close(awake);
    tg_ui_close(ui);
    return *go < 0;
}

int phone_screen(int (*turn)(void)) {
    char page[TGC_PATH_MAX] = "", why[128] = "";
    int go = -1, last;
    const ssize_t n = readlink("/proc/self/exe", page, sizeof page - 32);
    if (n > 0) page[n] = 0;
    /* <mod>/bin/music */
    for (int i = 0; i < 2 && strrchr(page, '/'); i++) *strrchr(page, '/') = 0;
    strcat(page, "/" TG_MUSIC_PAGE);
    if (phone_on(TG_MUSIC_PHONE_PORT, page) < 0) snprintf(why, sizeof why, "The page for your phone cannot be opened. %s.", strerror(errno));
    wifi_on();
    for (phone_view v; wait_for_film(&v, why, &go, turn) && go < 0;) go = film_show(v.path, film_left(v.path, &last), turn, why);
    phone_off();
    wifi_off();
    return go;
}
