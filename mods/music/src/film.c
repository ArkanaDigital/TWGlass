// SPDX-License-Identifier: AGPL-3.0-or-later
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

#include "film.h"
#include "film_notes.h"
#include "film_play.h"
#include "music.h"
#include "parts.h"
#include "phone.h"
#include "player.h"
#include "screen.h"
#include "tg_music_contract.h"
#include "tgc.h"

#define SECOND 1000000LL
#define STAYS_MS 4000               /* the bar, after the last key */
#define CHOOSES_MS 8000             /* with the choices open */
#define EXPLAINS_MS 9000
#define LATE_MS 1500                /* a film waits so long for its phone before it says so */
#define PAUSED_MS (10 * 60 * 1000)  /* a still picture burns into the panels: then the film is left */
#define LET_GO_MS 150               /* no repeat for so long: the key has been let go of */
#define SCAN_MS 200                 /* each key picture of a fast search is seen as long */
#define NOTE_MS 30000               /* the goggles may just be switched off: the place is noted now and then */
#ifndef HANGS_MS
#define HANGS_MS 10000              /* its screen takes no turn for so long: the film's process is ended */
#endif
#define SENDS_MS 8000               /* a phone that does not send: before the film's first picture nobody can leave it */
#define STOPS_MS 90000              /* later */

/* ---- what is drawn over the picture ------------------------------------------------------------------------------- */

static const box BAR = { 160, 872, 1600, 172 };
#define TEXT_X (BAR.x + 196)
#define TEXT_END (BAR.x + BAR.w - 32)
#define DIAL_X (BAR.x + 86)
#define DIAL_Y (BAR.y + 86)
#define DIAL_R 76

enum { R_LINE, R_SUBTITLES, R_PICTURE, R_SOUND, ROWS };     /* what the stick is on: the film's line, or a choice above it */
#define ROW 74
static const box SHEET = { TEXT_X - 34, BAR.y - 14 - 3 * ROW - 24, 960, 3 * ROW + 24 };
#define SUBTITLE_W 1500
#define SUBTITLE_LINES 3
#define SUBTITLE_FOOT (TG_UI_H - 54)

typedef struct { int track; char path[512], name[48]; } choice;

/* what stands still from picture to picture; compared as a whole */
typedef struct {
    int bar, playing, row, charge, warn;
    char out[48], length[16], say[128], subtitle[SUBTITLE_TEXT], value[ROWS][64];
    dial stick;
} look;

static struct {
    film_link *link;
    tg_ui *ui;
    const char *path;
    char title[SONG_TEXT];
    play_view v;
    film_habits habits;
    choice choices[FILM_TRACKS + SUBTITLE_FILES];
    int n, chosen;                  /* -1: no subtitles */
    int fills, upright;             /* it has the panel's shape, or is higher than wide: there is only one way to lay it */
    int row;
    press pressed;
    int64_t used, volume_at, say_until, asked, noted;
    int64_t still, still_at;        /* since when the picture has stood, and where */
    int hold;                       /* the held key searches fast: 1 on, -1 back */
    int64_t held_at, repeated, scanned, from;       /* held_at -1: it has come to the end and does nothing more */
    char say[128];
    int warn;
    int line_x, line_end;           /* the film as a line, between its two times */
    float high[TG_UI_W / 8];
    int top, bottom;                /* the rows something is drawn on */
} f;

static void explain(const char *what, int warn) {
    snprintf(f.say, sizeof f.say, "%s", what);
    f.warn = warn;
    f.say_until = tgc_mono_ms() + EXPLAINS_MS;
}

/* over no matter what picture: white with a dark edge; `foot`: where the last line ends. Returns where the first begins. */
static int draw_subtitle(const char *said, int foot) {
    static const int8_t edge[][2] = { { -3, 0 }, { 3, 0 }, { 0, -3 }, { 0, 3 }, { -2, -2 }, { 2, -2 }, { -2, 2 }, { 2, 2 }, { 1, 5 }, { 0, 0 } };
    const int h = tg_ui_line_height(f.ui, TG_FONT_TITLE), copies = sizeof edge / sizeof edge[0];
    int y = 0;
    for (int i = -1; i < copies; i++) {                 /* -1: only to count the lines */
        const int dx = i < 0 ? 0 : edge[i][0], dy = i < 0 ? 0 : edge[i][1];
        int lines = 0;
        for (const char *p = said; *p && lines < SUBTITLE_LINES;) {
            char line[SUBTITLE_TEXT];
            const size_t n = strcspn(p, "\n");
            snprintf(line, sizeof line, "%.*s", (int)n, p);
            lines += wrapped(f.ui, TG_FONT_TITLE, (box){ (TG_UI_W - SUBTITLE_W) / 2 + dx, y + lines * h + dy, SUBTITLE_W, 0 }, line,
                             SUBTITLE_LINES - lines, 1, i < 0 ? 0 : i == copies - 1 ? C_TEXT : 0xe0000000u);
            p += n + (p[n] == '\n');
        }
        if (i < 0) y = foot - lines * h;
    }
    return y - 4;
}

static void draw_sheet(const look *l) {
    static const char *const names[ROWS] = { NULL, "Subtitles", "Picture", "Sound timing" };
    const int end = SHEET.x + SHEET.w - 34, value_x = SHEET.x + 330;
    glass(f.ui, SHEET, C_GLASS, C_GLASS_EDGE, 28, 1);
    for (int i = 1; i < ROWS; i++) {
        const int y = SHEET.y + SHEET.h - 12 - i * ROW, on = i == l->row, fixed = (i == R_SUBTITLES && !f.n) || (i == R_PICTURE && f.fills);
        if (on) {
            tg_ui_rect(f.ui, SHEET.x + 10, y, SHEET.w - 20, ROW, 18, C_ROW);
            tg_ui_outline(f.ui, SHEET.x + 10, y, SHEET.w - 20, ROW, 18, 4, C_CHOSEN);
            for (int side = 0; side < 2 && !fixed; side++)
                sign(f.ui, side ? G_RIGHT : G_LEFT, (float)(side ? end - 10 : value_x - 26), (float)y + ROW / 2.f, 24, C_CHOSEN);
        }
        tg_ui_text(f.ui, TG_FONT_SMALL, SHEET.x + 34, y + (ROW - tg_ui_line_height(f.ui, TG_FONT_SMALL)) / 2, names[i], on ? C_TEXT : C_SOFT);
        text(f.ui, TG_FONT_STRONG, value_x, y + (ROW - tg_ui_line_height(f.ui, TG_FONT_STRONG)) / 2, l->value[i], end - 40 - value_x,
             fixed ? C_SOFT : on ? C_CHOSEN : C_TEXT);
    }
}

/* the way to the choices, while they are closed */
static int draw_tab(void) {
    static const char what[] = "Subtitles, picture, sound timing";
    const box b = { SHEET.x, BAR.y - 14 - 50, 78 + tg_ui_text_width(f.ui, TG_FONT_SMALL, what), 50 };
    glass(f.ui, b, C_GLASS, C_GLASS_EDGE, 25, 1);
    sign(f.ui, G_UP, (float)b.x + 30, (float)b.y + 25, 22, C_GOLD);
    tg_ui_text(f.ui, TG_FONT_SMALL, b.x + 54, b.y + 6, what, C_TEXT);
    return b.y;
}

static void draw_still(const look *l) {
    const int y = BAR.y + 12;
    int foot = SUBTITLE_FOOT;
    if (f.bottom > f.top) memset(tg_ui_pixels(f.ui) + (size_t)f.top * TG_UI_W, 0, (size_t)(f.bottom - f.top) * TG_UI_W * 4);
    f.top = f.bottom = 0;
    if (l->bar) {
        pebble(f.ui, BAR);
        const int room = output_name(f.ui, TEXT_END - 440, TEXT_END, y + 19, l->out, l->charge, 1) - 30;
        text(f.ui, TG_FONT_STRONG, TEXT_X, y + 13, f.title, room - TEXT_X, C_TEXT);
        if (l->say[0]) text(f.ui, TG_FONT_SMALL, TEXT_X, y + 85, l->say, TEXT_END - TEXT_X, l->warn ? C_AMBER : C_SOFT);
        else text_right(f.ui, TG_FONT_SMALL, TEXT_END, y + 85, l->length, C_SOFT);
        stick(f.ui, DIAL_X, DIAL_Y, DIAL_R, &l->stick, (press){ 0, 0 }, 0);
        keep(f.ui, BAR);
        f.bottom = BAR.y + BAR.h;
        f.top = l->row ? SHEET.y : l->playing ? BAR.y : draw_tab();
        if (l->row) draw_sheet(l);
        foot = f.top - 14;
    }
    if (l->subtitle[0]) {
        f.top = draw_subtitle(l->subtitle, foot);
        if (f.top < 0) f.top = 0;
        if (!l->bar) f.bottom = foot + 10;
    }
}

static void draw_moving(const look *l, const char *at, float played, int64_t now) {
    const int y = BAR.y + 12;
    if (now - f.pressed.at < 400) stick(f.ui, DIAL_X, DIAL_Y, DIAL_R, &l->stick, f.pressed, now);
    if (f.v.searching && now - f.asked > 400)           /* the decoder is on its way to that place */
        SHAPE(f.ui, DIAL_X, DIAL_Y, 38, C_GOLD, d_arc(x, y, 33.5f, (float)(now % 1200) / 1200 * 2 * (float)M_PI, .9f, 2));
    if (l->say[0]) return;
    tg_ui_text(f.ui, TG_FONT_SMALL, TEXT_X, y + 85, at, l->row ? C_SOFT : C_TEXT);
    dots(f.ui, f.line_x, f.line_end, y + 104, 28, f.high, played);
}

static void look_now(look *l, int64_t now) {
    static const char *const lies[] = { [FILM_WHOLE] = "Whole picture", [FILM_WIDE] = "Wide, no black edges", [FILM_STRETCHED] = "Stretched to the edges" };
    memset(l, 0, sizeof *l);
    play_text(l->subtitle);
    l->playing = atomic_load(&f.link->state) == FILM_PLAYING;
    const int waits = l->playing && atomic_load(&f.link->waits), says = now < f.say_until;
    l->bar = !l->playing || waits || says || f.hold || now - f.used < (f.row ? CHOOSES_MS : STAYS_MS);
    if (!l->bar) { f.row = R_LINE; return; }
    l->row = f.row;
    l->charge = atomic_load(&f.link->charge);
    snprintf(l->out, sizeof l->out, "%s", f.link->name[0] ? f.link->name : waits ? "Connecting…" : "No headphones");
    if (f.v.length) clock_text(l->length, (double)f.v.length / SECOND);
    if (says) {
        snprintf(l->say, sizeof l->say, "%s", f.say);
        l->warn = f.warn;
    } else if (waits) {
        snprintf(l->say, sizeof l->say, "The film starts when your headphones are connected.");
    }
    const int late = f.habits.late, volume = atomic_load(&f.link->volume);
    snprintf(l->value[R_SUBTITLES], sizeof l->value[0], "%s", !f.n ? "None with this film" : f.chosen < 0 ? "Off" : f.choices[f.chosen].name);
    snprintf(l->value[R_PICTURE], sizeof l->value[0], "%s", f.fills ? "Fills the screen" : lies[f.upright ? FILM_WHOLE : f.habits.picture]);
    if (late) snprintf(l->value[R_SOUND], sizeof l->value[0], "0.%02d s %s", abs(late) / 10, late > 0 ? "earlier" : "later");
    else snprintf(l->value[R_SOUND], sizeof l->value[0], "As it is");
    l->stick = f.row ? (dial){ G_UP, G_DOWN, G_LEFT, G_RIGHT, 0, volume, 0 }
        : l->playing ? (dial){ G_MORE, G_LESS, G_BACK, G_FORWARD, 0, volume, now - f.volume_at < 1200 }
                     : (dial){ G_UP, G_NONE, G_BACK, G_FORWARD, 0, volume, 0 };
    l->stick.middle = l->playing ? G_PAUSE : G_PLAY;
}

/* Brings the canvas up to date; 1 when it is another than before. */
static int draw(int64_t now) {
    static look is, was;
    static char at[16], was_at[16];
    static int moved, was_gold;
    static int64_t drawn;
    look_now(&is, now);
    const int still = !memcmp(&is, &was, sizeof is), n = dots_n(f.line_x, f.line_end);
    const int gold = f.v.length ? (int)((double)f.v.at / (double)f.v.length * n + .5) : 0;
    const int moves = is.bar && (now - f.pressed.at < 400 || (f.v.searching && now - f.asked > 400));
    clock_text(at, (double)f.v.at / SECOND);
    if (still && (!is.bar || (!moves && !moved && gold == was_gold && !strcmp(at, was_at)))) return 0;
    if (still && now - drawn < FRAME_MS) return 0;
    if (!still) draw_still(&is);
    else put_back(f.ui, BAR, 0, BAR.h);
    if (is.bar) draw_moving(&is, at, (float)gold / (float)n, now);
    was = is;
    memcpy(was_at, at, sizeof at);
    was_gold = gold;
    moved = moves;
    drawn = now;
    return 1;
}

/* ---- what the stick does ------------------------------------------------------------------------------------------ */

static void jump(int64_t us) {
    f.asked = tgc_mono_ms();
    play_jump(us);
}

static void lay(void) {
    int w, h, shape_w, shape_h;
    play_size(&w, &h, &shape_w, &shape_h);
    f.fills = abs(shape_w * 9 - shape_h * 16) * 100 < shape_h * 16;
    f.upright = shape_h > shape_w;
    film_picture_fit(w, h, shape_w, shape_h, f.upright ? FILM_WHOLE : f.habits.picture);
}

static void subtitles_choose(int which) {
    const choice *c = which >= 0 ? &f.choices[which] : NULL;
    f.chosen = which;
    if (play_subtitles(c ? c->track : -1, c && c->path[0] ? c->path : NULL) < 0) explain("There is nothing to read in that subtitle file.", 1);
}

static void subtitles_find(void) {
    static subtitle_file files[SUBTITLE_FILES];
    const film_track *t;
    const int beside = subtitles_beside(f.path, files, SUBTITLE_FILES), tracks = play_tracks(&t);
    for (int i = 0; i < beside; i++) {
        choice *c = &f.choices[f.n++];
        c->track = -1;
        snprintf(c->path, sizeof c->path, "%s", files[i].path);
        snprintf(c->name, sizeof c->name, "%s", files[i].name);
    }
    for (int i = 0; i < tracks; i++) {
        if (t[i].kind != TRACK_TEXT || !t[i].codec) continue;
        choice *c = &f.choices[f.n++];
        c->track = i;
        if (t[i].name[0]) snprintf(c->name, sizeof c->name, "%s", t[i].name);
        else if (t[i].language[0]) snprintf(c->name, sizeof c->name, "%s", language_name(t[i].language));
        else snprintf(c->name, sizeof c->name, "Subtitles %d", f.n);
    }
    int which = f.n && strcmp(f.habits.subtitles, "Off") ? 0 : -1;      /* as the last film was watched */
    for (int i = f.n - 1; i >= 0; i--) if (!strcmp(f.choices[i].name, f.habits.subtitles)) which = i;
    subtitles_choose(which);
}

static void change(int by) {
    if (f.row == R_SUBTITLES && f.n) {
        subtitles_choose((f.chosen + 1 + by + f.n + 1) % (f.n + 1) - 1);
        snprintf(f.habits.subtitles, sizeof f.habits.subtitles, "%s", f.chosen < 0 ? "Off" : f.choices[f.chosen].name);
    } else if (f.row == R_PICTURE && !f.fills && !f.upright) {
        f.habits.picture = (f.habits.picture + by + 3) % 3;
        lay();
    } else if (f.row == R_SOUND && abs(f.habits.late - by * 50) <= 500) {
        f.habits.late -= by * 50;   /* what comes later than assumed is heard earlier when that is known */
        play_delay(f.habits.late);
    }
}

/* 1: the film is to be left */
static int on_key(int k, int held, int64_t now) {
    const int playing = atomic_load(&f.link->state) == FILM_PLAYING, by = k == TG_UI_RIGHT ? 1 : -1;
    if (k == TG_UI_EXIT) return 1;
    if (k == TG_UI_BACK) {
        const int bar = playing && (now - f.used < STAYS_MS || now < f.say_until);
        if (!f.row && (!bar || film_waits() > LATE_MS)) return 1;       /* that message would only come again */
        if (!f.row) f.used = f.say_until = 0;           /* the bar goes first */
        f.row = R_LINE;
        return 0;
    }
    if (held && !f.row && (k == TG_UI_LEFT || k == TG_UI_RIGHT)) {
        if (!f.hold && !f.held_at) { f.hold = by; f.held_at = now; }
        f.repeated = f.used = f.pressed.at = now;
        return 0;
    }
    if (held && now - f.pressed.at < (f.row || !playing ? 160 : HELD_MS)) return 0;
    f.used = now;
    f.pressed = (press){ k, now };
    f.held_at = 0;
    switch (k) {
    case TG_UI_OK:
        atomic_store(&f.link->state, playing ? FILM_PAUSED : FILM_PLAYING);
        break;
    case TG_UI_UP: case TG_UI_DOWN:
        if (f.row || !playing) {
            f.row += k == TG_UI_UP ? 1 : -1;
            f.row = f.row < 0 ? 0 : f.row >= ROWS ? ROWS - 1 : f.row;
        } else {
            atomic_fetch_add(&f.link->louder, k == TG_UI_UP ? VOLUME_STEP : -VOLUME_STEP);
            f.volume_at = now;
        }
        break;
    case TG_UI_LEFT: case TG_UI_RIGHT:
        if (f.row) change(by);
        else if (play_fixed()) explain("This film has no index, so it only plays from its start to its end.", 1);
        else jump(f.v.at + by * 10 * SECOND);
    }
    return 0;
}

/* A held key: one key picture after the other, in steps that grow; let go of, the film goes on from the one that is seen. */
static void hold_turn(int64_t now) {
    if (!f.hold) return;
    if (now - f.repeated > LET_GO_MS || play_fixed()) {
        f.hold = 0;
        if (!play_fixed()) jump(f.v.at);
        return;
    }
    if (f.v.searching || now - f.scanned < SCAN_MS) return;
    if (f.scanned >= f.held_at && f.hold > 0 && f.v.at < f.from) {      /* there is none further on */
        f.hold = 0;
        f.held_at = -1;
        jump(f.from);
        return;
    }
    const int64_t since = now - f.held_at;
    f.from = f.v.at;
    f.scanned = f.asked = now;
    play_scan(f.v.at + f.hold * (since < 2000 ? 10 : since < 5000 ? 30 : 60) * SECOND, f.hold);
}

/* ---- its loop --------------------------------------------------------------------------------------------------------- */

/* Where to go on another time. Not written on this thread: with a film running that took up to half a second (measured). */
static struct { pthread_t writer; int runs; int64_t at; film_habits habits; } noted;

static void *write_note(void *arg) {
    (void)arg;
    film_leave(f.path, noted.at, &noted.habits);
    return NULL;
}

static void note_done(void) {
    if (noted.runs) pthread_join(noted.writer, NULL);
    noted.runs = 0;
}

static void note(void) {
    const int64_t at = f.v.at, length = f.v.length;
    note_done();
    /* one hardly begun, or all but over, starts anew */
    noted.at = f.v.over || at < 60 * SECOND || (length && at > length - length / 33) ? 0 : at;
    noted.habits = f.habits;
    noted.runs = !pthread_create(&noted.writer, NULL, write_note, NULL);
    if (!noted.runs) write_note(NULL);
}

static void draw_picture(void *user, int from, int n, uint8_t *luma, uint8_t *chroma, int stride) {
    film_picture_rows(user, from, n, luma, chroma, stride);
}

static void begin(void) {
    const film_track *t;
    const int tracks = play_tracks(&t);
    char length[16];
    film_habits_get(&f.habits);
    film_name(f.path, f.title, sizeof f.title);
    lay();
    play_delay(f.habits.late);
    play_turn(&f.v);
    clock_text(length, (double)f.v.length / SECOND);
    const int margin = tg_ui_text_width(f.ui, TG_FONT_SMALL, length) + 26, n = dots_n(TEXT_X + margin, TEXT_END - margin);
    f.line_x = TEXT_X + margin;
    f.line_end = TEXT_END - margin;
    for (int i = 0; i < n; i++)
        for (int k = i * PLAY_BARS / n; k < (i + 1) * PLAY_BARS / n; k++) f.high[i] = fmaxf(f.high[i], play_bars()[k]);
    f.used = f.asked = f.noted = tgc_mono_ms();
    f.pressed.at = f.volume_at = f.used - EXPLAINS_MS;
    subtitles_find();
    for (int i = 0; i < tracks && play_sound() < 0; i++) {
        char what[128], format[24];
        if (t[i].kind != TRACK_SOUND) continue;
        film_format(t[i].format, format);
        snprintf(what, sizeof what, "No sound: the goggles cannot decode %s, only AAC and MP3.", format);
        explain(what, 1);
        break;
    }
}

/* until it ends or is left; what went wrong, or "" */
static const char *watch(void) {
    int foreign = 0;
    for (;;) {
        const int64_t now = tgc_mono_ms();
        atomic_fetch_add(&f.link->turns, 1);
        play_turn(&f.v);
        if (f.v.trouble) return f.v.trouble;
        const int64_t to = atomic_exchange(&f.link->jump, 0);
        if (f.v.over) atomic_store(&f.link->through, 1);
        if (f.v.over || atomic_load(&f.link->leave)) return "";
        if (to && !play_fixed()) { f.used = now; jump(to - 1); }
        if (film_waits() > LATE_MS && now > f.say_until - EXPLAINS_MS / 2) explain("Waiting for your phone. Keep its page open and its screen on.", 1);
        atomic_store(&f.link->at, f.v.at);
        atomic_store(&f.link->length, f.v.length);
        const int skips = atomic_exchange(&f.link->skips, 0), playing = atomic_load(&f.link->state) == FILM_PLAYING;
        if (skips && !play_fixed()) { f.used = now; jump(f.v.at + skips * 10 * SECOND); }
        hold_turn(now);
        if (foreign != play_foreign() && (foreign = !foreign)) explain("These subtitles use letters the goggles cannot show.", 1);
        if (f.v.at != f.still_at || now - f.used < 1000) { f.still = now; f.still_at = f.v.at; }
        if (now - f.still > PAUSED_MS) return "";
        if (playing && now - f.noted > NOTE_MS) { note(); f.noted = now; }
        const int drawn = draw(now);
#ifdef TG_MUSIC_N3
        static int laid = -1;       /* the picture has a layer of its own there: a new bar needs no new picture */
        if (drawn || f.v.fresh)
            tg_ui_present_over(f.ui, f.v.fresh || laid != f.habits.picture ? draw_picture : NULL, (void *)(uintptr_t)f.v.picture, f.top, f.bottom, f.v.fresh ? f.v.due : 0);
        if (drawn || f.v.fresh) laid = f.habits.picture;
#else
        if (drawn || f.v.fresh)
            tg_ui_present_over(f.ui, draw_picture, (void *)(uintptr_t)f.v.picture, f.top, f.bottom, f.v.fresh ? f.v.due : 0);
#endif
        const int moves = f.hold || f.v.searching || now - f.pressed.at < 400;
        const int rest = f.v.rest - (int)(tgc_mono_ms() - now);         /* a picture has been waited with until its time */
        const int k = tg_ui_key(f.ui, rest < 1 ? 1 : moves && rest > FRAME_MS / 2 ? FRAME_MS / 2 : rest);
        if (k != TG_UI_NONE && on_key(k, tg_ui_held(f.ui), tgc_mono_ms())) return "";
    }
}

int film_main(int link, int64_t at, const char *path) {
    char lock[TGC_PATH_MAX];
    struct stat st;
    const char *why = "Live video is on the screen. Close it or switch your aircraft off, then open the film again.";
    f.link = fstat(link, &st) < 0 ? MAP_FAILED : mmap(NULL, (size_t)st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, link, 0);
    if (f.link == MAP_FAILED) return 1;
    if ((size_t)st.st_size > sizeof *f.link) film_from((film_pieces *)(f.link + 1), SENDS_MS);
    f.path = path;
    tgc_join(lock, sizeof lock, getenv("TG_RUN_DIR"), TG_MUSIC_FILM_LOCK);
    const int awake = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (awake >= 0) flock(awake, LOCK_EX);              /* for as long as this process lives: awake.c */
    f.ui = tg_ui_open(TG_MUSIC_MOD);
    if (f.ui) {
        if (st.st_size > (off_t)sizeof *f.link) {       /* a phone's: its first pieces take a moment */
            film_name(path, f.title, sizeof f.title);
            tg_ui_rect(f.ui, 0, 0, TG_UI_W, TG_UI_H, 0, 0xff000000u);
            const int lines = wrapped(f.ui, TG_FONT_TITLE, (box){ 260, 440, TG_UI_W - 520, 0 }, f.title, 2, 1, C_TEXT);
            wrapped(f.ui, TG_FONT_SMALL, (box){ 260, 460 + lines * tg_ui_line_height(f.ui, TG_FONT_TITLE), TG_UI_W - 520, 0 }, "From your phone", 1, 1, C_SOFT);
            tg_ui_present(f.ui);
        }
#ifndef TG_MUSIC_N3                 /* clear already, and the N3 has no memory to spare */
        memset(tg_ui_pixels(f.ui), 0, (size_t)TG_UI_W * TG_UI_H * 4);
#endif
        if (keep_room(BAR) < 0) why = "The goggles have too little memory left for this film.";
        else if (play_open(path, at, f.link, &why) == 0) {
            film_patience(STOPS_MS);
            begin();
            why = watch();
            note();
            note_done();
        }
        tg_ui_close(f.ui);
    }
    if (why[0]) say("film: %s", why);
    snprintf(f.link->why, sizeof f.link->why, "%s", why);
    return 0;
}

/* ---- the player's side ------------------------------------------------------------------------------------------------- */

static char shown[SONG_TEXT];

const char *film_shown(void) { return shown[0] ? shown : NULL; }

/* memory without a name, for two processes */
static int shared(void) {
#ifdef __linux__
    return (int)syscall(SYS_memfd_create, "film", 0);
#else
    FILE *t = tmpfile();
    return t ? dup(fileno(t)) : -1;
#endif
}

/* after fork, in a process that had other threads: nothing here may take a lock */
static void become(pid_t parent, int link, const char *number, const char *from, const char *path) {
    sigset_t none;
    sigemptyset(&none);
    signal(SIGTERM, SIG_DFL);                           /* the toolkit's handler would only note it, for this program */
    sigprocmask(SIG_SETMASK, &none, NULL);
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
    if (getppid() != parent) _exit(1);
    const int null = open("/dev/null", O_RDWR);         /* DJI's libraries write a line for each picture */
    for (int i = 0; i < 3; i++) dup2(null, i);
    for (int i = 3; i < 1024; i++) if (i != link) close(i);
    execl("/proc/self/exe", "music", "film", number, from, path, (char *)NULL);
    _exit(127);
}

int film_show(const char *path, int64_t at, int (*turn)(void), char why[128]) {
    int status = 0, go = -1;
    char number[12], from[24];
    const int fd = shared(), far = !strncmp(path, TG_MUSIC_PHONE "/", sizeof TG_MUSIC_PHONE);
    const size_t size = sizeof(film_link) + (far ? sizeof(film_pieces) : 0);
    film_link *l = fd < 0 || ftruncate(fd, (off_t)size) < 0 ? MAP_FAILED : mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    snprintf(why, 128, "The goggles have too little memory left for this film.");
    if (l == MAP_FAILED) {
        if (fd >= 0) close(fd);
        if (far) phone_ended(why);
        return -1;
    }
    snprintf(number, sizeof number, "%d", fd);
    snprintf(from, sizeof from, "%lld", (long long)at);
    film_name(path, shown, sizeof shown);
    atomic_store(&l->state, FILM_PLAYING);
    if (far) phone_shows(l, path);
    player_film(l);
    const pid_t parent = getpid(), pid = fork();
    if (!pid) become(parent, fd, number, from, path);
    uint32_t turns = 0;
    int64_t moved = tgc_mono_ms();
    for (int64_t ends = 0; pid > 0 && waitpid(pid, &status, WNOHANG) == 0; usleep(50000)) {
        const int64_t now = tgc_mono_ms();
        const uint32_t own = atomic_load(&l->turns);    /* none while it opens: then a phone's film waits for its pieces */
        const uint32_t is = own || !far ? own : atomic_load(&((film_pieces *)(l + 1))->turns);
        const int want = turn();
        if (is != turns) { turns = is; moved = now; }
        if (want >= 0 && want != (far ? SCREEN_PHONE : SCREEN_FILMS) && go < 0) {
            go = want;
            ends = now + 3000;
            kill(pid, SIGTERM);
        }
        if ((ends && now > ends) || now - moved > (own ? HANGS_MS : 3 * HANGS_MS)) kill(pid, SIGKILL);     /* to open one takes longer */
    }
    player_film(NULL);
    snprintf(why, 128, "%s", go >= 0 ? "" : pid > 0 && !status ? l->why : "The film broke off. Open it again to go on.");
    if (status) say("film: ended with %#x", (unsigned)status);
    if (far) phone_ended(why);
    munmap(l, size);
    close(fd);
    shown[0] = 0;
    return go;
}
