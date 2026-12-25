/*
 * Key filter for the stock UI's input reads while an app is in front.
 *
 * Apps read the button devices themselves. One that doesn't take them
 * exclusively (tg_ui's EVIOCGRAB works in permissive sessions; under enforcing
 * it is not in dji_services' ioctl allowlist) leaves the hidden stock UI every
 * press, so it could navigate, or change settings, behind the app.
 * core.display filters the UI's own reads instead:
 *
 *  - only the watched keys (the contract's buttons); other input passes;
 *  - presses and repeats of the keys an app takes now are dropped: all of
 *    them while the GUI is hidden, the app's claimed keys while it shows;
 *  - a release passes only if the UI got the press, so the UI never thinks a
 *    key is still down (e.g. the OK that launched the app) and never sees a
 *    release without its press;
 *  - a trigger key (the console's key on the home screen) is ours: its press,
 *    its repeats and its release are dropped, and what it asks for is reported:
 *    at the press, or, with a hold time, as a tap when it is let go before that
 *    and as a hold once it is reached. The key's repeats and the events' own
 *    times tell; a key without repeats is told at its release.
 *
 * Header-only so a host test can drive it. SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef KEYFILTER_H
#define KEYFILTER_H

#include <linux/input.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { KF_TAP = 1, KF_HOLD = 2 };

/* One bit per key code. down: the UI got this key's press and not yet its release; taken: its
 * press was a trigger, so its repeats and release are ours too. since: the trigger's press, in ms,
 * while it is open whether it is a tap or a hold (else 0). */
typedef struct {
    unsigned char down[(KEY_MAX + 8) / 8];
    unsigned char taken[(KEY_MAX + 8) / 8];
    long long since;
} kf_state;

static inline int kf_watched(unsigned code, const unsigned *codes, int ncodes) {
    for (int i = 0; i < ncodes; i++)
        if (codes[i] == code) return 1;
    return 0;
}

static inline int kf_bit(const unsigned char *set, unsigned code) {
    return (__atomic_load_n(&set[code / 8], __ATOMIC_RELAXED) >> (code % 8)) & 1;
}

static inline void kf_set_bit(unsigned char *set, unsigned code, int on) {
    unsigned char bit = (unsigned char)(1u << (code % 8));
    if (on) __atomic_fetch_or(&set[code / 8], bit, __ATOMIC_RELAXED);
    else __atomic_fetch_and(&set[code / 8], (unsigned char)~bit, __ATOMIC_RELAXED);
}

static inline int kf_is_down(const kf_state *s, unsigned code) { return kf_bit(s->down, code); }
static inline void kf_set_down(kf_state *s, unsigned code, int on) { kf_set_bit(s->down, code, on); }

static inline long long kf_ms(const struct input_event *e) {
    return (long long)e->input_event_sec * 1000 + e->input_event_usec / 1000;
}

/* A trigger's repeat or release: what it asks for, once. */
static inline int kf_asks(kf_state *s, const struct input_event *e, int hold_ms) {
    const int held = kf_ms(e) - s->since >= hold_ms;
    if (!s->since || (e->value && !held)) return 0;
    s->since = 0;
    return held ? KF_HOLD : KF_TAP;
}

/* The menu entry a held trigger opens: the first `hold <mod> <entry>` line of the settings file
 * (host/core/src/plan.ts, settingsText); "" without one. */
static inline void kf_hold_entry(const char *settings, char *out, size_t n) {
    const char *line = strstr(settings, "\nhold\t"), *entry = line ? strchr(line + 6, '\t') : NULL;
    snprintf(out, n, "%.*s", entry ? (int)strcspn(entry + 1, "\t\n") : 0, entry ? entry + 1 : "");
}

/* Filter n input events in place; returns how many are left (in order).
 * drop: the watched keys whose presses the UI must not get now.
 * trigger: a watched key whose press is ours now (0: none); *fired: what it asked for last, KF_TAP
 * or KF_HOLD. hold_ms 0: every press is a tap, at once. */
static inline size_t kf_filter(kf_state *s, struct input_event *ev, size_t n, const unsigned *drop, int ndrop,
                               const unsigned *codes, int ncodes, unsigned trigger, int hold_ms, int *fired) {
    size_t out = 0;
    for (size_t i = 0; i < n; i++) {
        const struct input_event *e = &ev[i];
        int keep = 1;
        if (e->type == EV_KEY && e->code <= KEY_MAX && kf_watched(e->code, codes, ncodes)) {
            int asks = 0;
            if (e->value != 1 && kf_bit(s->taken, e->code) && e->code == trigger) asks = kf_asks(s, e, hold_ms);
            if (e->value == 0) {                 /* release: only after a press the UI got */
                keep = kf_is_down(s, e->code);
                kf_set_down(s, e->code, 0);
                kf_set_bit(s->taken, e->code, 0);
            } else if (kf_bit(s->taken, e->code)) {          /* repeat of a trigger's press */
                keep = 0;
            } else if (e->value == 1 && e->code == trigger) {
                keep = 0;
                kf_set_bit(s->taken, e->code, 1);
                s->since = hold_ms ? kf_ms(e) : 0;
                if (!hold_ms) asks = KF_TAP;
            } else if (kf_watched(e->code, drop, ndrop)) {   /* press or repeat the app takes */
                keep = 0;
            } else if (e->value == 1) {
                kf_set_down(s, e->code, 1);
            }
            if (asks && fired) *fired = asks;
        }
        if (keep) {
            if (out != i) ev[out] = *e;
            out++;
        }
    }
    return out;
}

#endif
