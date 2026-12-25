// SPDX-License-Identifier: AGPL-3.0-or-later
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt.h"
#include "music.h"
#include "parts.h"
#include "tgc.h"

/* ---- text ---------------------------------------------------------------------------------------- */

int text(tg_ui *ui, int font, int x, int y, const char *s, int room, uint32_t argb) {
    char cut[160];
    snprintf(cut, sizeof cut - 3, "%s", s);
    for (size_t n = strlen(cut); tg_ui_text_width(ui, font, cut) > room; ) {
        if (!n) return 0;
        for (n--; n && cut[n - 1] == ' '; n--) { }
        memcpy(cut + n, "…", sizeof "…");
    }
    return tg_ui_text(ui, font, x, y, cut, argb);
}

void text_right(tg_ui *ui, int font, int x, int y, const char *s, uint32_t argb) {
    tg_ui_text(ui, font, x - tg_ui_text_width(ui, font, s), y, s, argb);
}

int wrapped(tg_ui *ui, int font, box b, const char *s, int lines, int centre, uint32_t argb) {
    const int h = tg_ui_line_height(ui, font);
    int took = 0;
    while (*s && took < lines) {
        char line[160];
        int fits = 0, k = 0;
        for (; k < (int)sizeof line - 1 && s[k]; k++) {
            line[k] = s[k];
            line[k + 1] = 0;
            if (tg_ui_text_width(ui, font, line) > b.w) break;
            if (s[k + 1] == ' ' || !s[k + 1]) fits = k + 1;
        }
        if (!fits || took == lines - 1) fits = (int)strlen(s) < (int)sizeof line ? (int)strlen(s) : (int)sizeof line - 1;
        snprintf(line, (size_t)fits + 1, "%s", s);
        const int w = tg_ui_text_width(ui, font, line);
        text(ui, font, centre && w < b.w ? b.x + (b.w - w) / 2 : b.x, b.y + took++ * h, line, b.w, argb);
        for (s += fits; *s == ' '; s++) { }
    }
    return took;
}

void clock_text(char out[16], double s) {
    const int all = (int)s;
    if (all >= 3600) snprintf(out, 16, "%d:%02d:%02d", all / 3600 % 1000, all / 60 % 60, all % 60);
    else snprintf(out, 16, "%d:%02d", all / 60, all % 60);
}

/* ---- what is played ----------------------------------------------------------------------------------- */

enum { STEP = 13, WIDE = 7 };

int dots_n(int x0, int x1) { return (x1 - x0 + STEP - WIDE) / STEP; }

void dots(tg_ui *ui, int x0, int x1, int cy, int half, const float *high, float played) {
    const int n = dots_n(x0, x1), left = x0 + (x1 - x0 - n * STEP + STEP - WIDE) / 2;
    for (int i = 0; i < n; i++) {
        const int h = WIDE + 2 * (int)(high[i] * (float)(half - WIDE / 2) + .5f);
        tg_ui_rect(ui, left + i * STEP, cy - h / 2, WIDE, h, WIDE / 2, ((float)i + .5f) / (float)n <= played ? C_GOLD : C_QUIET);
    }
}

const char *first_sentence(const char *why, char *head, size_t n) {
    const char *end = strstr(why, ". ");
    snprintf(head, n, "%.*s", (int)(end ? end - why : (int)strcspn(why, ".")), why);
    return end ? end + 2 : "";
}

/* ---- the stick and the bar ------------------------------------------------------------------------------- */

void stick(tg_ui *ui, int cx, int cy, float r, const dial *d, press p, int64_t now) {
    const struct { int key, sign; float dx, dy; } parts[] = {
        { TG_UI_UP, d->up, 0, -1 }, { TG_UI_DOWN, d->down, 0, 1 }, { TG_UI_LEFT, d->left, -1, 0 }, { TG_UI_RIGHT, d->right, 1, 0 },
    };
    const float glow = p.k ? unit(1.6f - (float)(now - p.at) / 220) : 0;
    const float knob = r - 10, core = r * .38f, from = 3 * (float)M_PI / 4, all = 3 * (float)M_PI / 4;
    SHAPE(ui, cx, cy, knob, C_KNOB, d_disc(x, y, knob));
    SHAPE(ui, cx, cy, r, C_TRACK, d_arc(x, y, r - 3, from + all, all, 2.6f));
    if (d->volume) {
        const float half = all * (float)d->volume / 100;
        SHAPE(ui, cx, cy, r, C_GOLD, d_arc(x, y, r - 3, from + half, half, 2.6f));
    }
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        const float dx = parts[i].dx, dy = parts[i].dy, on = p.k == parts[i].key ? glow : 0;
        if (on > 0)
            SHAPE(ui, cx, cy, knob, fade(C_GOLD, on), fmaxf(fmaxf(d_disc(x, y, knob - 2), core + 4 - hypotf(x, y)),
                                                            (fabsf(x * dy - y * dx) - (x * dx + y * dy)) * .707f + 2));
        sign(ui, parts[i].sign, (float)cx + dx * r * .61f, (float)cy + dy * r * .61f, r * .27f, on > .5f ? C_INK : C_TEXT);
    }
    const float big = core + (p.k == TG_UI_OK ? 3 * glow : 0);
    SHAPE(ui, cx, cy, big, d->middle ? C_GOLD : C_TRACK, d_disc(x, y, big));
    if (d->number) {
        char n[8];
        snprintf(n, sizeof n, "%d", d->volume);
        tg_ui_text(ui, TG_FONT_SMALL, cx - tg_ui_text_width(ui, TG_FONT_SMALL, n) / 2,
                   cy - tg_ui_line_height(ui, TG_FONT_SMALL) / 2, n, C_INK);
    } else {
        sign(ui, d->middle, (float)cx, (float)cy, core * 1.05f, C_INK);
    }
}

void glass(tg_ui *ui, box b, uint32_t fill, uint32_t edge, int radius, int line) {
    for (int y = b.y; y < b.y + b.h; y++) memset(tg_ui_pixels(ui) + (size_t)y * TG_UI_W + b.x, 0, (size_t)b.w * 4);
    tg_ui_rect(ui, b.x, b.y, b.w, b.h, radius, fill);
    tg_ui_outline(ui, b.x, b.y, b.w, b.h, radius, line, edge);
}

int output_name(tg_ui *ui, int x, int end, int y, const char *name, int charge, int right) {
    if (charge) {
        const uint32_t argb = charge > 20 ? C_SOFT : charge > 10 ? C_AMBER : C_RED;
        char percent[8];
        snprintf(percent, sizeof percent, "%d%%", charge);
        text_right(ui, TG_FONT_SMALL, end, y, percent, argb);
        end -= tg_ui_text_width(ui, TG_FONT_SMALL, percent) + 42;
        tg_ui_outline(ui, end, y + 11, 30, 16, 4, 2, argb);
        tg_ui_rect(ui, end + 30, y + 16, 3, 6, 1, argb);
        tg_ui_rect(ui, end + 4, y + 15, 1 + 21 * charge / 100, 8, 1, argb);
        end -= 16;
    }
    const int from = end - 34 - tg_ui_text_width(ui, TG_FONT_SMALL, name);
    if (right && from > x) x = from;
    sign(ui, G_HEADPHONES, (float)x + 12, (float)y + 18, 25, C_SOFT);
    text(ui, TG_FONT_SMALL, x + 34, y, name, end - x - 34, C_SOFT);
    return x;
}

/* a disc run together with a strip that ends `w` to the right */
static float d_pebble(float x, float y, float w) {
    const float disc = d_disc(x, y, 85.5f), strip = d_box(x - w / 2, y, w / 2 - .5f, 66, 30);
    const float k = 24, t = fmaxf(k - fabsf(disc - strip), 0) / k;
    return fminf(disc, strip) - t * t * k / 4;
}

void pebble(tg_ui *ui, box b) {
    static uint32_t *made;          /* working it out takes the goggles 180 ms, in which a film would stand */
    static int made_w, made_h;
    const float w = (float)b.w - 86;
    const size_t row = (size_t)b.w * 4;
    uint32_t *px = tg_ui_pixels(ui) + (size_t)b.y * TG_UI_W + b.x;
    if (made && made_w == b.w && made_h == b.h) {
        for (int y = 0; y < b.h; y++) memcpy(px + (size_t)y * TG_UI_W, made + (size_t)y * (size_t)b.w, row);
        return;
    }
    for (int y = 0; y < b.h; y++) memset(px + (size_t)y * TG_UI_W, 0, row);
    AREA(ui, b.x + 86, b.y + 86, -86, -86, b.w - 86, 86, C_GLASS, d_pebble(x, y, w));
    AREA(ui, b.x + 86, b.y + 86, -86, -86, b.w - 86, 86, C_GLASS_EDGE, fabsf(d_pebble(x, y, w) + .5f) - .5f);
    free(made);
    made_w = b.w;
    made_h = b.h;
    if (!(made = malloc(row * (size_t)b.h))) return;
    for (int y = 0; y < b.h; y++) memcpy(made + (size_t)y * (size_t)b.w, px + (size_t)y * TG_UI_W, row);
}

/* ---- frames ----------------------------------------------------------------------------------------------- */

static uint32_t *kept;

int keep_room(box b) {
    free(kept);
    return (kept = malloc((size_t)b.w * (size_t)b.h * 4)) ? 0 : -1;
}

void keep(tg_ui *ui, box b) {
    for (int y = 0; kept && y < b.h; y++)
        memcpy(kept + (size_t)y * (size_t)b.w, tg_ui_pixels(ui) + (size_t)(b.y + y) * TG_UI_W + b.x, (size_t)b.w * 4);
}

void put_back(tg_ui *ui, box b, int from, int to) {
    for (int y = from; kept && y < to; y++)
        memcpy(tg_ui_pixels(ui) + (size_t)(b.y + y) * TG_UI_W + b.x, kept + (size_t)y * (size_t)b.w, (size_t)b.w * 4);
}

tg_ui *open_at(box b) {
    tg_ui *ui = tg_ui_open_popup_at("music", b.x, b.y, b.w, b.h);
    if (!ui) {
        say("no screen: another one is open, or core.display does not answer");
        return NULL;
    }
    tg_ui_key_sounds(ui);
    if (keep_room(b) < 0) { tg_ui_close(ui); return NULL; }
    return ui;
}

int frame_key(tg_ui *ui, int64_t *next) {
    static int64_t taken;
    const int64_t now = tgc_mono_ms();
    *next = *next + FRAME_MS > now ? *next + FRAME_MS : now;
    tg_ui_present(ui);
    const int k = tg_ui_key(ui, (int)(*next - now));
    if (k == TG_UI_NONE) return k;
    *next = tgc_mono_ms();                  /* its effect is drawn at once */
    if (tg_ui_held(ui) && *next - taken < HELD_MS) return TG_UI_NONE;
    taken = *next;
    return k;
}

/* ---- the card -------------------------------------------------------- */

static int hint(tg_ui *ui, int x, const char *key, const char *what) {
    const int w = tg_ui_text_width(ui, TG_FONT_SMALL, key) + 12, y = CARD.y + CARD.h - 57;
    tg_ui_rect(ui, x, y + 3, w, 30, 5, 0xff243043u);
    tg_ui_outline(ui, x, y + 3, w, 30, 5, 1, C_SOFT);
    tg_ui_text(ui, TG_FONT_SMALL, x + 6, y, key, C_TEXT);
    return x + w + 7 + tg_ui_text(ui, TG_FONT_SMALL, x + w + 7, y, what, C_SOFT) + 18;
}

void card(tg_ui *ui, const char *title, const char *ok, const char *key, const char *does, const char *place) {
    glass(ui, CARD, C_SHEET, C_SHEET_EDGE, 12, 2);
    tg_ui_text(ui, TG_FONT_STRONG, CARD.x + (CARD.w - tg_ui_text_width(ui, TG_FONT_STRONG, title)) / 2, CARD.y + 14, title, C_TEXT);
    int x = CARD.x + 28;
    if (ok) x = hint(ui, x, "OK", ok);
    x = hint(ui, x, "BACK", "Close");
    if (key) hint(ui, x, key, does);
    text_right(ui, TG_FONT_SMALL, CARD.x + CARD.w - IN, CARD.y + CARD.h - 57, place, C_SOFT);
}

void row(tg_ui *ui, int y, int h, int chosen) {
    if (!chosen) return;
    tg_ui_rect(ui, ROW_X, y, ROW_W, h, 12, C_ROW);
    tg_ui_outline(ui, ROW_X, y, ROW_W, h, 12, 4, C_CHOSEN);
}

int scrolled(int first, int chosen, int shown) {
    return chosen < first ? chosen : chosen >= first + shown ? chosen - shown + 1 : first;
}

/* ---- the goggles and what they look for ------------------------------------------------------------------- */

#define GOGGLES_X (CARD.x + 170)
#define OTHER_X (CARD.x + CARD.w - 170)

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

void pair_of(tg_ui *ui, int other, int cy, int there) {
    SHAPE(ui, GOGGLES_X, cy, 72, C_TEXT, d_goggles(x, y));
    sign(ui, other, OTHER_X, (float)cy, 112, there ? C_TEXT : C_TRACK);
}

void between(tg_ui *ui, int phase, float cy, int64_t now, int64_t since, int64_t broken) {
    const float from = GOGGLES_X + 88, to = OTHER_X - 80, wide = to - from;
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
