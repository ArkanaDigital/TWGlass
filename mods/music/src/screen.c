// SPDX-License-Identifier: AGPL-3.0-or-later
/* What the mod shows: the player at the edge of the live picture, the search for headphones, the list of songs. */
#include <complex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt.h"
#include "drive.h"
#include "film.h"
#include "parts.h"
#include "player.h"
#include "screen.h"
#include "tgc.h"

#define STAYS_MS 6000               /* the player, after the last key */
#define EXPLAINS_MS 15000           /* while it says what is missing */

/* ---- the sound's picture --------------------------------------------------------------------------- */

#define BANDS 32
#define FFT 1024

/* How strong each band from 60 Hz to 9 kHz is, 0..1 beside the loudest of the last seconds, so that a quiet
 * recitation moves as much as a loud song. */
static void spectrum(const int16_t *pcm, int rate, float *band) {
    static float complex w[FFT / 2];
    static float top;
    float complex a[FFT];
    float m[FFT / 2];
    if (crealf(w[0]) == 0) for (int i = 0; i < FFT / 2; i++) w[i] = cexpf(-2 * (float)M_PI * I * (float)i / FFT);
    for (int i = 0, j = 0; i < FFT; i++) {
        a[j] = (float)pcm[i] / 32768 * (.5f - .5f * cosf(2 * (float)M_PI * (float)i / FFT));
        int bit = FFT / 2;
        for (; j & bit; bit >>= 1) j ^= bit;
        j |= bit;
    }
    for (int half = 1; half < FFT; half *= 2)
        for (int i = 0; i < FFT; i += 2 * half)
            for (int k = 0; k < half; k++) {
                const float complex t = w[k * (FFT / 2 / half)] * a[i + k + half];
                a[i + k + half] = a[i + k] - t;
                a[i + k] += t;
            }
    for (int i = 0; i < FFT / 2; i++) m[i] = cabsf(a[i]) / (FFT / 8);
    top = fmaxf(top * .995f, .01f);                     /* silence stays silence */
    for (int b = 0; b < BANDS; b++) {
        const float f = 60 * powf(150, (float)b / BANDS) * FFT / (float)rate, end = f * powf(150, 1.f / BANDS);
        const int i = (int)f;
        band[b] = m[i] + (m[i + 1] - m[i]) * (f - (float)i);            /* the lowest lie between two lines */
        for (int k = i + 1; k <= (int)end; k++) band[b] = fmaxf(band[b], m[k]);
        band[b] *= sqrtf((float)(b + 6) / BANDS);       /* music has less of the high ones */
        top = fmaxf(top, band[b]);
    }
    for (int b = 0; b < BANDS; b++) band[b] = unit(1 + log10f(band[b] / top + 1e-6f) / 1.6f);
}

/* The song as a line of dots; sound pulls them out to bars, its low notes in the middle. */
static void wave(tg_ui *ui, int x0, int x1, int cy, int half, const float *band, float played) {
    const int n = dots_n(x0, x1);
    float high[TG_UI_W / 8];
    for (int i = 0; i < n; i++) {
        const float d = fabsf((float)(2 * i - n + 1)) / (float)n * (BANDS - 1);
        high[i] = band[(int)d] + (band[(int)d + 1 < BANDS ? (int)d + 1 : (int)d] - band[(int)d]) * (d - floorf(d));
    }
    dots(ui, x0, x1, cy, half, high, played);
}

/* ---- the player ---------------------------------------------------------------------------------------- */

/* what is written on it; the wave, the time and the pressed part's glow move over that */
typedef struct {
    char title[SONG_TEXT], artist[SONG_TEXT], out[48], length[16];
    int charge;                     /* the headphones', 0: not told */
    char say[128];                  /* in place of the wave: what is missing, or went wrong */
    int warn;                       /* say: something is wrong */
    dial stick;
} face;

static const box PLACES[] = { [PLACE_BOTTOM] = { 370, 872, 1180, 172 }, [PLACE_LEFT] = { 48, 250, 344, 580 },
                              [PLACE_RIGHT] = { 1528, 250, 344, 580 } };

/* everything but the wave; returns where that goes */
static box player_still(tg_ui *ui, int place, const face *f) {
    box b = PLACES[place];
    if (place == PLACE_BOTTOM) {
        pebble(ui, b);
        b.y += 12;
        const int x = b.x + 196, end = b.x + b.w - 32;
        const int room = output_name(ui, end - 400, end, b.y + 19, f->out, f->charge, 1) - 30;
        const int w = text(ui, TG_FONT_STRONG, x, b.y + 13, f->title, room - x, C_TEXT);
        if (room - x - w > 120) text(ui, TG_FONT_SMALL, x + w + 18, b.y + 19, f->artist, room - x - w - 18, C_SOFT);
        if (f->say[0]) {
            text(ui, TG_FONT_SMALL, x, b.y + 85, f->say, end - x, f->warn ? C_AMBER : C_SOFT);
            return (box){ 0, 0, 0, 0 };
        }
        text_right(ui, TG_FONT_SMALL, end, b.y + 85, f->length, C_SOFT);
        return (box){ x + 86, b.y + 74, end - x - 172, 60 };
    }
    glass(ui, b, C_GLASS, C_GLASS_EDGE, 28, 1);
    const box t = { b.x + 28, b.y + 72, b.w - 56, 0 };
    output_name(ui, t.x, t.x + t.w, b.y + 22, f->out, f->charge, 0);
    const int down = tg_ui_text_width(ui, TG_FONT_STRONG, f->title) <= t.w ? 48 : 0;     /* one line sits by the wave */
    wrapped(ui, TG_FONT_STRONG, (box){ t.x, t.y + down, t.w, 0 }, f->title, 2, 0, C_TEXT);
    text(ui, TG_FONT_SMALL, t.x, t.y + 96, f->artist, t.w, C_SOFT);
    if (f->say[0]) {
        wrapped(ui, TG_FONT_SMALL, (box){ t.x, b.y + 214, t.w, 0 }, f->say, 4, 0, f->warn ? C_AMBER : C_SOFT);
        return (box){ 0, 0, 0, 0 };
    }
    text_right(ui, TG_FONT_SMALL, t.x + t.w, b.y + 318, f->length, C_SOFT);
    return (box){ t.x, b.y + 214, t.w, 96 };
}

/* the bands as they are drawn: up at once, down slowly, and still when nothing is heard */
static void listen(float *band, int playing) {
    int16_t pcm[FFT];
    float now[BANDS] = { 0 };
    const int rate = player_heard(pcm, FFT);
    if (playing) spectrum(pcm, rate, now);
    for (int i = 0; i < BANDS; i++) band[i] += (now[i] - band[i]) * (now[i] > band[i] ? .55f : .18f);
}

/* A light running along the dots from the middle: headphones are being connected. */
static void calling(float *band, int64_t now) {
    for (int i = 0; i < BANDS; i++) {
        const float v = cosf((float)M_PI * ((float)i / BANDS * 1.4f - (float)(now % 1400) / 700));
        band[i] = v > 0 ? .3f * v * v * v * v : 0;
    }
}

/* ---- the player's loop -------------------------------------------------------------------------------------- */

static int asked;                   /* to play, before there were headphones */

static face player_face(const player_view *p, const bt_view *b, int64_t since_volume) {
    face f;
    memset(&f, 0, sizeof f);        /* compared as a whole */
    f.stick = (dial){ G_MORE, G_LESS, G_PREVIOUS, G_NEXT, 0, p->volume, since_volume < 1200 };
    const int none = p->output == PLAYER_NOWHERE && b->phase != BT_CONNECTED;
    snprintf(f.title, sizeof f.title, "%s", p->songs ? p->title : "No songs yet");
    snprintf(f.artist, sizeof f.artist, "%s", p->songs ? p->artist : "");
    snprintf(f.out, sizeof f.out, "%s", p->output == PLAYER_USB ? "USB-C" : !none ? b->name : bt_waiting(b) ? "Connecting…" : "No headphones");
    if (p->output != PLAYER_USB) f.charge = bt_charge(b);
    if (!p->songs) {
        snprintf(f.say, sizeof f.say, "Copy MP3 files to the SD card's Music folder.");
        return f;
    }
    f.stick.middle = none && !bt_waiting(b) ? G_HEADPHONES : p->playing ? G_PAUSE : G_PLAY;
    if (p->why[0] || (none && b->why[0])) {
        snprintf(f.say, sizeof f.say, "%s", p->why[0] ? p->why : b->why);
        f.warn = 1;
    } else if (none && !bt_waiting(b)) {
        snprintf(f.say, sizeof f.say, "Press OK to pair headphones, or plug some into USB-C.");
    }
    clock_text(f.length, p->length);
    return f;
}

static int player_screen(int place, int (*turn)(void)) {
    const box b = PLACES[place];
    const int cx = place == PLACE_BOTTOM ? b.x + 86 : b.x + b.w / 2, cy = place == PLACE_BOTTOM ? b.y + b.h / 2 : b.y + 464;
    const float r = place == PLACE_BOTTOM ? 76 : 88;
    tg_ui *ui = open_at(b);
    if (!ui) return SCREEN_NONE;
    static face f, drawn;
    static float band[BANDS];
    press pressed = { 0, 0 };
    int64_t next = tgc_mono_ms(), used = next, volume_at = -9999;
    box w = { 0, 0, 0, 0 };
    int go = -1;
    for (int first = 1; go < 0; first = 0) {
        const int64_t now = tgc_mono_ms();
        player_view p;
        bt_view bt;
        player_look(&p);
        bt_look(&bt);
        if (asked && !p.playing) {              /* it found nothing to play on */
            if (bt.phase == BT_CONNECTED) player_play(1);
            else if (!p.why[0] && !bt_waiting(&bt)) { go = SCREEN_PAIR; break; }
        }
        if (p.playing && p.output != PLAYER_NOWHERE) asked = 0;
        f = player_face(&p, &bt, now - volume_at);
        if (first || memcmp(&f, &drawn, sizeof f)) {
            w = player_still(ui, place, &f);
            stick(ui, cx, cy, r, &f.stick, (press){ 0, 0 }, now);
            keep(ui, b);
            drawn = f;
        } else {
            put_back(ui, b, 0, b.h);
        }
        if (now - pressed.at < 400) stick(ui, cx, cy, r, &f.stick, pressed, now);
        if (bt_waiting(&bt) && p.output == PLAYER_NOWHERE) calling(band, now);
        else listen(band, p.playing && p.output != PLAYER_NOWHERE);
        if (w.w) {
            char at[16];
            clock_text(at, p.position);
            tg_ui_text(ui, TG_FONT_SMALL, place == PLACE_BOTTOM ? w.x - 86 : w.x, place == PLACE_BOTTOM ? w.y + 11 : w.y + 104, at, C_SOFT);
            wave(ui, w.x, w.x + w.w, w.y + w.h / 2, w.h / 2, band, p.length > 0 ? (float)(p.position / p.length) : 0);
        }
        const int k = frame_key(ui, &next);
        if ((go = turn()) == SCREEN_PLAYER) { used = now; go = -1; }
        if (go >= 0) break;
        if (now - used > (f.say[0] || bt_waiting(&bt) ? EXPLAINS_MS : STAYS_MS)) go = SCREEN_NONE;
        if (k == TG_UI_NONE) continue;
        used = now;
        if (k == TG_UI_BACK || k == TG_UI_EXIT) { go = SCREEN_NONE; continue; }
        if (tg_ui_held(ui) && (k == TG_UI_LEFT || k == TG_UI_RIGHT)) continue;     /* also the LEFT that opened it */
        pressed = (press){ k, now };
        switch (k) {
        case TG_UI_UP: case TG_UI_DOWN:
            player_volume(p.volume + (k == TG_UI_UP ? VOLUME_STEP : -VOLUME_STEP));
            volume_at = now;
            break;
        case TG_UI_LEFT: player_skip(-1); break;
        case TG_UI_RIGHT: player_skip(1); break;
        case TG_UI_OK:
            if (!p.songs) break;
            asked = f.stick.middle == G_HEADPHONES;   /* the USB-C socket is looked at when it is to play */
            player_play(!p.playing);
            break;
        }
    }
    tg_ui_close(ui);
    return go;
}

/* ---- pairing ------------------------------------------------------------------------------------------------------ */

#define STAGE_Y (CARD.y + 178)      /* the middle of the picture: goggles, what goes between them, earbuds */
#define STAGE_DOWN 184              /* how much lower it lies with nothing listed below */
#define GOGGLES_X (CARD.x + 170)
#define BUDS_X (CARD.x + CARD.w - 170)
#define ROWS_Y (CARD.y + 446)
#define ROW_H 82
#define ROWS 4
#define BROKEN_MS 1800
#define DONE_MS 1700

static float d_goggles(float x, float y) {
    const float s = fabsf(x), nose = 19 - hypotf(x, y - 42);
    const float body = fmaxf(d_box(x, y, 55, 31, 21), nose), lens = fmaxf(d_box(x, y, 44, 20, 12), nose + 10);
    const float strap = d_box(s - 63, y - 1, 5, 14, 3), antenna = d_line(s, y, 40, -38, 47, -50, 4.6f);
    return fminf(fminf(fmaxf(body, -lens), strap), antenna);
}

static void dot(tg_ui *ui, float px, float py, float r, uint32_t argb) {
    const float fx = px - floorf(px), fy = py - floorf(py);
    SHAPE(ui, floorf(px), floorf(py), r + 1, argb, d_disc(x - fx, y - fy, r));
}

static void signal_bars(tg_ui *ui, int x, int y, int dbm) {
    const int level = !dbm ? 0 : dbm > -55 ? 4 : dbm > -65 ? 3 : dbm > -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) tg_ui_rect(ui, x + i * 9, y - 9 - i * 6, 6, 9 + i * 6, 2, i < level ? C_TEXT : C_TRACK);
}

static int listing(const bt_view *v) { return v->phase == BT_SEARCHING; }

/* "L 85%  R 80%  Case 60%", without the parts that are not there */
static void charge_text(char out[48], const int charge[3]) {
    static const char *const parts[] = { "L", "R", "Case" };
    int n = 0;
    for (int i = 0; i < 3; i++) if (charge[i]) n += snprintf(out + n, 48 - (size_t)n, "%s%s %d%%", n ? "  " : "", parts[i], charge[i]);
}

/* everything but what goes between goggles and earbuds; `down`: the picture's way to the middle of the card, 0..1 */
static void pair_still(tg_ui *ui, const bt_view *v, int chosen, int first, float down) {
    const int rows = listing(v) && v->n && down == 0, y0 = (int)(down * STAGE_DOWN);
    char head[96], place[16] = "";
    const char *more = "", *ok = NULL;
    if (rows && v->n > ROWS) snprintf(place, sizeof place, "%d of %d", chosen + 1, v->n);
    if (rows) ok = v->list[chosen].paired == 2 ? "Player" : v->list[chosen].paired ? "Connect" : "Pair";
    if (v->phase == BT_FAILED) ok = "Try again";
    card(ui, "Pair headphones", ok, NULL, NULL, place);

    if (v->phase == BT_PAIRING) snprintf(head, sizeof head, "Pairing with %s", v->name), more = "Keep them near the goggles.";
    else if (v->phase == BT_CONNECTING) snprintf(head, sizeof head, "Connecting to %s", v->name), more = "Keep them near the goggles.";
    else if (v->phase == BT_CONNECTED) snprintf(head, sizeof head, "Connected to %s", v->name), more = "Hold the stick left to open the player, also in flight.";
    else if (v->why[0]) {                       /* what happened, and what to do now */
        const char *end = strstr(v->why, ". ");
        snprintf(head, sizeof head, "%.*s", (int)(end ? end - v->why : (int)strcspn(v->why, ".")), v->why);
        if (end) more = end + 2;
    }
    else if (!listing(v)) snprintf(head, sizeof head, "Starting Bluetooth");
    else if (v->n) snprintf(head, sizeof head, "Choose your headphones"), more = "Not listed? Put them in pairing mode.";
    else snprintf(head, sizeof head, "Looking for headphones"), more = "Put them in pairing mode:";
    const box b = { CARD.x + IN, CARD.y + 300 + y0, CARD.w - 2 * IN, 0 };
    wrapped(ui, TG_FONT_STRONG, b, head, 1, 1, v->why[0] ? C_AMBER : C_TEXT);
    wrapped(ui, TG_FONT_SMALL, (box){ b.x, b.y + 52, b.w, 0 }, more, 2, 1, C_SOFT);

    SHAPE(ui, GOGGLES_X, STAGE_Y + y0, 72, C_TEXT, d_goggles(x, y));
    const int there = v->phase == BT_PAIRING || v->phase == BT_CONNECTING || v->phase == BT_CONNECTED || (listing(v) && v->n);
    sign(ui, G_EARBUDS, BUDS_X, (float)(STAGE_Y + y0), 112, there ? C_TEXT : C_TRACK);
    if (listing(v) && !v->n && down == 0) {
        static const struct { int sign; const char *what, *how; } ways[] = {
            { G_EARBUDS, "Earbuds", "Open the case and hold its button until the light blinks." },
            { G_HEADPHONES, "Headphones", "Hold the power button until the light blinks." },
        };
        for (int i = 0; i < 2; i++) {
            const int y = ROWS_Y + i * 116;
            sign(ui, ways[i].sign, CARD.x + IN + 32, (float)y + 44, 50, C_GOLD);
            tg_ui_text(ui, TG_FONT_STRONG, CARD.x + IN + 84, y, ways[i].what, C_TEXT);
            text(ui, TG_FONT_SMALL, CARD.x + IN + 84, y + 48, ways[i].how, CARD.w - 2 * IN - 84, C_SOFT);
        }
    }
    for (int i = first; rows && i < v->n && i < first + ROWS; i++) {
        const int y = ROWS_Y + (i - first) * (ROW_H + 6), on = i == chosen;
        char state[48];
        snprintf(state, sizeof state, "%s", v->list[i].paired == 2 ? "In use" : v->list[i].paired ? "Paired" : "");
        if (v->list[i].paired == 2 && (v->charge[0] || v->charge[1])) charge_text(state, v->charge);
        row(ui, y, ROW_H, on);
        signal_bars(ui, CARD.x + IN, y + ROW_H / 2 + 14, v->list[i].signal);
        const int w = tg_ui_text_width(ui, TG_FONT_SMALL, state);
        text_right(ui, TG_FONT_SMALL, CARD.x + CARD.w - IN, y + (ROW_H - 37) / 2, state, C_SOFT);
        text(ui, TG_FONT_STRONG, CARD.x + IN + 56, y + (ROW_H - 48) / 2, v->list[i].name, CARD.w - 2 * IN - 76 - w, on ? C_CHOSEN : C_TEXT);
    }
}

/* between the goggles and the earbuds, at height cy: `since` ms into this phase; broken: since the last try went wrong */
static void pair_moving(tg_ui *ui, int phase, float cy, int64_t now, int64_t since, int64_t broken) {
    const float from = GOGGLES_X + 88, to = BUDS_X - 80, wide = to - from;
    if (broken < BROKEN_MS || phase == BT_FAILED) {
        const float gone = phase == BT_FAILED ? .5f : (float)broken / BROKEN_MS, apart = 26 + 40 * gone;
        for (float d = apart; d < wide / 2; d += 13)
            for (int side = -1; side < 2; side += 2)
                dot(ui, from + wide / 2 + (float)side * d, cy, 3.5f, fade(C_RED, 1.3f - gone));
        return;
    }
    if (phase == BT_PAIRING || phase == BT_CONNECTING || phase == BT_CONNECTED) {
        const int done = phase == BT_CONNECTED;
        for (int i = 0; i <= (int)(wide / 13); i++) {
            const float at = (float)i * 13 / wide, middle = fabsf(at - .5f) * wide;
            /* both sides call and meet in the middle */
            const float run = cosf(2 * (float)M_PI * (fabsf(at - .5f) + (float)(now % 1100) / 1100));
            const float v = done ? .35f : run > 0 ? run * run * run : 0;
            if (done && middle < 50) continue;
            dot(ui, from + (float)i * 13, cy, 3 + 3 * v, done ? C_GREEN : v > .1f ? C_GOLD : C_QUIET);
        }
        if (done) {
            const float turn = unit((float)since / 380);
            SHAPE(ui, from + wide / 2, cy, 42, C_GREEN, d_arc(x, y, 37, -(float)M_PI / 2 + turn * (float)M_PI, turn * (float)M_PI, 3));
            if (since > 260) sign(ui, G_CHECK, from + wide / 2, cy, 26 + 20 * unit((float)(since - 260) / 160), C_GREEN);
        }
        return;
    }
    for (int i = 0; i < 4; i++) {   /* the goggles call */
        const float t = (float)((now + i * 650) % 2600) / 2600, r = 20 + t * (wide - 10), light = sinf((float)M_PI * sqrtf(t));
        const int n = (int)(asinf(unit((34 + 70 * sinf((float)M_PI * t)) / r)) * r / 15);
        for (int k = -n; k <= n; k++) {
            const float a = (float)k * 15 / r;
            dot(ui, from - 30 + r * cosf(a), cy + r * sinf(a), 3.2f, fade(C_GOLD, light * (phase == BT_SEARCHING ? 1 : .4f)));
        }
    }
}

static int pair_screen(int (*turn)(void)) {
    tg_ui *ui = open_at(CARD);
    if (!ui) return SCREEN_NONE;
    int go = -1, chosen = 0, first = 0, phase = BT_OFF, searched = 0;
    unsigned id = 0;                /* the chosen one: the list is sorted anew all the time */
    const int64_t opened = tgc_mono_ms();
    int64_t next = opened, since = opened, broken = opened - BROKEN_MS;
    float down = 1;
    static bt_view v, drawn;
    static int drawn_chosen;
    bt_search(1);
    for (int fresh = 1; go < 0; fresh = 0) {
        const int64_t now = tgc_mono_ms();
        memset(&v, 0, sizeof v);
        bt_look(&v);
        if (!searched && v.phase != BT_SEARCHING && now - opened < 600) v.phase = BT_STARTING;     /* what was before */
        searched |= v.phase == BT_SEARCHING;
        chosen = 0;
        for (int i = 0; i < v.n; i++) if (v.list[i].id == id) chosen = i;
        first = scrolled(first, chosen, ROWS);
        if (first > 0 && first + ROWS > v.n) first = v.n > ROWS ? v.n - ROWS : 0;
        if (v.phase != phase) {
            if ((phase == BT_PAIRING || phase == BT_CONNECTING) && v.why[0]) broken = now;
            phase = v.phase;
            since = now;
        }
        const float to = listing(&v) ? 0 : 1, was = down;
        down = fabsf(to - down) < .02f ? to : down + (to - down) * .28f;
        const int cy = STAGE_Y + (int)(down * STAGE_DOWN);
        if (fresh || down != was || memcmp(&v, &drawn, sizeof v) || chosen != drawn_chosen) {
            pair_still(ui, &v, chosen, first, down);
            keep(ui, CARD);
            drawn = v;
            drawn_chosen = chosen;
        } else {
            put_back(ui, CARD, cy - CARD.y - 116, cy - CARD.y + 116);
        }
        pair_moving(ui, phase, (float)cy, now, now - since, now - broken);
        const int k = frame_key(ui, &next);
        if ((go = turn()) == SCREEN_PAIR) go = -1;
        if (go >= 0) break;
        if (phase == BT_CONNECTED && now - since > DONE_MS) go = SCREEN_PLAYER;
        if (k == TG_UI_BACK || k == TG_UI_EXIT) { asked = 0; go = SCREEN_NONE; }
        if (k == TG_UI_OK && phase == BT_FAILED) bt_search(1);
        if (!listing(&v) || !v.n || down > 0) continue;
        if (k == TG_UI_UP && chosen > 0) id = v.list[chosen - 1].id;
        else if (k == TG_UI_DOWN && chosen < v.n - 1) id = v.list[chosen + 1].id;
        else if (k == TG_UI_OK && v.list[chosen].paired == 2) go = SCREEN_PLAYER;
        else if (k == TG_UI_OK) bt_choose(v.list[chosen].id);
        else if (!id) id = v.list[0].id;        /* stays with the one first shown as chosen */
    }
    bt_search(0);
    tg_ui_close(ui);
    return go;
}

/* ---- the songs ------------------------------------------------------------------------------------------------------ */

#define SONGS_Y (CARD.y + 208)
#define SONG_H 74
#define SONGS 8

static void songs_still(tg_ui *ui, const player_view *p, int chosen, int first) {
    char place[24] = "", length[16];
    if (p->songs) snprintf(place, sizeof place, "%d of %d", chosen + 1, p->songs);
    card(ui, "Songs", p->songs ? "Play" : NULL, p->songs > SONGS ? "‹ ›" : NULL, "Page", place);
    const int x = CARD.x + IN, w = CARD.w - 2 * IN;
    if (!p->songs) {
        wrapped(ui, TG_FONT_STRONG, (box){ x, CARD.y + 330, w, 0 }, "No songs yet", 1, 1, C_TEXT);
        if (drive_why()[0]) wrapped(ui, TG_FONT_SMALL, (box){ x, CARD.y + 388, w, 0 }, drive_why(), 2, 1, C_AMBER);
        else wrapped(ui, TG_FONT_SMALL, (box){ x, CARD.y + 388, w, 0 }, "Copy MP3 files to the SD card's Music folder, or plug in a USB drive with them.", 2, 1, C_SOFT);
        return;
    }
    const int t = text(ui, TG_FONT_STRONG, x, CARD.y + 70, p->title, w, C_TEXT);
    if (w - t > 120) text(ui, TG_FONT_SMALL, x + t + 18, CARD.y + 76, p->artist, w - t - 18, C_SOFT);
    clock_text(length, p->length);
    text_right(ui, TG_FONT_SMALL, x + w, CARD.y + 134, length, C_SOFT);
    tg_ui_rect(ui, x, SONGS_Y - 10, w, 2, 0, C_SHEET_EDGE);
    for (int i = first; i < p->songs && i < first + SONGS; i++) {
        char name[SONG_TEXT];
        const int y = SONGS_Y + (i - first) * SONG_H, on = i == chosen;
        player_name(i, name, sizeof name);
        row(ui, y, SONG_H, on);
        const int font = tg_ui_text_width(ui, TG_FONT_STRONG, name) <= w - 44 ? TG_FONT_STRONG : TG_FONT_SMALL;
        text(ui, font, x + 44, y + (SONG_H - tg_ui_line_height(ui, font)) / 2, name, w - 44, on ? C_CHOSEN : C_TEXT);
    }
}

static int songs_screen(int (*turn)(void)) {
    tg_ui *ui = open_at(CARD);
    if (!ui) return SCREEN_NONE;
    static player_view p, drawn;
    static float band[BANDS];
    player_look(&p);
    int go = -1, chosen = p.song, first = 0, drawn_chosen = -1, drives = 0;
    int64_t next = tgc_mono_ms();
    while (go < 0) {
        memset(&p, 0, sizeof p);
        player_look(&p);
        const double position = p.position;
        p.position = 0;                         /* moves with the wave */
        if (chosen >= p.songs) chosen = p.songs ? p.songs - 1 : 0;
        first = scrolled(first, chosen, SONGS);
        if (chosen != drawn_chosen || drives != drive_look() || memcmp(&p, &drawn, sizeof p)) {
            songs_still(ui, &p, chosen, first);
            keep(ui, CARD);
            drawn = p;
            drawn_chosen = chosen;
            drives = drive_look();
        } else {
            put_back(ui, CARD, 60, CARD.h - 60);
        }
        listen(band, p.playing && p.output != PLAYER_NOWHERE);
        if (p.songs) {
            const int x = CARD.x + IN, w = CARD.w - 2 * IN;
            char at[16];
            clock_text(at, position);
            tg_ui_text(ui, TG_FONT_SMALL, x, CARD.y + 134, at, C_SOFT);
            wave(ui, x + 86, x + w - 86, CARD.y + 153, 28, band, p.length > 0 ? (float)(position / p.length) : 0);
            const int y = SONGS_Y + (p.song - first) * SONG_H + SONG_H / 2;
            for (int i = 0; p.song >= first && p.song < first + SONGS && i < 3; i++) {
                const int h = 6 + (int)(26 * band[3 + i * 7]);
                tg_ui_rect(ui, x + i * 10, y - h / 2, 6, h, 3, C_GOLD);
            }
        }
        const int k = frame_key(ui, &next);
        if ((go = turn()) == SCREEN_SONGS) go = -1;
        if (go >= 0) break;
        if (k == TG_UI_BACK || k == TG_UI_EXIT) go = SCREEN_NONE;
        else if (k == TG_UI_UP && chosen > 0) chosen--;
        else if (k == TG_UI_DOWN && chosen < p.songs - 1) chosen++;
        else if (k == TG_UI_LEFT) chosen = chosen > SONGS ? chosen - SONGS : 0;
        else if (k == TG_UI_RIGHT) chosen += SONGS;
        else if (k == TG_UI_OK && p.songs) {
            asked = 1;
            player_pick(chosen);
            go = SCREEN_PLAYER;
        }
    }
    tg_ui_close(ui);
    return go;
}

int screen_show(int which, int place, int (*turn)(void)) {
    switch (which) {
    case SCREEN_PAIR: return pair_screen(turn);
    case SCREEN_SONGS: return songs_screen(turn);
    case SCREEN_FILMS: return films_screen(turn);
    default: return player_screen(place, turn);
    }
}
