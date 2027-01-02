/*
 * tg_ui drawing: fonts (pre-rendered .tgf atlases), anti-aliased rounded
 * rectangles, text and console panes. Pure CPU on the BGRA canvas.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_internal.h"

/* ---- palette (the app's dark theme) ------------------------------------ */
#define C_BG_TOP     0xff101a29u
#define C_BG_BOTTOM  0xff060a10u
#define C_LINE       0x30ffffffu
#define C_TEXT       0xfff6f3ecu
#define C_MUTED      0xffb0bac9u
#define C_ACCENT     0xffefc381u
#define C_ACCENT_INK 0xff131720u
#define C_OFF        0xff435065u
#define C_DANGER     0xffff6b6bu
#define C_FAIL       0xffe5534bu   /* the pill of a note that reports a failure */

/* ---- fonts ------------------------------------------------------------- */

static const char *const FONT_FILES[TG_FONT_COUNT] = { "body.tgf", "strong.tgf", "small.tgf", "title.tgf", "mono.tgf" };

static int load_font(ui_font *f, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    rewind(fp);
    if (n < 16 || n > (4 << 20)) { fclose(fp); return -1; }
    uint8_t *b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, fp) != (size_t)n) { fclose(fp); free(b); return -1; }
    fclose(fp);
    if (ui_font_init(f, b, (size_t)n)) { free(b); return -1; }
    f->blob = b;
    return 0;
}

int ui_font_init(ui_font *f, const uint8_t *b, size_t n) {
    if (n < 16 || memcmp(b, "TGF1", 4)) return -1;
    unsigned count = b[10] | b[11] << 8;
    if (count > (n - 16) / 20) return -1;
    f->size = n - 16 - count * 20;
    f->line_h = b[6] | b[7] << 8;
    f->count = count;
    f->table = b + 16;
    f->data = f->table + count * 20;
    return 0;
}

int ui_fonts_load(tg_ui *ui, const char *dir) {
    for (int i = 0; i < TG_FONT_COUNT; i++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", dir, FONT_FILES[i]);
        if (load_font(&ui->font[i], p) < 0) { ui_log(ui, 'E', "font %s missing or invalid", p); return -1; }
    }
    return 0;
}

void ui_fonts_free(tg_ui *ui) {
    for (int i = 0; i < TG_FONT_COUNT; i++) { free(ui->font[i].blob); ui->font[i].blob = NULL; }
}

typedef struct { uint16_t w, h; int16_t xo, yo; uint16_t adv; uint32_t off; } glyph_t;

static int glyph(const ui_font *f, uint32_t cp, glyph_t *g) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < f->count; i++) {
            const uint8_t *e = f->table + (size_t)i * 20;
            uint32_t c = e[0] | e[1] << 8 | e[2] << 16 | (uint32_t)e[3] << 24;
            if (c != cp) continue;
            g->w = (uint16_t)(e[4] | e[5] << 8);
            g->h = (uint16_t)(e[6] | e[7] << 8);
            g->xo = (int16_t)(e[8] | e[9] << 8);
            g->yo = (int16_t)(e[10] | e[11] << 8);
            g->adv = (uint16_t)(e[12] | e[13] << 8);
            g->off = e[16] | e[17] << 8 | e[18] << 16 | (uint32_t)e[19] << 24;
            if (g->off > f->size || (size_t)g->w * g->h > f->size - g->off) return -1;
            return 0;
        }
        cp = '?';
    }
    return -1;
}

/* next code point of a UTF-8 string (invalid bytes count as '?') */
static uint32_t utf8_next(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (c >= 0x80 && !more) { *s = (const char *)p; return '?'; }
    if (more) c &= 0x3f >> more;
    while (more--) {
        if ((*p & 0xc0) != 0x80) { *s = (const char *)p; return '?'; }
        c = c << 6 | (*p++ & 0x3f);
    }
    *s = (const char *)p;
    return c;
}

/* ---- pixels ------------------------------------------------------------ */

/* Straight-alpha source. Only the console keeps a premultiplied canvas: its
 * translucent background can then go straight to the display on every move. */
static inline void blend(const tg_ui *ui, uint32_t *d, uint32_t argb, unsigned cov) {
    unsigned a = ((argb >> 24) * cov + 127) / 255;
    if (!a) return;
    if (a == 255) { *d = argb | 0xff000000u; return; }   /* opaque source replaces the pixel */
    uint32_t s = *d;
    unsigned da = s >> 24;
    if (da == 255 || ui->console) {
        unsigned ia = 255 - a;
        unsigned r = (((argb >> 16) & 255) * a + ((s >> 16) & 255) * ia + 127) / 255;
        unsigned g = (((argb >> 8) & 255) * a + ((s >> 8) & 255) * ia + 127) / 255;
        unsigned b = ((argb & 255) * a + (s & 255) * ia + 127) / 255;
        *d = (a + (da * ia + 127) / 255) << 24 | r << 16 | g << 8 | b;
        return;
    }
    unsigned dw = da * (255 - a) / 255;    /* what is left of the destination */
    unsigned oa = a + dw;
    unsigned r = (((argb >> 16) & 255) * a + ((s >> 16) & 255) * dw + oa / 2) / oa;
    unsigned g = (((argb >> 8) & 255) * a + ((s >> 8) & 255) * dw + oa / 2) / oa;
    unsigned b = ((argb & 255) * a + (s & 255) * dw + oa / 2) / oa;
    *d = oa << 24 | r << 16 | g << 8 | b;
}

void tg_ui_gradient(tg_ui *ui, uint32_t top, uint32_t bottom) {
    for (int y = 0; y < TG_UI_H; y++) {
        unsigned t = (unsigned)y * 255 / (TG_UI_H - 1);
        uint32_t c = 0xff000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            unsigned a = (top >> sh) & 255, b = (bottom >> sh) & 255;
            c |= ((a * (255 - t) + b * t) / 255) << sh;
        }
        uint32_t *row = ui->px + (size_t)y * TG_UI_W;
        for (int x = 0; x < TG_UI_W; x++) row[x] = c;
    }
}

/* coverage of pixel (px,py) by a rounded rect, 0..255 (only called near corners) */
static unsigned corner_cov(int px, int py, int x, int y, int w, int h, int r) {
    float cx = px + 0.5f, cy = py + 0.5f, ox, oy;
    if (cx < x + r) ox = x + r - cx; else if (cx > x + w - r) ox = cx - (x + w - r); else ox = 0;
    if (cy < y + r) oy = y + r - cy; else if (cy > y + h - r) oy = cy - (y + h - r); else oy = 0;
    if (ox <= 0 || oy <= 0) return 255;
    float c = (float)r + 0.5f - sqrtf(ox * ox + oy * oy);
    return c <= 0 ? 0 : c >= 1 ? 255 : (unsigned)(c * 255);
}

void tg_ui_rect(tg_ui *ui, int x, int y, int w, int h, int r, uint32_t argb) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > TG_UI_W ? TG_UI_W : x + w, y1 = y + h > TG_UI_H ? TG_UI_H : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = ui->px + (size_t)py * TG_UI_W;
        int corner_row = py < y + r || py >= y + h - r;
        int lo = corner_row && x0 < x + r ? x + r : x0;
        int hi = corner_row && x1 > x + w - r ? x + w - r : x1;
        /* Keep the solid span vectorizable. Only the two corners need coverage. */
        for (int px = x0; px < lo && px < x1; px++)
            blend(ui, &row[px], argb, corner_cov(px, py, x, y, w, h, r));
        if ((argb >> 24) == 255) {
            for (int px = lo; px < hi; px++) row[px] = argb;
        } else {
            for (int px = lo; px < hi; px++) blend(ui, &row[px], argb, 255);
        }
        for (int px = hi > x0 ? hi : x0; px < x1; px++)
            blend(ui, &row[px], argb, corner_cov(px, py, x, y, w, h, r));
    }
}

void tg_ui_outline(tg_ui *ui, int x, int y, int w, int h, int r, int t, uint32_t argb) {
    /* ring = outer rounded rect minus inner one, done per pixel near the edge */
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > TG_UI_W ? TG_UI_W : x + w, y1 = y + h > TG_UI_H ? TG_UI_H : y + h;
    int ir = r > t ? r - t : 0;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = ui->px + (size_t)py * TG_UI_W;
        if (2 * t <= w && py >= y + r && py < y + h - r && py >= y + t && py < y + h - t) {
            for (int px = x0; px < x + t && px < x1; px++) blend(ui, &row[px], argb, 255);
            for (int px = x + w - t > x0 ? x + w - t : x0; px < x1; px++) blend(ui, &row[px], argb, 255);
            continue;
        }
        for (int px = x0; px < x1; px++) {
            int inner = px >= x + t && px < x + w - t && py >= y + t && py < y + h - t;
            if (inner && px >= x + t + ir && px < x + w - t - ir) { px = x + w - t - ir - 1; continue; }
            unsigned o = corner_cov(px, py, x, y, w, h, r);
            unsigned i = inner ? corner_cov(px, py, x + t, y + t, w - 2 * t, h - 2 * t, ir) : 0;
            unsigned cov = o > i ? o - i : 0;
            if (cov) blend(ui, &row[px], argb, cov);
        }
    }
}

int tg_ui_line_height(tg_ui *ui, int font) {
    return font >= 0 && font < TG_FONT_COUNT ? ui->font[font].line_h : 0;
}

int tg_ui_text_width(tg_ui *ui, int font, const char *s) {
    if (font < 0 || font >= TG_FONT_COUNT || !s) return 0;
    int w = 0;
    glyph_t g;
    while (*s) if (glyph(&ui->font[font], utf8_next(&s), &g) == 0) w += g.adv;
    return w;
}

int tg_ui_text(tg_ui *ui, int font, int x, int y, const char *s, uint32_t argb) {
    if (font < 0 || font >= TG_FONT_COUNT || !s) return 0;
    const ui_font *f = &ui->font[font];
    int pen = x;
    glyph_t g;
    while (*s) {
        if (glyph(f, utf8_next(&s), &g) < 0) continue;
        const uint8_t *a = f->data + g.off;
        for (int gy = 0; gy < g.h; gy++) {
            int py = y + g.yo + gy;
            if (py < 0 || py >= TG_UI_H) continue;
            uint32_t *row = ui->px + (size_t)py * TG_UI_W;
            for (int gx = 0; gx < g.w; gx++) {
                int px = pen + g.xo + gx;
                if (px < 0 || px >= TG_UI_W) continue;
                unsigned cov = a[gy * g.w + gx];
                if (cov) blend(ui, &row[px], argb, cov);
            }
        }
        pen += g.adv;
    }
    return pen - x;
}

/* text cut to max_w with "…" */
static int text_fit(tg_ui *ui, int font, int x, int y, const char *s, int max_w, uint32_t argb) {
    if (!s || !*s || max_w <= 0) return 0;
    int ellipsis = tg_ui_text_width(ui, font, "…"), w = 0;
    const char *p = s, *fit = s;
    while (*p) {
        glyph_t g;
        if (glyph(&ui->font[font], utf8_next(&p), &g) == 0) w += g.adv;
        if (w > max_w) break;
        if (w <= max_w - ellipsis) fit = p;
    }
    if (w <= max_w) return tg_ui_text(ui, font, x, y, s, argb);
    if (ellipsis > max_w) return 0;
    char buf[256];
    size_t n = (size_t)(fit - s);
    if (n > sizeof buf - sizeof "…") {
        n = sizeof buf - sizeof "…";
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
    }
    memcpy(buf, s, n);
    memcpy(buf + n, "…", sizeof "…");
    return tg_ui_text(ui, font, x, y, buf, argb);
}

/* ---- screens ----------------------------------------------------------- */

/* Half of docs/images/mark.svg, mirrored about the centre of the T. */
static int wing(float x, float y) {
    x = fabsf(x);
    if (y < 10) return x <= 50 - 0.8f * y;
    if (x <= 6 && y <= 33 - 4 * x / 3) return 1;
    if (y < 15 || x > 38 - 12 * (y - 15) / 17) return 0;
    if (y <= 31 && x >= 24 - 5 * (y - 15) / 8) return 1;
    return y >= 24 && x <= 9 + 5 * (y - 24) / 7 &&
        x >= (y < 33 ? 9 - 2 * (y - 24) / 3 : 3 + 11 * (y - 33) / 16);
}

static void brand_mark(tg_ui *ui, int x, int y, int size) {
    int w = size * 3 / 2, h = w / 2;
    y += (size - h) / 2;
    for (int j = 0; j < h; j++) {
        float v = 49.0f * (j + 0.5f) / h;
        for (int i = 0; i < w; i++) {
            float u = 100.0f * (i + 0.5f) / w - 50;
            if (wing(u, v)) ui->px[(y + j) * TG_UI_W + x + i] = C_ACCENT;
        }
    }
}

#define PANEL_X 400
#define PANEL_W 1120

/* popup card: opaque (only its rounded corners let the UI show); the edge is the accent
 * at 23 % over the card, mixed in advance */
#define C_CARD       0xff0e1520u
#define C_CARD_EDGE  0xff493a2bu

void tg_ui_message(tg_ui *ui, const char *title, const char *text) {
    ui_state_message(ui, title, text);
    if (ui->popup) {
        memset(ui->px, 0, (size_t)TG_UI_W * TG_UI_H * 4);
        tg_ui_rect(ui, ui->pop_x, ui->pop_y, ui->pop_w, ui->pop_h, 40, C_CARD);
        tg_ui_outline(ui, ui->pop_x, ui->pop_y, ui->pop_w, ui->pop_h, 40, 2, C_CARD_EDGE);
    } else {
        tg_ui_gradient(ui, C_BG_TOP, C_BG_BOTTOM);
    }
    int bx = ui->console ? ui->pop_x + 40 : PANEL_X, by = 150;
    int width = ui->console ? ui->pop_w - 80 : PANEL_W;
    brand_mark(ui, bx, by + 4, 56);
    text_fit(ui, TG_FONT_TITLE, bx + 114, by - 2, title, width - 114, C_TEXT);
    if (text) text_fit(ui, ui->console ? TG_FONT_SMALL : TG_FONT_BODY, bx, by + 110, text, width, C_MUTED);
}

/* A switch with its state in words: on the goggles' small, dim picture the knob's side alone is
 * easy to misread, so "ON" (accent) or "OFF" (muted) stands left of it and the off track gets an
 * edge. Returns the width used, ending at x_end. */
#define SWITCH_W 92
#define SWITCH_H 48
static int toggle(tg_ui *ui, int x_end, int y, int on) {
    int x = x_end - SWITCH_W;
    if (on) {
        tg_ui_rect(ui, x, y, SWITCH_W, SWITCH_H, SWITCH_H / 2, C_ACCENT);
        tg_ui_rect(ui, x + 48, y + 4, 40, 40, 20, C_ACCENT_INK);
    } else {
        tg_ui_rect(ui, x, y, SWITCH_W, SWITCH_H, SWITCH_H / 2, C_OFF);
        tg_ui_outline(ui, x, y, SWITCH_W, SWITCH_H, SWITCH_H / 2, 3, C_MUTED);
        tg_ui_rect(ui, x + 6, y + 6, 36, 36, 18, C_MUTED);
    }
    /* the words right-aligned on the wider one, so every row's switch and word line up */
    int ww = tg_ui_text_width(ui, TG_FONT_STRONG, "OFF");
    const char *w = on ? "ON" : "OFF";
    int lh = tg_ui_line_height(ui, TG_FONT_STRONG);
    tg_ui_text(ui, TG_FONT_STRONG, x - 20 - tg_ui_text_width(ui, TG_FONT_STRONG, w), y + (SWITCH_H - lh) / 2 + 2, w,
               on ? C_ACCENT : C_MUTED);
    return SWITCH_W + 20 + ww;
}

static int selectable(const tg_ui_item *it) {
    return it->kind != TG_ITEM_HEADER && it->kind != TG_ITEM_HERO && it->kind != TG_ITEM_LIVE &&
           it->kind != TG_ITEM_ROW && it->kind != TG_ITEM_NOTE;
}

/* the next selectable row in dir, wrapping around at the ends */
int tg_ui_move(const tg_ui_item *items, int n, int sel, int dir) {
    if (n <= 0) return -1;
    if (sel < 0) sel = 0;
    if (sel >= n) sel = n - 1;
    if (dir) {
        int step = dir > 0 ? 1 : -1;
        for (int k = 1; k <= n; k++) {
            int i = (sel + k * step + n) % n;
            if (selectable(&items[i])) return i;
        }
        return -1;
    }
    for (int i = sel; i < n; i++) if (selectable(&items[i])) return i;
    for (int i = sel - 1; i >= 0; i--) if (selectable(&items[i])) return i;
    return -1;
}

static void dot(tg_ui *ui, int x, int y, uint32_t c) { tg_ui_rect(ui, x, y, 20, 20, 10, c); }

/* ---- the two-pane screen ----------------------------------------------- */

#define PAD 26
#define RAIL_W 300
#define PANE_GAP 24
#define TAB_H 100
#define TAB_GAP 10
#define P_ROW 96
#define P_ROW_GAP 10
#define P_HERO 152
#define P_HERO_GAP 12
#define P_HEAD 40
#define P_HEAD_GAP 6
#define P_LIVE 48
#define P_LIVE_GAP 6
#define P_SLIM 36
#define P_SLIM_GAP 2
#define P_ALERT 38
#define P_ALERT_GAP 3
#define P_NOTE 30
#define P_STRIP 52
#define P_STRIP_GAP 14
#define P_BAR 84

#define C_SHEET       0xd0091426u
#define C_SHEET_EDGE  0xff40516au
#define C_HIGHLIGHT   0xffffc45eu
#define C_SELECTED    0xff132944u
#define C_RAIL        0xff090e16u
#define C_RAIL_ROW    0xff142030u
#define C_PANE_TILE   0xff162231u
#define C_PANE_SEL    0xff263448u
#define C_PANE_CHIP   0xff243043u
#define C_ACCENT_DEEP 0xff473724u
#define C_SCRIM       0xc0000000u

typedef struct { int x, y, w, h; } pb;

static pb cbox(tg_ui *ui) {
    return ui->popup || ui->console ? (pb){ ui->pop_x, ui->pop_y, ui->pop_w, ui->pop_h } : (pb){ 0, 0, TG_UI_W, TG_UI_H };
}

static void tg_icon(tg_ui *ui, int kind, int x, int y, int size, int level, uint32_t color) {
    for (int dy = 0; dy < size; dy++) {
        if (y + dy < 0 || y + dy >= TG_UI_H) continue;
        uint32_t *row = ui->px + (size_t)(y + dy) * TG_UI_W;
        for (int dx = 0; dx < size; dx++) {
            if (x + dx < 0 || x + dx >= TG_UI_W) continue;
            blend(ui, &row[x + dx], color, icon_coverage(kind, level, dx, dy, size));
        }
    }
}

static int chip_width(tg_ui *ui, const char *text, int limit) {
    int w = tg_ui_text_width(ui, TG_FONT_SMALL, text) + 22;
    return w < limit ? w : limit;
}

static void chip(tg_ui *ui, int x, int y, int w, const char *text, uint32_t fg, uint32_t bg) {
    tg_ui_rect(ui, x, y, w, 34, 17, bg);
    text_fit(ui, TG_FONT_SMALL, x + 11, y + 3, text, w - 22, fg);
}

static void draw_tab(tg_ui *ui, const tg_ui_tab *t, pb r, int active, int rail_focus, int dim) {
    uint32_t bg, fg;
    if (dim && active) { bg = 0xff30291fu; fg = 0xffceab79u; }
    else if (dim) { bg = C_RAIL_ROW; fg = 0xff8091a7u; }
    else if (active && rail_focus) { bg = C_ACCENT; fg = C_ACCENT_INK; }
    else if (active) { bg = C_ACCENT_DEEP; fg = C_ACCENT; }
    else { bg = C_RAIL_ROW; fg = C_MUTED; }
    tg_ui_rect(ui, r.x, r.y, r.w, r.h, 20, bg);
    if (active && rail_focus && !dim) tg_ui_outline(ui, r.x - 2, r.y - 2, r.w + 4, r.h + 4, 22, 2, C_ACCENT);
    else if (!active) tg_ui_outline(ui, r.x, r.y, r.w, r.h, 20, 1, 0x14ffffff);
    tg_icon(ui, t->icon, r.x + 14, r.y + (r.h - 34) / 2, 34, 4, fg);
    int vw = t->value ? tg_ui_text_width(ui, TG_FONT_SMALL, t->value) : 0;
    int max = r.w - 62 - 16 - (vw ? vw + 12 : 0) - (t->dot ? 24 : 0);
    text_fit(ui, TG_FONT_STRONG, r.x + 62, r.y + (r.h - 48) / 2 + 2, t->label, max, fg);
    if (t->value) {
        int vy = r.y + (r.h - 37) / 2;
        if (t->dot) dot(ui, r.x + r.w - 14 - vw - 24, vy + 10, t->dot);
        tg_ui_text(ui, TG_FONT_SMALL, r.x + r.w - 14 - vw, vy, t->value, active && !dim ? fg : C_MUTED);
    } else if (t->dot) {
        dot(ui, r.x + r.w - 30, r.y + (r.h - 20) / 2, t->dot);
    }
}

static void draw_live(tg_ui *ui, const tg_ui_screen *s, pb r) {
    int n = s->nlive > 2 ? 2 : s->nlive;
    if (n <= 0) return;
    int y = r.y + r.h - 22 - n * 42 - 26;
    tg_ui_rect(ui, r.x + 22, y - 26, r.w - 44, 1, 0, C_LINE);
    tg_ui_text(ui, TG_FONT_SMALL, r.x + 22, y - 60, "LIVE", C_ACCENT);
    for (int i = 0; i < n; i++) {
        const tg_ui_line *l = &s->live[i];
        int ly = y + i * 42;
        if (l->dot) dot(ui, r.x + 24, ly + 11, l->dot);
        int vw = tg_ui_text_width(ui, TG_FONT_SMALL, l->value);
        if (vw > r.w / 2) vw = r.w / 2;
        int rx = r.x + r.w - 20;
        text_fit(ui, TG_FONT_SMALL, r.x + 52, ly, l->label, rx - vw - 12 - (r.x + 52), C_MUTED);
        text_fit(ui, TG_FONT_SMALL, rx - vw, ly, l->value, vw, C_TEXT);
    }
}

/* Replace translucent pixels, never composite the sheet over its previous frame. */
static void sheet_fill(tg_ui *ui, pb r, int radius) {
    uint32_t fill = 0;
    blend(ui, &fill, C_SHEET, 255);
    for (int y = 0; y < r.h; y++) {
        uint32_t *row = ui->px + (size_t)(r.y + y) * TG_UI_W + r.x;
        int edge = y < radius || y >= r.h - radius ? radius : 0;
        for (int x = 0; x < edge; x++) {
            row[x] = 0;
            blend(ui, &row[x], C_SHEET, corner_cov(x, y, 0, 0, r.w, r.h, radius));
            row[r.w - x - 1] = row[x];
        }
        for (int x = edge; x < r.w - edge; x++) row[x] = fill;
    }
    if (radius) tg_ui_outline(ui, r.x, r.y, r.w, r.h, radius, 2, C_SHEET_EDGE);
}

static void console_rail(tg_ui *ui, const tg_ui_screen *s, pb r) {
    sheet_fill(ui, r, 12);
    int cx = r.x + r.w / 2;
    brand_mark(ui, r.x + 22, r.y + 26, 34);
    tg_ui_text(ui, TG_FONT_SMALL, r.x + 83, r.y + 24, "TWGlass", C_TEXT);
    for (int i = 0; i < s->ntabs; i++) {
        const tg_ui_tab *t = &s->tabs[i];
        int cy = r.y + 174 + i * 174, active = i == s->tab;
        uint32_t fg = active ? C_HIGHLIGHT : 0xffffffffu;
        if (active && !s->focus) {
            tg_ui_rect(ui, r.x, cy - 76, r.w, 152, 12, C_SELECTED);
            tg_ui_outline(ui, r.x, cy - 76, r.w, 152, 12, 4, fg);
        } else if (active) tg_ui_rect(ui, r.x + 2, cy - 87, r.w - 4, 174, 0, 0xff0c1c32u);
        tg_icon(ui, t->icon, cx - 26, cy - 48, 52, 4, fg);
        if (t->dot) tg_ui_rect(ui, cx + 29, cy - 47, 14, 14, 7, t->dot);
        int w = tg_ui_text_width(ui, TG_FONT_SMALL, t->label);
        tg_ui_text(ui, TG_FONT_SMALL, cx - w / 2, cy + 12, t->label, fg);
    }
    for (int i = 0; i < s->nlive && i < 2; i++) {
        const tg_ui_line *l = &s->live[i];
        int y = r.y + r.h - (s->nlive > 1 ? 100 : 80) + 40 * i;
        int vw = tg_ui_text_width(ui, TG_FONT_SMALL, l->value);
        if (vw > 104) vw = 104;
        int compact = tg_ui_text_width(ui, TG_FONT_SMALL, l->label) + vw + 48 > r.w;
        int pad = compact ? 10 : 30;
        if (!compact) tg_ui_rect(ui, r.x + 12, y + 12, 12, 12, 6, l->dot);
        text_fit(ui, TG_FONT_SMALL, r.x + pad, y, l->label, r.w - pad - 16 - vw, C_MUTED);
        text_fit(ui, TG_FONT_SMALL, r.x + r.w - 10 - vw, y, l->value, vw, compact && l->dot ? l->dot : C_TEXT);
    }
}

static void console_head(tg_ui *ui, const tg_ui_head *head, pb r) {
    sheet_fill(ui, r, 12);
    int left = r.x + 24, right = r.x + r.w - 24;
    if (head->note && *head->note) {
        int w = chip_width(ui, head->note, r.w - 120);
        chip(ui, right - w, r.y + 23, w, head->note, C_SELECTED, head->note_failed ? C_FAIL : C_HIGHLIGHT);
        right -= w + 24;
    } else if (head->status && *head->status) {
        int w = tg_ui_text_width(ui, TG_FONT_SMALL, head->status);
        if (w > r.w - 200) w = r.w - 200;
        text_fit(ui, TG_FONT_SMALL, right - w, r.y + 22, head->status, w, C_MUTED);
        right -= w + 24;
    }
    int x = r.x + (r.w - tg_ui_text_width(ui, TG_FONT_STRONG, head->title)) / 2;
    if (x < left || right < r.x + r.w - 24) x = left;
    text_fit(ui, TG_FONT_STRONG, x, r.y + 16, head->title, right - x, C_TEXT);
}

static void draw_head(tg_ui *ui, const tg_ui_screen *s, pb c, int px, int pw) {
    int y = c.y + PAD, tend = px + pw;
    if (s->head.note && *s->head.note) {
        int nw = tg_ui_text_width(ui, TG_FONT_STRONG, s->head.note) + 44, nh = 60;
        int nx = tend - nw, ny = y + 34 + (74 - nh) / 2;
        tg_ui_rect(ui, nx, ny, nw, nh, nh / 2, s->head.note_failed ? C_FAIL : C_ACCENT);
        tg_ui_text(ui, TG_FONT_STRONG, nx + 22, ny + (nh - 48) / 2 + 2, s->head.note, C_ACCENT_INK);
        tend = nx - 22;
    }
    if (s->head.status && *s->head.status) {
        int sw = tg_ui_text_width(ui, TG_FONT_SMALL, s->head.status);
        if (sw > pw / 2) sw = pw / 2;
        text_fit(ui, TG_FONT_SMALL, tend - sw, y + 54, s->head.status, sw, C_MUTED);
        tend -= sw + 22;
    }
    text_fit(ui, TG_FONT_TITLE, px, y + 34, s->head.title, tend - px, C_TEXT);
    tg_ui_rect(ui, px, y + 115, pw, 1, 0, C_LINE);
}

static void row_shell(tg_ui *ui, pb r, int focused, int danger) {
    if (ui->console) {
        if (focused) {
            tg_ui_rect(ui, r.x, r.y, r.w, r.h, 12, C_SELECTED);
            tg_ui_outline(ui, r.x, r.y, r.w, r.h, 12, 4, danger ? C_DANGER : C_HIGHLIGHT);
        }
        return;
    }
    tg_ui_rect(ui, r.x, r.y, r.w, r.h, 18, focused ? C_PANE_SEL : C_PANE_TILE);
    if (focused) {
        uint32_t e = danger ? C_DANGER : C_ACCENT;
        tg_ui_outline(ui, r.x, r.y, r.w, r.h, 18, 2, e);
        tg_ui_rect(ui, r.x + 2, r.y + (r.h - 40) / 2, 5, 40, 3, e);
    } else if (danger) {
        tg_ui_outline(ui, r.x, r.y, r.w, r.h, 18, 1, 0x55ff6b6b);
    }
}

static void draw_hero(tg_ui *ui, const tg_ui_item *it, pb r) {
    tg_ui_rect(ui, r.x, r.y, r.w, r.h, 20, C_PANE_TILE);
    tg_ui_outline(ui, r.x, r.y, r.w, r.h, 20, 1, 0x18ffffff);
    int lx = r.x + 22, rx = r.x + r.w - 20;
    tg_icon(ui, it->icon, lx, r.y + 7, 28, it->level, it->dot);
    lx += 40;
    if (it->tag) {
        int w = chip_width(ui, it->tag, r.w / 3);
        chip(ui, rx - w, r.y + 6, w, it->tag, C_ACCENT, C_ACCENT_DEEP);
        rx -= w + 10;
    }
    text_fit(ui, TG_FONT_SMALL, lx, r.y + 3, it->label, rx - lx, C_MUTED);
    text_fit(ui, TG_FONT_TITLE, r.x + 22, r.y + 34, it->value ? it->value : "", r.w - 44, C_TEXT);
    if (it->detail) text_fit(ui, TG_FONT_SMALL, r.x + 22, r.y + r.h - 42, it->detail, r.w - 44, C_MUTED);
}

static void draw_reading(tg_ui *ui, const tg_ui_item *it, pb r) {
    int slim = it->kind == TG_ITEM_ROW, size = slim ? 24 : 30;
    if (!slim) row_shell(ui, r, 0, 0);
    int lx = r.x + 22, rx = r.x + r.w - 20;
    tg_icon(ui, it->icon, lx, r.y + (r.h - size) / 2, size, it->level, it->dot);
    lx += size + 12;
    if (it->tag) {
        int tw = chip_width(ui, it->tag, r.w / 3);
        chip(ui, rx - tw, r.y + (r.h - 34) / 2, tw, it->tag, C_ACCENT, C_ACCENT_DEEP);
        rx -= tw + 14;
    }
    int vw = tg_ui_text_width(ui, TG_FONT_SMALL, it->value);
    int max = slim ? (rx - lx) / 2 : rx - lx - 220;
    if (vw > max) vw = max;
    text_fit(ui, TG_FONT_SMALL, rx - vw, r.y + (r.h - 37) / 2 + 2, it->value, vw, C_MUTED);
    int font = slim ? TG_FONT_SMALL : TG_FONT_BODY;
    text_fit(ui, font, lx, r.y + (r.h - tg_ui_line_height(ui, font)) / 2 + 2, it->label, rx - vw - 16 - lx, C_TEXT);
}

static void draw_alert(tg_ui *ui, const tg_ui_item *it, pb r, int focused) {
    uint32_t lc = C_DANGER;
    if (focused) {
        tg_ui_rect(ui, r.x, r.y, r.w, r.h, 12, C_PANE_SEL);
        tg_ui_rect(ui, r.x + 2, r.y + 3, 4, r.h - 6, 2, lc);
    }
    int bw = chip_width(ui, "ERR", r.w);
    chip(ui, r.x + 12, r.y + (r.h - 34) / 2, bw, "ERR", lc, C_PANE_CHIP);
    int cx = tg_ui_text_width(ui, TG_FONT_TITLE, "›"), tx = r.x + r.w - 12 - cx;
    tg_ui_text(ui, TG_FONT_TITLE, tx, r.y + (r.h - 74) / 2, "›", focused ? C_ACCENT : C_MUTED);
    int tw = it->value ? tg_ui_text_width(ui, TG_FONT_SMALL, it->value) : 0;
    if (it->value) tg_ui_text(ui, TG_FONT_SMALL, tx - 14 - tw, r.y + (r.h - 37) / 2 + 1, it->value, 0xffa1adbfu);
    int lx = r.x + 12 + bw + 12;
    text_fit(ui, TG_FONT_SMALL, lx, r.y + (r.h - 37) / 2 + 1, it->label, tx - tw - 28 - lx, 0xffffb4b4u);
}

static void draw_log(tg_ui *ui, const tg_ui_item *it, pb r, int focused) {
    int lvl = it->level;
    uint32_t lc = lvl == 2 ? C_DANGER : lvl == 1 ? TG_UI_DOT_AMBER : 0xff4f6366u;
    uint32_t tc = lvl == 2 ? 0xffffb4b4u : lvl == 1 ? 0xffffd98au : 0xffc9d4d5u;
    if (lvl) tg_ui_rect(ui, r.x, r.y + 1, r.w, r.h - 2, 8, lvl == 2 ? 0x30e5484du : 0x22ffb020u);
    if (focused) tg_ui_outline(ui, r.x, r.y + 1, r.w, r.h - 2, 8, 2, C_ACCENT);
    int mh = tg_ui_line_height(ui, TG_FONT_MONO), ty = r.y + (r.h - mh) / 2 + 1;
    const char *tag = lvl == 2 ? "ERR" : lvl == 1 ? "WRN" : "INF";
    int bw = tg_ui_text_width(ui, TG_FONT_MONO, tag) + 16;
    tg_ui_rect(ui, r.x + 10, r.y + 6, bw, r.h - 12, 6, lc);
    tg_ui_text(ui, TG_FONT_MONO, r.x + 18, ty, tag, lvl ? C_ACCENT_INK : C_TEXT);
    int tx = r.x + 10 + bw + 14;
    if (it->value && *it->value) {
        tg_ui_text(ui, TG_FONT_MONO, tx, ty, it->value, 0xffa1adbfu);
        tx += tg_ui_text_width(ui, TG_FONT_MONO, it->value) + 16;
    }
    text_fit(ui, TG_FONT_MONO, tx, ty, it->label, r.x + r.w - 14 - tx, tc);
}

static void console_row(tg_ui *ui, const tg_ui_item *it, pb r, int focused) {
    int cy = r.y + r.h / 2, lx = r.x + 26, rx = r.x + r.w - 26;
    int lh = tg_ui_line_height(ui, TG_FONT_SMALL);
    uint32_t fg = it->danger ? C_DANGER : focused ? C_HIGHLIGHT : 0xffffffffu;
    if (it->kind == TG_ITEM_SUBMENU && !ui->pane_page) {
        tg_ui_text(ui, TG_FONT_STRONG, lx, cy - 25, "‹", focused ? fg : C_MUTED);
        lx += 32;
    } else if (it->icon) {
        tg_icon(ui, it->icon, lx, cy - 14, 28, it->level, fg);
        lx += 40;
    }
    if (it->dot) { dot(ui, lx, cy - 10, it->dot); lx += 32; }
    if (it->kind == TG_ITEM_TOGGLE) {
        int on = it->value && *it->value == '1';
        tg_ui_rect(ui, rx - 72, cy - 20, 72, 40, 20, on ? 0xff13ceb2u : 0xff40516au);
        tg_ui_rect(ui, rx - (on ? 36 : 68), cy - 16, 32, 32, 16, 0xffffffffu);
        rx -= 90;
    } else if (it->value && *it->value) {
        int adjust = it->kind == TG_ITEM_PICKER || it->kind == TG_ITEM_CHOICE || it->kind == TG_ITEM_SLIDER;
        if (adjust) {
            for (int i = 0; i < 7; i++) {
                tg_ui_rect(ui, rx - 7 - i, cy - 10 + i, i * 2 + 1, 1, 0, C_MUTED);
                tg_ui_rect(ui, rx - 7 - i, cy + 10 - i, i * 2 + 1, 1, 0, C_MUTED);
            }
            rx -= 28;
        }
        int w = tg_ui_text_width(ui, TG_FONT_SMALL, it->value);
        if (w > r.w / 2) w = r.w / 2;
        text_fit(ui, TG_FONT_SMALL, rx - w, cy - lh / 2, it->value, w, adjust ? C_TEXT : C_MUTED);
        rx -= w + 18;
    }
    int y = cy - lh / 2 - (it->detail ? 18 : 0);
    if (it->tag) {
        int w = chip_width(ui, it->tag, r.w / 3);
        chip(ui, rx - w, y, w, it->tag, C_HIGHLIGHT, 0xff253347u);
        rx -= w + 12;
    }
    int font = tg_ui_text_width(ui, TG_FONT_STRONG, it->label) <= rx - lx ? TG_FONT_STRONG : TG_FONT_SMALL;
    text_fit(ui, font, lx, y + (lh - tg_ui_line_height(ui, font)) / 2, it->label, rx - lx, fg);
    if (it->detail) text_fit(ui, TG_FONT_SMALL, lx, y + 38, it->detail, rx - lx, 0xffc7d3e4u);
}

static void pane_row(tg_ui *ui, const tg_ui_item *it, pb r, int focused) {
    if (ui->console && (it->kind == TG_ITEM_HEADER || it->kind == TG_ITEM_NOTE)) { r.x += 24; r.w -= 48; }
    if (it->kind == TG_ITEM_HEADER) {
        int sh = tg_ui_line_height(ui, TG_FONT_SMALL), w = text_fit(ui, TG_FONT_SMALL, r.x, r.y + 2, it->label, r.w, C_ACCENT);
        tg_ui_rect(ui, r.x + w + 18, r.y + 2 + sh / 2, r.w - w - 18, 1, 0, C_LINE);
        return;
    }
    if (it->kind == TG_ITEM_NOTE) {
        text_fit(ui, TG_FONT_SMALL, r.x, r.y + (r.h - 37) / 2 + 1, it->label, r.w, C_MUTED);
        return;
    }
    if (it->kind == TG_ITEM_LIVE || it->kind == TG_ITEM_ROW) { draw_reading(ui, it, r); return; }
    if (it->kind == TG_ITEM_ALERT) { draw_alert(ui, it, r, focused); return; }
    if (it->kind == TG_ITEM_LOG) { draw_log(ui, it, r, focused); return; }
    int lh = tg_ui_line_height(ui, TG_FONT_STRONG);
    int rx = r.x + r.w - 24;
    row_shell(ui, r, focused, it->danger);
    if (ui->console) { console_row(ui, it, r, focused); return; }
    int lx = r.x + 26, vw = 0;
    if (it->icon) {
        tg_icon(ui, it->icon, lx, r.y + (r.h - 28) / 2, 28, it->level, it->danger ? C_DANGER : C_MUTED);
        lx += 40;
    }
    switch (it->kind) {
    case TG_ITEM_TOGGLE:
        vw = toggle(ui, rx, r.y + (r.h - SWITCH_H) / 2, it->value && *it->value == '1');
        break;
    case TG_ITEM_CHOICE: {
        int aw = tg_ui_text_width(ui, TG_FONT_STRONG, "‹");
        int cw = (it->value ? tg_ui_text_width(ui, TG_FONT_STRONG, it->value) : 0) + 44;
        if (cw > r.w / 2 - 2 * aw - 32) cw = r.w / 2 - 2 * aw - 32;
        int ch = lh + 12, cy = r.y + (r.h - ch) / 2, vy = r.y + (r.h - lh) / 2 + 2;
        vw = aw + 16 + cw + 16 + aw;
        tg_ui_text(ui, TG_FONT_STRONG, rx - vw, vy, "‹", focused ? C_ACCENT : C_MUTED);
        tg_ui_rect(ui, rx - aw - 16 - cw, cy, cw, ch, ch / 2, C_PANE_CHIP);
        text_fit(ui, TG_FONT_STRONG, rx - aw - 16 - cw + 22, vy, it->value ? it->value : "", cw - 44, focused ? C_ACCENT : C_TEXT);
        tg_ui_text(ui, TG_FONT_STRONG, rx - aw, vy, "›", focused ? C_ACCENT : C_MUTED);
        break;
    }
    case TG_ITEM_PICKER: {
        int tw = it->value ? tg_ui_text_width(ui, TG_FONT_STRONG, it->value) : 0;
        int cw = tw + 70, ch = lh + 14, max = r.w / 2;
        if (cw > max) { tw -= cw - max; cw = max; }
        int cx = rx - cw, cy = r.y + (r.h - ch) / 2, vy = r.y + (r.h - lh) / 2 + 2;
        tg_ui_rect(ui, cx, cy, cw, ch, 14, C_PANE_CHIP);
        tg_ui_outline(ui, cx, cy, cw, ch, 14, 2, focused ? C_ACCENT : C_MUTED);
        text_fit(ui, TG_FONT_STRONG, cx + 22, vy, it->value ? it->value : "", tw, focused ? C_ACCENT : C_TEXT);
        int tx = cx + cw - 24 - 18, ty = cy + ch / 2 - 4;
        for (int k = 0; k < 9; k++) tg_ui_rect(ui, tx + k, ty + k, 18 - 2 * k, 1, 0, focused ? C_ACCENT : C_MUTED);
        vw = cw;
        break;
    }
    case TG_ITEM_SLIDER: {
        int bw = 280, sbh = 12, bx = rx - bw, by = r.y + (r.h - sbh) / 2;
        int64_t span = (int64_t)it->max - it->min;
        int p = it->pos < it->min ? it->min : it->pos > it->max ? it->max : it->pos;
        int fill = span > 0 ? (int)(((int64_t)p - it->min) * bw / span) : 0;
        tg_ui_rect(ui, bx, by, bw, sbh, sbh / 2, C_OFF);
        if (fill > 0) tg_ui_rect(ui, bx, by, fill, sbh, sbh / 2, C_ACCENT);
        tg_ui_rect(ui, bx + fill - 16, by + sbh / 2 - 16, 32, 32, 16, focused ? C_ACCENT : 0xffc9d4d5u);
        const char *v = it->value ? it->value : "";
        int tw = tg_ui_text_width(ui, TG_FONT_BODY, v), max = (r.w - bw - 80) / 2;
        if (tw > max) tw = max;
        text_fit(ui, TG_FONT_BODY, bx - 32 - tw, r.y + (r.h - 48) / 2 + 2, v, tw, focused ? C_ACCENT : C_TEXT);
        vw = bw + 32 + tw + 16;
        break;
    }
    case TG_ITEM_SUBMENU: {
        int tl = tg_ui_line_height(ui, TG_FONT_TITLE), cw = tg_ui_text_width(ui, TG_FONT_TITLE, "›");
        tg_ui_text(ui, TG_FONT_TITLE, rx - cw, r.y + (r.h - tl) / 2, "›", focused ? C_ACCENT : C_MUTED);
        vw = cw;
        if (it->value && *it->value) {
            int tw = tg_ui_text_width(ui, TG_FONT_BODY, it->value), max = r.w / 2 - cw;
            if (tw > max) tw = max;
            text_fit(ui, TG_FONT_BODY, rx - cw - 20 - tw, r.y + (r.h - 48) / 2 + 2, it->value, tw, C_MUTED);
            vw += 20 + tw;
        }
        break;
    }
    case TG_ITEM_ACTION: {
        int cw = tg_ui_text_width(ui, TG_FONT_STRONG, "OK");
        tg_ui_text(ui, TG_FONT_STRONG, rx - cw, r.y + (r.h - lh) / 2 + 2, "OK", focused ? C_ACCENT : C_MUTED);
        vw = cw;
        break;
    }
    default: break;
    }
    int ty = it->detail ? r.y + 8 : r.y + (r.h - lh) / 2 + 2;
    if (it->dot) { dot(ui, lx, ty + (lh - 20) / 2, it->dot); lx += 32; }
    int maxw = rx - vw - 24 - lx;
    int tagw = it->tag ? tg_ui_text_width(ui, TG_FONT_SMALL, it->tag) + 34 : 0;
    int lw = text_fit(ui, focused ? TG_FONT_STRONG : TG_FONT_BODY, lx, ty, it->label, maxw - tagw,
                      it->danger ? C_DANGER : C_TEXT);
    if (it->tag) chip(ui, lx + lw + 14, ty + (lh - 34) / 2, tagw - 12, it->tag, C_MUTED, C_PANE_CHIP);
    if (it->detail) text_fit(ui, TG_FONT_SMALL, lx, ty + 46, it->detail, maxw, C_MUTED);
}

static void draw_bar(tg_ui *ui, const tg_ui_item *it, pb r, int focused) {
    int n = it->value ? atoi(it->value) : 0, dirty = n > 0;
    uint32_t bg = !dirty ? C_PANE_TILE : focused ? C_ACCENT : C_ACCENT_DEEP;
    uint32_t fg = !dirty ? C_MUTED : focused ? C_ACCENT_INK : C_ACCENT;
    int lh = tg_ui_line_height(ui, TG_FONT_STRONG);
    tg_ui_rect(ui, r.x, r.y, r.w, r.h, 20, bg);
    tg_ui_outline(ui, r.x, r.y, r.w, r.h, 20, 2, dirty ? C_ACCENT : C_LINE);
    if (focused) {
        tg_ui_outline(ui, r.x - 3, r.y - 3, r.w + 6, r.h + 6, 23, 3, C_ACCENT);
    }
    dot(ui, r.x + 26, r.y + (r.h - 20) / 2, dirty ? (focused ? C_ACCENT_INK : C_ACCENT) : C_MUTED);
    int lw = tg_ui_text(ui, TG_FONT_STRONG, r.x + 56, r.y + (r.h - lh) / 2 + 2, it->label, fg);
    int vw = tg_ui_text_width(ui, TG_FONT_STRONG, it->value);
    if (it->detail) text_fit(ui, TG_FONT_SMALL, r.x + 78 + lw, r.y + (r.h - 37) / 2,
                             it->detail, r.w - 120 - lw - vw, dirty && !focused ? 0xffedc893u : fg);
    if (it->value && dirty) {
        tg_ui_text(ui, TG_FONT_STRONG, r.x + r.w - 26 - vw, r.y + (r.h - lh) / 2 + 2, it->value, fg);
    }
}

static int row_box(tg_ui *ui, int *x, int *y, int *w, int *h) {
    if (!ui->row_box_ok) return -1;
    if (x) *x = ui->row_box[0];
    if (y) *y = ui->row_box[1];
    if (w) *w = ui->row_box[2];
    if (h) *h = ui->row_box[3];
    return 0;
}

static int item_h(const tg_ui_item *it) {
    switch (it->kind) {
    case TG_ITEM_HEADER: return P_HEAD;
    case TG_ITEM_HERO: return P_HERO;
    case TG_ITEM_LIVE: return P_LIVE;
    case TG_ITEM_ROW: return P_SLIM;
    case TG_ITEM_ALERT: return P_ALERT;
    case TG_ITEM_NOTE: return P_NOTE;
    case TG_ITEM_LOG: return 46;
    case TG_ITEM_FILTER: return P_STRIP;
    default: return P_ROW;
    }
}

static int item_gap(const tg_ui_item *it) {
    switch (it->kind) {
    case TG_ITEM_FILTER: return P_STRIP_GAP;
    case TG_ITEM_LOG: return 6;
    case TG_ITEM_HEADER: return P_HEAD_GAP;
    case TG_ITEM_LIVE: return P_LIVE_GAP;
    case TG_ITEM_HERO: return P_HERO_GAP;
    case TG_ITEM_ROW: return P_SLIM_GAP;
    case TG_ITEM_ALERT: return P_ALERT_GAP;
    case TG_ITEM_NOTE: return P_SLIM_GAP;
    default: return P_ROW_GAP;
    }
}

static int strip_item(int kind) { return kind == TG_ITEM_FILTER; }

static int next_row(const tg_ui_item *items, int n, int i) {
    int kind = items[i++].kind;
    if (kind == TG_ITEM_HERO) while (i < n && items[i].kind == kind) i++;
    if (strip_item(kind)) while (i < n && strip_item(items[i].kind)) i++;
    return i;
}

static int first_visible(const tg_ui_item *items, int n, int target, int height) {
    int first = 0, used = 0;
    for (int i = 0; i < n && i <= target; i = next_row(items, n, i)) {
        used += item_h(&items[i]);
        while (used > height && first < i) {
            used -= item_h(&items[first]) + item_gap(&items[first]);
            first = next_row(items, n, first);
        }
        used += item_gap(&items[i]);
    }
    return first;
}

/* whether the rows from `first` all fit in `height` */
static int rows_fit(const tg_ui_item *items, int n, int first, int height) {
    int used = 0;
    for (int i = first; i < n; i = next_row(items, n, i)) {
        used += item_h(&items[i]);
        if (used > height) return 0;
        used += item_gap(&items[i]);
    }
    return 1;
}

static const char *pane_keys(const tg_ui_item *it) {
    switch (it->kind) {
    case TG_ITEM_SUBMENU: return "OK  open";
    case TG_ITEM_TOGGLE: return "OK  switch";
    case TG_ITEM_CHOICE: return "LEFT RIGHT  change";
    case TG_ITEM_PICKER: return "LEFT RIGHT  change   ·   OK  list";
    case TG_ITEM_SLIDER: return "LEFT RIGHT  adjust   ·   OK  step";
    case TG_ITEM_ACTION: return "OK  run";
    case TG_ITEM_BAR: return "OK  apply";
    case TG_ITEM_ALERT: return "OK  open";
    case TG_ITEM_LOG: return "OK  show the line   ·   UP DOWN  scroll";
    case TG_ITEM_FILTER: return "OK  list   ·   LEFT RIGHT  filters   ·   DOWN  lines";
    default: return NULL;
    }
}

/* Keycaps use drawn arrows because the font atlases do not contain arrow glyphs. */
static int hint_key(tg_ui *ui, int x, int y, const char *name, int dir) {
    int h = 30, w = dir ? 30 : tg_ui_text_width(ui, TG_FONT_SMALL, name) + 12;
    tg_ui_rect(ui, x, y, w, h, 5, C_PANE_CHIP);
    tg_ui_outline(ui, x, y, w, h, 5, 1, C_MUTED);
    if (dir) {
        int cx = x + w / 2, cy = y + h / 2;
        if (dir == TG_UI_UP || dir == TG_UI_DOWN) {
            tg_ui_rect(ui, cx - 1, cy - 7, 2, 14, 0, C_TEXT);
            for (int i = 0; i < 6; i++)
                tg_ui_rect(ui, cx - i - 1, cy + (dir == TG_UI_UP ? i - 7 : 6 - i), 2 * i + 2, 2, 0, C_TEXT);
        } else {
            tg_ui_rect(ui, cx - 7, cy - 1, 14, 2, 0, C_TEXT);
            for (int i = 0; i < 6; i++)
                tg_ui_rect(ui, cx + (dir == TG_UI_LEFT ? i - 7 : 6 - i), cy - i - 1, 2, 2 * i + 2, 0, C_TEXT);
        }
    } else {
        tg_ui_text(ui, TG_FONT_SMALL, x + 6, y + (h - tg_ui_line_height(ui, TG_FONT_SMALL)) / 2, name, C_TEXT);
    }
    return w;
}

static void hint_line(tg_ui *ui, int x, int y, int width, const char *line) {
    int end = x + width;
    const char *p = line;
    while (p && *p && x < end) {
        const char *sep = strstr(p, "   ·   ");
        int len = sep ? (int)(sep - p) : (int)strlen(p);
        char part[256];
        if (len >= (int)sizeof part) len = sizeof part - 1;
        memcpy(part, p, (size_t)len);
        part[len] = 0;
        char *label = part;
        int dirs[4], ndirs = 0;
        const char *key = NULL;
        static const struct { const char *name; int dir; } directions[] = {
            { "UP", TG_UI_UP }, { "DOWN", TG_UI_DOWN }, { "LEFT", TG_UI_LEFT }, { "RIGHT", TG_UI_RIGHT }
        };
        while (ndirs < 4) {
            size_t i;
            for (i = 0; i < sizeof directions / sizeof directions[0]; i++) {
                size_t n = strlen(directions[i].name);
                if (!strncmp(label, directions[i].name, n) && (label[n] == ' ' || !label[n])) {
                    dirs[ndirs++] = directions[i].dir;
                    label += n;
                    break;
                }
            }
            if (i == sizeof directions / sizeof directions[0] || label[0] != ' ' || label[1] == ' ') break;
            label++;
        }
        if (!ndirs && !strncmp(part, "OK", 2) && (part[2] == ' ' || !part[2])) { key = "OK"; label += 2; }
        else if (!ndirs && !strncmp(part, "BACK", 4) && (part[4] == ' ' || !part[4])) { key = "BACK"; label += 4; }
        while (*label == ' ') label++;
        if ((ndirs || key) && *label >= 'a' && *label <= 'z') *label -= 'a' - 'A';
        int kw = ndirs ? ndirs * 30 + (ndirs - 1) * 3 : key ? tg_ui_text_width(ui, TG_FONT_SMALL, key) + 12 : 0;
        if (x + kw > end) break;
        for (int i = 0; i < ndirs; i++) x += hint_key(ui, x, y + 3, NULL, dirs[i]) + (i + 1 < ndirs ? 3 : 0);
        if (key) x += hint_key(ui, x, y + 3, key, 0);
        if (kw && *label) x += 7;
        if (*label && x < end) {
            text_fit(ui, TG_FONT_SMALL, x, y, label, end - x, C_MUTED);
            x += tg_ui_text_width(ui, TG_FONT_SMALL, label);
        }
        x += 18;
        p = sep ? sep + strlen("   ·   ") : NULL;
    }
}

static int strip_pill_w(tg_ui *ui, const tg_ui_item *it) {
    return tg_ui_text_width(ui, TG_FONT_SMALL, it->label ? it->label : "") + 54;
}

static void draw_strip(tg_ui *ui, const tg_ui_item *items, int n, pb r, int sel, int focus) {
    int natural = 0, space = r.w - 8 * (n - 1);
    for (int i = 0; i < n; i++) natural += strip_pill_w(ui, &items[i]);
    int x = r.x;
    int h = 46, y = r.y + (r.h - h) / 2, sh = tg_ui_line_height(ui, TG_FONT_SMALL);
    for (int i = 0; i < n; i++) {
        int w = strip_pill_w(ui, &items[i]);
        if (space < natural) w = (int)((int64_t)w * space / natural);
        tg_ui_rect(ui, x, y, w, h, h / 2, C_PANE_CHIP);
        if (i == sel && focus) tg_ui_outline(ui, x + 2, y + 2, w - 4, h - 4, h / 2 - 2, 2, C_ACCENT);
        else tg_ui_outline(ui, x, y, w, h, h / 2, 1, C_LINE);
        text_fit(ui, TG_FONT_SMALL, x + 16, y + (h - sh) / 2 + 2, items[i].label ? items[i].label : "", w - 52, C_TEXT);
        int tx = x + w - 24, ty = y + h / 2 - 4;
        for (int j = 0; j < 9; j++) tg_ui_rect(ui, tx + j, ty + j, 18 - 2 * j, 1, 0, C_TEXT);
        if (i == sel) {
            ui->row_box[0] = x; ui->row_box[1] = y; ui->row_box[2] = w; ui->row_box[3] = h;
            ui->row_box_ok = 1;
        }
        x += w + 8;
    }
}

#ifdef TG_HOST
/* host tests read what each screen says from $TG_UI_TEXT: a block of tab-separated lines per frame */
static void pane_text(const tg_ui_screen *s) {
    const char *path = getenv("TG_UI_TEXT");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f) return;
#define TXT_OF(v) ((v) ? (v) : "")
    fprintf(f, "screen\t%s\t%s\t%d\n", TXT_OF(s->head.title), TXT_OF(s->head.note), s->focus);
    for (int i = 0; i < s->nlive; i++)
        fprintf(f, "live\t%s\t%s\t%08x\n", TXT_OF(s->live[i].label), TXT_OF(s->live[i].value), s->live[i].dot);
    for (int i = 0; i < s->n; i++) {
        const tg_ui_item *it = &s->items[i];
        fprintf(f, "item\t%d\t%s\t%s\t%s\t%s\t%08x\t%d\t%d%s\n", it->kind, TXT_OF(it->label), TXT_OF(it->value),
                TXT_OF(it->detail), TXT_OF(it->tag), it->dot, it->icon, it->level,
                s->focus && i == s->sel ? "\t*" : "");
    }
#undef TXT_OF
    fclose(f);
}
#endif

static void paint_pane(tg_ui *ui, const tg_ui_screen *s, int previous) {
    pb c = cbox(ui);
    ui_state_pane(ui, s);
#ifdef TG_HOST
    pane_text(s);
#endif
    pb rail = { c.x + PAD, c.y + PAD, RAIL_W, c.h - 2 * PAD };
    int px = rail.x + rail.w + PANE_GAP;
    int pw = c.x + c.w - PAD - px;
    int top = c.y + PAD + 125;
    int hints_y = c.y + c.h - PAD - 37;
    if (ui->console) {
        rail = (pb){ c.x + c.w - CONSOLE_RAIL, c.y, CONSOLE_RAIL, c.h };
        px = c.x + 6;
        pw = c.w - CONSOLE_RAIL - CONSOLE_GAP - 12;
        top = c.y + 82;
        hints_y = c.y + c.h - 56;
    }
    int bar_index = s->n && s->items[s->n - 1].kind == TG_ITEM_BAR ? s->n - 1 : -1;
    int bar_y = hints_y - 12 - P_BAR;
    int foot = bar_index >= 0 ? bar_y - 12 : hints_y - 12;
    int rows = bar_index >= 0 ? bar_index : s->n;
    int pin = s->pinned > 0 && s->pinned <= rows ? s->pinned : 0, pin_h = 0;
    for (int i = rows - pin; i < rows; i++) pin_h += item_h(&s->items[i]) + (i + 1 < rows ? item_gap(&s->items[i]) : 0);
    /* contract limits.settings_strings (6) keeps a console page's strings and header (272 px) under this
     * half of the pane even with an Apply bar (309 px) */
    if (pin_h > (foot - top) / 2) pin = pin_h = 0;
    int pin_y = foot - pin_h;
    int bottom = pin ? pin_y - 12 : foot;

    ui->row_box_ok = 0;
    int n = rows - pin;
    int sel = s->focus ? s->sel : -1;
    int target = sel >= n ? n - 1 : sel;
    int first = first_visible(s->items, n, target, bottom - top);
    /* rows hidden below: a marker under the last row shown says how many, in room kept for it */
    int mark_h = tg_ui_line_height(ui, TG_FONT_SMALL) + 8;
    if (!rows_fit(s->items, n, first, bottom - top)) {
        bottom -= mark_h;
        first = first_visible(s->items, n, target, bottom - top);
    }
    /* The "more" marker can change the last visible row even when first stays put. */
    int move = s->focus && previous >= 0 && previous < n && sel >= 0 && sel < n &&
               ui->pane_first == first && ui->pane_bottom == bottom &&
               item_h(&s->items[previous]) == P_ROW && item_h(&s->items[sel]) == P_ROW;
    ui->pane_first = first;
    ui->pane_bottom = bottom;
    int y0 = bottom, y1 = top;
    if (!move && ui->console) {
        int x0 = s->focus || ui->pane_open ? c.x : rail.x;
        int x1 = previous >= 0 && s->focus ? rail.x - CONSOLE_GAP : rail.x + rail.w;
        ui->damage = (tg_popup_rect){ x0, c.y, x1, c.y + c.h };
        if (x1 > rail.x) console_rail(ui, s, rail);
        /* Erase the previous sheet and any dialog spanning the gap, only on transitions. */
        if (ui->pane_open && previous < 0) {
            int from = s->focus ? rail.x - CONSOLE_GAP : c.x;
            for (int y = c.y; y < c.y + c.h; y++)
                memset(ui->px + (size_t)y * TG_UI_W + from, 0, (size_t)(rail.x - from) * 4);
        }
        /* A held Left must not continue into the first setting on the new page. */
        if (ui->pane_open != s->focus || ui->pane_page != s->dim_rail)
            ui->pressed &= ~((1u << TG_UI_LEFT) | (1u << TG_UI_RIGHT));
        ui->pane_open = s->focus;
        ui->pane_page = s->dim_rail;
        if (!s->focus) return;
        console_head(ui, &s->head, (pb){c.x, c.y, rail.x - CONSOLE_GAP - c.x, c.h});
    } else if (!move && previous >= 0 && s->focus) {
        /* Include the Apply button's outer focus ring. */
        tg_ui_rect(ui, px - 3, rail.y, pw + 6, rail.h, 0, C_CARD);
        ui->damage = (tg_popup_rect){px - 3, rail.y, px + pw + 3, rail.y + rail.h};
        draw_head(ui, s, c, px, pw);
    } else if (!move) {
        /* The card is opaque except at the four rounded corners. */
        const int r = UI_CARD_RADIUS;
        if (c.w >= 2 * r && c.h >= 2 * r) {
            ui->damage = (tg_popup_rect){c.x, c.y, c.x + c.w, c.y + c.h};
            for (int y = 0; y < r; y++) {
                uint32_t *a = ui->px + (size_t)(c.y + y) * TG_UI_W + c.x;
                uint32_t *b = ui->px + (size_t)(c.y + c.h - 1 - y) * TG_UI_W + c.x;
                memset(a, 0, r * 4); memset(a + c.w - r, 0, r * 4);
                memset(b, 0, r * 4); memset(b + c.w - r, 0, r * 4);
            }
        } else memset(ui->px, 0, (size_t)TG_UI_W * TG_UI_H * 4);
        tg_ui_rect(ui, c.x, c.y, c.w, c.h, UI_CARD_RADIUS, C_CARD);
        tg_ui_outline(ui, c.x, c.y, c.w, c.h, UI_CARD_RADIUS, 2, C_CARD_EDGE);
        tg_ui_rect(ui, rail.x, rail.y, rail.w, rail.h, 28, C_RAIL);
        tg_ui_outline(ui, rail.x, rail.y, rail.w, rail.h, 28, 1, C_LINE);
        int bx = rail.x + 22, by = rail.y + 18;
        brand_mark(ui, bx, by + 1, 34);
        tg_ui_text(ui, TG_FONT_STRONG, bx + 64, by - 2, "TWGlass", C_TEXT);
        tg_ui_rect(ui, rail.x + 22, rail.y + 74, rail.w - 44, 1, 0, C_LINE);
        for (int i = 0; i < s->ntabs && i < 8; i++) {
            pb t = { rail.x + 12, rail.y + 92 + i * (TAB_H + TAB_GAP), rail.w - 24, TAB_H };
            draw_tab(ui, &s->tabs[i], t, i == s->tab, s->focus == 0, s->dim_rail);
        }
        draw_live(ui, s, rail);

        draw_head(ui, s, c, px, pw);
    }
    int y = top, end = top, more = 0;
    for (int i = first; i < n;) {
        const tg_ui_item *it = &s->items[i];
        int k = next_row(s->items, n, i) - i;
        if (move && i != sel && i != previous) {
            y += item_h(it) + item_gap(it);
            i += k;
            continue;
        }
        if (it->kind == TG_ITEM_HERO) {
            int h = item_h(it);
            if (y + h > bottom) { more = n - i; break; }
            int tw = (pw - P_HERO_GAP * (k - 1)) / k;
            for (int j = 0; j < k; j++) {
                pb r = { px + j * (tw + P_HERO_GAP), y, tw, h };
                draw_hero(ui, &s->items[i + j], r);
            }
            end = y + h;
            y += h + item_gap(it);
            i += k;
            continue;
        }
        if (strip_item(it->kind)) {
            if (y + P_STRIP > bottom) { more = n - i; break; }
            pb r = { px, y, pw, P_STRIP };
            draw_strip(ui, it, k, r, sel - i, s->focus);
            end = y + P_STRIP;
            y += P_STRIP + P_STRIP_GAP;
            i += k;
            continue;
        }
        int h = item_h(it);
        if (y + h > bottom) { more = n - i; break; }
        pb r = { px, y, pw, h };
        if (move) {
            if (ui->console) sheet_fill(ui, r, 0);
            else tg_ui_rect(ui, px, y, pw, h, 0, C_CARD);
            if (y < y0) y0 = y;
            y1 = y + h;
        }
        pane_row(ui, it, r, i == sel && s->focus == 1);
        if (i == sel) {
            ui->row_box[0] = r.x; ui->row_box[1] = r.y; ui->row_box[2] = r.w; ui->row_box[3] = r.h;
            ui->row_box_ok = 1;
        }
        end = y + h;
        y += h + item_gap(it);
        i++;
    }
    if (move) {
        int same_hint = s->items[previous].kind == s->items[sel].kind;
        ui->damage = (tg_popup_rect){px, y0, px + pw, same_hint ? y1 : hints_y + 37};
        if (same_hint) return;
        if (ui->console) sheet_fill(ui, (pb){px, hints_y, pw, 37}, 0);
        else tg_ui_rect(ui, px, hints_y, pw, 37, 0, C_CARD);
    }
    if (more) {
        char m[32];
        snprintf(m, sizeof m, "···  %d more", more);
        tg_ui_text(ui, TG_FONT_SMALL, px + (pw - tg_ui_text_width(ui, TG_FONT_SMALL, m)) / 2, end + 6, m, C_ACCENT);
    }
    if (!move && first > 0) tg_ui_text(ui, TG_FONT_SMALL, px + pw / 2 - 10, top - 28, "···", C_MUTED);
    for (int i = n, py = pin_y; !move && i < rows; i++) {
        const tg_ui_item *it = &s->items[i];
        pb r = { px, py, pw, item_h(it) };
        pane_row(ui, it, r, i == sel && s->focus == 1);
        py += r.h + item_gap(it);
    }
    if (!move && bar_index >= 0) {
        pb r = { px, bar_y, pw, P_BAR };
        draw_bar(ui, &s->items[bar_index], r, sel == bar_index && s->focus == 1);
        if (sel == bar_index) {
            ui->row_box[0] = r.x; ui->row_box[1] = r.y; ui->row_box[2] = r.w; ui->row_box[3] = r.h;
            ui->row_box_ok = 1;
        }
    }
    char line[400];
    if (s->focus == 0) {
        int enter = tg_ui_move(s->items, s->n, 0, 0) >= 0;
        snprintf(line, sizeof line, "UP DOWN  categories   ·   %sBACK  close", enter ? "OK  open   ·   " : "");
    } else {
        const char *k = sel >= 0 && sel < s->n ? pane_keys(&s->items[sel]) : NULL;
        if (k && s->hint && *s->hint) snprintf(line, sizeof line, "%s   ·   %s", k, s->hint);
        else snprintf(line, sizeof line, "%s", k ? k : s->hint ? s->hint : "");
    }
    int margin = ui->console ? 22 : 0;
    hint_line(ui, px + margin, hints_y, pw - 2 * margin, line);
}

void tg_ui_pane(tg_ui *ui, const tg_ui_screen *s) { paint_pane(ui, s, -1); }

void tg_ui_reselect(tg_ui *ui, const tg_ui_screen *s, int previous) { paint_pane(ui, s, previous); }

/* ---- the overlays ------------------------------------------------------- */

static void restore(tg_ui *ui, const uint32_t *save, pb r) {
    for (int y = 0; y < r.h; y++)
        memcpy(ui->px + (size_t)(r.y + y) * TG_UI_W + r.x, save + (size_t)y * r.w, (size_t)r.w * 4);
}

static void scrim(tg_ui *ui) {
    pb c = cbox(ui);
    if (c.w < 2 * UI_CARD_RADIUS || c.h < 2 * UI_CARD_RADIUS) {
        tg_ui_rect(ui, c.x, c.y, c.w, c.h, UI_CARD_RADIUS, C_SCRIM);
        return;
    }
    /* Preserve alpha in the transparent gap between the two console panels. */
    if (ui->console) {
        for (int y = c.y; y < c.y + c.h; y++) {
            uint32_t *row = ui->px + (size_t)y * TG_UI_W + c.x;
            for (int x = 0; x < c.w; x++) {
                uint32_t p = row[x];
                row[x] = (p & 0xff000000u) | ((p & 0x00fcfcfcu) >> 2);
            }
        }
        ui->damage = (tg_popup_rect){c.x, c.y, c.x + c.w, c.y + c.h};
        return;
    }
    /* The pane is opaque except at the rounded corners. This is blend() for
     * black over opaque pixels, without an alpha branch in the inner loop. */
    unsigned keep = 255 - (C_SCRIM >> 24);
    for (int y = 0; y < c.h; y++) {
        uint32_t *row = ui->px + (size_t)(c.y + y) * TG_UI_W + c.x;
        int edge = y < UI_CARD_RADIUS || y >= c.h - UI_CARD_RADIUS ? UI_CARD_RADIUS : 0;
        for (int x = 0; x < edge; x++) {
            unsigned cov = corner_cov(x, y, 0, 0, c.w, c.h, UI_CARD_RADIUS);
            blend(ui, &row[x], C_SCRIM, cov);
            blend(ui, &row[c.w - 1 - x], C_SCRIM, cov);
        }
        for (int x = edge; x < c.w - edge; x++) {
            uint32_t p = row[x];
            unsigned r = (((p >> 16) & 255) * keep + 127) / 255;
            unsigned g = (((p >> 8) & 255) * keep + 127) / 255;
            unsigned b = ((p & 255) * keep + 127) / 255;
            row[x] = 0xff000000u | r << 16 | g << 8 | b;
        }
    }
    ui->damage = (tg_popup_rect){c.x, c.y, c.x + c.w, c.y + c.h};
}

static int wrap_lines(tg_ui *ui, int font, const char *text, int max_w, char out[3][160], int *n) {
    int lines = 0;
    const char *p = text;
    while (p && *p && lines < 3) {
        int take = (int)strlen(p);
        char buf[160];
        for (;;) {
            if (take > 159) take = 159;
            memcpy(buf, p, (size_t)take);
            buf[take] = 0;
            char *sp = strrchr(buf, ' ');
            if (tg_ui_text_width(ui, font, buf) <= max_w) break;
            if (!sp) { if (take > 1) take--; else break; continue; }
            take = (int)(sp - buf);
            if (take <= 0) break;
        }
        memcpy(out[lines], buf, (size_t)take + 1);
        out[lines][take] = 0;
        p += take;
        while (*p == ' ') p++;
        lines++;
    }
    *n = lines;
    return lines;
}

static void dialog_paint(tg_ui *ui, const char *title, const char *text, const char *ok, const char *alt, int danger, int focus, int buttons_only) {
    pb c = cbox(ui);
    int w = 720, h = 410, x = c.x + (c.w - w) / 2, y = c.y + (c.h - h) / 2;
    if (!buttons_only) {
        scrim(ui);
        tg_ui_rect(ui, x, y, w, h, 18, C_CARD);
        tg_ui_outline(ui, x, y, w, h, 18, 2, danger ? 0x99ff6b6bu : C_SHEET_EDGE);
        text_fit(ui, TG_FONT_STRONG, x + 40, y + 30, title, w - 80, C_TEXT);
        if (text) {
            char lines[3][160];
            int nl = 0;
            wrap_lines(ui, TG_FONT_BODY, text, w - 80, lines, &nl);
            for (int i = 0; i < nl; i++) tg_ui_text(ui, TG_FONT_BODY, x + 40, y + 92 + i * 48, lines[i], C_MUTED);
        }
    }
    int bw = (w - 3 * 28) / 2, by = y + h - 40 - 84, bh = 84;
    int bxx[2] = { x + 28, x + 28 + bw + 28 };
    const char *labels[2] = { ok, alt ? alt : "Cancel" };
    if (buttons_only) {
        tg_ui_rect(ui, x + 28, by, w - 56, bh, 0, C_CARD);
        ui->damage = (tg_popup_rect){x + 28, by, x + w - 28, by + bh};
    }
    for (int i = 0; i < 2; i++) {
        int sel = i == focus;
        uint32_t fill = i == 0 ? (danger ? C_DANGER : C_ACCENT) : 0;
        if (sel) tg_ui_rect(ui, bxx[i], by, bw, bh, bh / 2, fill ? fill : C_ACCENT_DEEP);
        tg_ui_outline(ui, bxx[i], by, bw, bh, bh / 2, sel ? 3 : 2, i == 0 ? (danger ? C_DANGER : C_ACCENT) : C_MUTED);
        int lw = tg_ui_text_width(ui, TG_FONT_STRONG, labels[i]);
        uint32_t ink = !sel ? (i == 0 ? (danger ? C_DANGER : C_ACCENT) : C_TEXT)
                           : fill ? (danger ? 0xffffffffu : C_ACCENT_INK) : C_ACCENT;
        tg_ui_text(ui, TG_FONT_STRONG, bxx[i] + (bw - lw) / 2, by + (bh - 48) / 2 + 2, labels[i], ink);
    }
    ui_state_dialog(ui, title, text, ok, alt, danger, focus);
}

void tg_ui_draw_dialog(tg_ui *ui, const char *title, const char *text, const char *ok, const char *alt, int danger, int focus) {
    dialog_paint(ui, title, text, ok, alt, danger, focus, 0);
}

int tg_ui_dialog(tg_ui *ui, const char *title, const char *text, const char *ok, const char *alt, int danger) {
    int focus = danger ? 1 : 0, buttons_only = 0;
    for (;;) {
        dialog_paint(ui, title, text, ok, alt, danger, focus, buttons_only);
        buttons_only = 1;
        tg_ui_present(ui);
        for (;;) {
            int k = tg_ui_key(ui, -1);
            if (k == TG_UI_OK || k == TG_UI_BACK || k == TG_UI_EXIT) {
                ui_state_modal_end(ui);
                return k == TG_UI_EXIT ? -1 : k == TG_UI_OK && focus == 0;
            }
            if ((k == TG_UI_LEFT && focus) || (k == TG_UI_RIGHT && !focus)) break;
        }
        focus = !focus;
    }
}

#define DETAIL_LINES 640

/* the longest prefix of text (at most len bytes, ending on a character) that fits max_w; one
 * character at least, so a narrow box still advances */
static int fit_bytes(tg_ui *ui, int font, const char *text, int len, int max_w) {
    char buf[256];
    int lo = 0, hi = len < 255 ? len : 255;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2, cut = mid;
        while (cut > lo && ((unsigned char)text[cut] & 0xc0) == 0x80) cut--;
        memcpy(buf, text, (size_t)cut);
        buf[cut] = 0;
        if (cut > lo && tg_ui_text_width(ui, font, buf) <= max_w) lo = cut;
        else hi = mid - 1;
    }
    if (lo) return lo;
    int one = 1;
    while (one < len && ((unsigned char)text[one] & 0xc0) == 0x80) one++;
    return one;
}

/* All of text, wrapped at spaces where it can and anywhere where it cannot; start[i] and len[i] are
 * line i's bytes. Returns the line count, DETAIL_LINES at most. */
static int wrap_all(tg_ui *ui, int font, const char *text, int max_w, int *start, int *len) {
    int n = 0, at = 0, total = (int)strlen(text);
    while (at < total && n < DETAIL_LINES) {
        int take = fit_bytes(ui, font, text + at, total - at, max_w);
        if (at + take < total) {
            int sp = take;
            while (sp > 1 && text[at + sp] != ' ') sp--;
            if (text[at + sp] == ' ' && sp > 0) take = sp;
        }
        start[n] = at;
        len[n++] = take;
        at += take;
        while (at < total && text[at] == ' ') at++;
    }
    return n;
}

#ifdef TG_HOST
static void detail_text(const char *title, const char *text, const int *start, const int *len, int n) {
    const char *path = getenv("TG_UI_TEXT");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f) return;
    fprintf(f, "detail\t%s\n", title);
    for (int i = 0; i < n; i++) fprintf(f, "wrap\t%.*s\n", len[i], text + start[i]);
    fclose(f);
}
#endif

int tg_ui_detail(tg_ui *ui, const char *title, const char *text, int level) {
    pb c = cbox(ui);
    int w = ui->console ? c.w - 48 : 1040, h = 640, x = c.x + (c.w - w) / 2, y = c.y + (c.h - h) / 2;
    int pad = 40, top = y + 110, hint_y = y + h - 40 - 37;
    int lh = tg_ui_line_height(ui, TG_FONT_MONO);
    int vis = (hint_y - 16 - top) / lh;
    int start[DETAIL_LINES], len[DETAIL_LINES];
    int n = wrap_all(ui, TG_FONT_MONO, text, w - 2 * pad, start, len);
#ifdef TG_HOST
    detail_text(title, text, start, len, n);
#endif
    pb box = { x, y, w, h };
    uint32_t *base = malloc((size_t)w * (size_t)h * 4);
    if (!base) return -1;
    scrim(ui);
    for (int r = 0; r < h; r++)
        memcpy(base + (size_t)r * w, ui->px + (size_t)(y + r) * TG_UI_W + x, (size_t)w * 4);
    uint32_t tc = level == 2 ? C_DANGER : level == 1 ? TG_UI_DOT_AMBER : C_TEXT;
    int first = 0;
    for (;;) {
        restore(ui, base, box);
        tg_ui_rect(ui, x, y, w, h, 32, C_CARD);
        tg_ui_outline(ui, x, y, w, h, 32, 2, level == 2 ? 0x99ff6b6bu : C_CARD_EDGE);
        text_fit(ui, TG_FONT_STRONG, x + pad, y + 30, title, w - 2 * pad, tc);
        tg_ui_rect(ui, x + pad, y + 92, w - 2 * pad, 1, 0, C_LINE);
        for (int i = 0; i < vis && first + i < n; i++) {
            char buf[256];
            int k = len[first + i] < 255 ? len[first + i] : 255;
            memcpy(buf, text + start[first + i], (size_t)k);
            buf[k] = 0;
            tg_ui_text(ui, TG_FONT_MONO, x + pad, top + i * lh, buf, 0xffc9d4d5u);
        }
        char hint[96];
        if (n > vis) snprintf(hint, sizeof hint, "UP DOWN  scroll   ·   OK  close   ·   %d-%d of %d", first + 1,
                              first + vis < n ? first + vis : n, n);
        else snprintf(hint, sizeof hint, "OK  close");
        hint_line(ui, x + pad, hint_y, w - 2 * pad, hint);
        ui_state_detail(ui, title, text, first, n);
        tg_ui_present(ui);
        int k = tg_ui_key(ui, -1);
        if (k == TG_UI_UP && first > 0) first--;
        if (k == TG_UI_DOWN && first + vis < n) first++;
        if (k == TG_UI_OK || k == TG_UI_BACK || k == TG_UI_LEFT || k == TG_UI_EXIT) {
            free(base);
            ui_state_modal_end(ui);
            return k == TG_UI_EXIT ? -1 : 0;
        }
    }
}

int tg_ui_dropdown(tg_ui *ui, const char *title, const char *const *options, int n, int current) {
    pb c = cbox(ui);
    if (n <= 0) return -1;
    int vis = n > 8 ? 8 : n;
    int w = 520, rowh = 62, h = 16 + 37 + 10 + vis * rowh + 16 + 52;
    int x = c.x + c.w - PAD - w, y = c.y + 214;
    int rx = 0, ry = 0, rw = 0, rh = 0;
    if (row_box(ui, &rx, &ry, &rw, &rh) == 0) {
        x = rw < w ? rx : rx + rw - w;   /* a pill narrower than the list: under its left edge */
        if (x < c.x + PAD) x = c.x + PAD;
        if (x + w > c.x + c.w - PAD) x = c.x + c.w - PAD - w;
        y = ry + rh + 8;
        if (y + h > c.y + c.h - PAD) y = ry - h - 8;
        if (y < c.y + PAD) y = c.y + PAD;
    }
    scrim(ui);
    tg_ui_rect(ui, x, y, w, h, 24, C_CARD);
    tg_ui_outline(ui, x, y, w, h, 24, 2, C_SHEET_EDGE);
    text_fit(ui, TG_FONT_SMALL, x + 22, y + 12, title, w - 44, C_ACCENT);
    hint_line(ui, x + 22, y + h - 42, w - 44, "UP DOWN  choose   ·   OK  pick   ·   BACK");
    int sel = current >= 0 && current < n ? current : 0, start = 0, previous = -1;
    int top = y + 16 + 37;
    for (;;) {
        int old_start = start;
        if (sel < start) start = sel;
        if (sel >= start + vis) start = sel - vis + 1;
        int redraw_all = previous < 0 || old_start != start;
        for (int j = 0; j < vis && start + j < n; j++) {
            int i = start + j, oy = top + j * rowh;
            if (!redraw_all && i != previous && i != sel) continue;
            if (previous >= 0) tg_ui_rect(ui, x + 12, oy, w - 24, rowh, 0, C_CARD);
            if (i == sel) {
                tg_ui_rect(ui, x + 12, oy, w - 24, rowh - 6, 14, C_PANE_SEL);
                tg_ui_outline(ui, x + 12, oy, w - 24, rowh - 6, 14, 2, C_ACCENT);
            }
            text_fit(ui, TG_FONT_STRONG, x + 32, oy + (rowh - 6 - 48) / 2 + 2, options[i], w - 100,
                     i == current ? C_ACCENT : C_TEXT);
            if (i == current) dot(ui, x + w - 40, oy + (rowh - 6 - 14) / 2, C_ACCENT);
        }
        if (previous >= 0) ui->damage = (tg_popup_rect){x + 12, top, x + w - 12, top + vis * rowh};
        previous = sel;
        ui_state_dropdown(ui, title, options, n, current, sel);
        tg_ui_present(ui);
        int k = tg_ui_key(ui, -1);
        if (k == TG_UI_UP) sel = (sel - 1 + n) % n;
        else if (k == TG_UI_DOWN) sel = (sel + 1) % n;
        else if (k == TG_UI_OK || k == TG_UI_RIGHT || k == TG_UI_BACK || k == TG_UI_LEFT || k == TG_UI_EXIT) {
            ui_state_modal_end(ui);
            return k == TG_UI_EXIT ? -2 : k == TG_UI_OK || k == TG_UI_RIGHT ? sel : -1;
        }
    }
}
