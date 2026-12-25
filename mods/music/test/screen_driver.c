// SPDX-License-Identifier: AGPL-3.0-or-later
/* screen_driver <fonts> <player|pair|songs|films|phone> <bottom|left|right> [Movies folder]   The mod's screens without
 * goggles: a script on stdin says what the player and Bluetooth report, which keys come and when, and the clock runs only
 * as the script waits.
 *   set <field> <value>     player: playing output song songs title artist why position length volume;
 *                           bt: phase name bwhy bvolume left right case; fwhy: why the next film ends
 *   found <id> <signal> <paired> <name>   lost            the headsets listed
 *   sound <file>            16-bit mono at 44.1 kHz, heard from now on
 *   drive <folder>          a USB drive with these films comes; "drive -" goes; "drive !" cannot be read
 *   wifi <phase> <hotspot> <address> <name>   wwhy <text>      as wifi_look tells it; the hotspot's password: "password"
 *   phone <here> [name]     a phone has the page open, and has chosen that film there
 *   wait <ms>   key <NAME>   held <NAME>   turn <n>        turn: what main's hook answers next
 *   dump <file>             the canvas as raw 0xAARRGGBB
 * What comes before the first wait is so when the screen opens.
 * Prints what the screen asks of the player and of Bluetooth, and what it returns. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "tgc.h"
#define tgc_mono_ms the_real_one
#include "tgc.c"
#undef tgc_mono_ms
#include "ui_internal.h"
#include "../src/bt.h"
#include "../src/drive.h"
#include "../src/film.h"
#include "../src/music.h"
#include "../src/phone.h"
#include "../src/player.h"
#include "../src/screen.h"
#include "../src/wifi.h"
#include "tg_music_contract.h"

static player_view P = { .songs = 12, .title = "An-Najm", .artist = "Mishary Rashid Alafasy", .length = 748, .volume = 40 };
static bt_view B = { .volume = -1 };
static int64_t clock_ms = 100000, wait_until;
static int turns = -1, held, opened;
static char film_why[128], drive[128] = "-";
static const char *movies[] = { "/nowhere", drive };
static int drives;
static wifi_view W;
static phone_view H;
static int16_t *sound;
static long sound_n, sound_from;

int64_t tgc_mono_ms(void) { return clock_ms; }
void say(const char *fmt, ...) { (void)fmt; }
void ui_log(tg_ui *ui, char level, const char *fmt, ...) { (void)ui; (void)level; (void)fmt; }
void ui_state_pane(tg_ui *ui, const tg_ui_screen *s) { (void)ui; (void)s; }
void ui_state_message(tg_ui *ui, const char *a, const char *b) { (void)ui; (void)a; (void)b; }
void ui_state_dropdown(tg_ui *ui, const char *t, const char *const *o, int n, int c, int s) { (void)ui; (void)t; (void)o; (void)n; (void)c; (void)s; }
void ui_state_dialog(tg_ui *ui, const char *t, const char *x, const char *o, const char *a, int d, int f) { (void)ui; (void)t; (void)x; (void)o; (void)a; (void)d; (void)f; }
void ui_state_detail(tg_ui *ui, const char *t, const char *x, int f, int l) { (void)ui; (void)t; (void)x; (void)f; (void)l; }
void ui_state_modal_end(tg_ui *ui) { (void)ui; }

static const char *fonts;
static tg_ui UI;
tg_ui *tg_ui_open_popup_at(const char *app, int x, int y, int w, int h) {
    (void)app;
    printf("open %d %d %d %d\n", x, y, w, h);
    opened = 1;
    UI.popup = 1;
    UI.pop_x = x; UI.pop_y = y; UI.pop_w = w; UI.pop_h = h;
    UI.px = calloc((size_t)TG_UI_W * TG_UI_H, 4);
    return ui_fonts_load(&UI, fonts) < 0 ? NULL : &UI;
}
void tg_ui_close(tg_ui *ui) { ui_fonts_free(ui); free(ui->px); opened = 0; puts("close"); }
uint32_t *tg_ui_pixels(tg_ui *ui) { return ui->px; }
void tg_ui_key_sounds(tg_ui *ui) { (void)ui; }
int tg_ui_held(tg_ui *ui) { (void)ui; return held; }

/* what lies outside the popup is never shown: nothing may be drawn there */
int tg_ui_present(tg_ui *ui) {
    static const uint32_t none[TG_UI_W];
    for (int y = 0; y < TG_UI_H; y++) {
        const uint32_t *row = ui->px + (size_t)y * TG_UI_W;
        const int in = y >= ui->pop_y && y < ui->pop_y + ui->pop_h, from = in ? ui->pop_x : TG_UI_W, to = in ? from + ui->pop_w : TG_UI_W;
        if (memcmp(row, none, (size_t)from * 4) || memcmp(row + to, none, (size_t)(TG_UI_W - to) * 4)) {
            printf("drawn outside in row %d\n", y);
            exit(1);
        }
    }
    return 0;
}

static int key_named(const char *s) {
    static const char *const names[] = { "", "UP", "DOWN", "LEFT", "RIGHT", "OK", "BACK", "EXIT" };
    for (int i = 1; i < 8; i++) if (!strcmp(s, names[i])) return i;
    exit(2);
}

static void set(const char *f, const char *v) {
    static const struct { const char *name; int *to; } ints[] = {
        { "playing", &P.playing }, { "output", &P.output }, { "song", &P.song }, { "songs", &P.songs }, { "volume", &P.volume },
        { "phase", &B.phase }, { "bvolume", &B.volume }, { "left", &B.charge[0] }, { "right", &B.charge[1] }, { "case", &B.charge[2] },
    };
    static const struct { const char *name; char *to; size_t n; } texts[] = {
        { "title", P.title, sizeof P.title }, { "artist", P.artist, sizeof P.artist }, { "why", P.why, sizeof P.why },
        { "name", B.name, sizeof B.name }, { "bwhy", B.why, sizeof B.why }, { "fwhy", film_why, sizeof film_why },
    };
    for (size_t i = 0; i < sizeof ints / sizeof ints[0]; i++) if (!strcmp(f, ints[i].name)) { *ints[i].to = atoi(v); return; }
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) if (!strcmp(f, texts[i].name)) { snprintf(texts[i].to, texts[i].n, "%s", v); return; }
    if (!strcmp(f, "position")) P.position = atof(v);
    else if (!strcmp(f, "length")) P.length = atof(v);
    else exit(2);
}

/* the script, as far as the next key or the end of this frame */
int tg_ui_key(tg_ui *ui, int timeout_ms) {
    const int64_t end = clock_ms + timeout_ms;
    char line[256], a[128], b[128];
    for (;;) {
        if (wait_until > end) { clock_ms = end; return TG_UI_NONE; }
        if (wait_until > clock_ms) clock_ms = wait_until;
        if (!fgets(line, sizeof line, stdin)) { puts("end of script"); exit(0); }
        line[strcspn(line, "\n")] = a[0] = b[0] = 0;
        held = 0;
        unsigned id;
        int signal, paired;
        if (sscanf(line, "set %127s %127[^\n]", a, b) >= 1) set(a, b);
        else if (sscanf(line, "found %u %d %d %127[^\n]", &id, &signal, &paired, b) == 4) {
            B.list[B.n] = (bt_headset){ .id = id, .signal = signal, .paired = paired };
            snprintf(B.list[B.n++].name, sizeof B.list[0].name, "%s", b);
        }
        else if (!strcmp(line, "lost")) { memset(B.list, 0, sizeof B.list); B.n = 0; }
        else if (sscanf(line, "wait %d", &signal) == 1) wait_until = clock_ms + signal;
        else if (sscanf(line, "turn %d", &signal) == 1) turns = signal;
        else if (sscanf(line, "key %127s", a) == 1) return key_named(a);
        else if (sscanf(line, "held %127s", a) == 1) { held = 1; return key_named(a); }
        else if (sscanf(line, "drive %127s", drive) == 1) drives++;
        else if (sscanf(line, "wifi %d %d %15s %32[^\n]", &W.phase, &W.hotspot, W.address, W.name) == 4) snprintf(W.password, sizeof W.password, "%s", W.hotspot ? "password" : "");
        else if (sscanf(line, "wwhy %199[^\n]", W.why) == 1) {}
        else if (sscanf(line, "phone %d %127[^\n]", &H.here, b) >= 1) {
            if (b[0]) { H.film = 1; snprintf(H.path, sizeof H.path, TG_MUSIC_PHONE "/%s", b); }
        }
        else if (sscanf(line, "sound %127s", a) == 1) {
            FILE *f = fopen(a, "rb");
            sound = realloc(sound, 2 * 44100 * 60);
            sound_n = f && sound ? (long)fread(sound, 2, 44100 * 60, f) : 0;
            sound_from = (long)clock_ms;
            if (f) fclose(f);
        }
        else if (sscanf(line, "dump %127s", a) == 1) {
            FILE *f = fopen(a, "wb");
            if (!f || fwrite(ui->px, 4, (size_t)TG_UI_W * TG_UI_H, f) != (size_t)TG_UI_W * TG_UI_H) exit(2);
            fclose(f);
        }
        else exit(2);
    }
}

void player_look(player_view *v) { *v = P; }
void player_play(int on) { P.playing = on; printf("play %d\n", on); }
void player_skip(int by) { printf("skip %d\n", by); }
void player_pick(int song) { P.playing = 1; P.song = song; printf("pick %d\n", song); }
void player_volume(int v) { P.volume = v < 0 ? 0 : v > 100 ? 100 : v; printf("volume %d\n", P.volume); }
void player_name(int song, char *out, size_t n) {
    static const char *const names[] = {
        "053 An-Najm", "Night Drive", "Low Clouds over the Ridge and Other Songs for Long Flights (Extended Version)", "Sunrise",
        "Thermals", "Concrete Lines", "Gate Nine", "Slow Orbit",
    };
    snprintf(out, n, "%s", names[song % 8]);
}
int player_heard(int16_t *out, int n) {
    const long at = ((long)clock_ms - sound_from) * 441 / 10;
    for (int i = 0; i < n; i++) out[i] = at + i < sound_n ? sound[at + i] : 0;
    return 44100;
}
void bt_look(bt_view *v) { *v = B; }
void bt_search(int on) { printf("search %d\n", on); }
void bt_choose(unsigned id) { printf("choose %u\n", id); }

int drive_look(void) { return drives; }
const char *drive_why(void) { return drive[0] == '!' ? "The USB drive cannot be read. Format it as exFAT or FAT32." : ""; }
int drive_has(const char *path) { return drive[0] == '/' && !strncmp(path, drive, strlen(drive)); }

int film_show(const char *path, int64_t at, int (*turn)(void), char why[128]) {
    (void)turn;
    printf("film %s from %lld\n", strrchr(path, '/') + 1, (long long)at / 1000);
    snprintf(why, 128, "%s", film_why);
    return -1;
}

void wifi_on(void) { puts("wifi on"); }
void wifi_off(void) { puts("wifi off"); }
void wifi_look(wifi_view *v) { *v = W; }
int phone_on(int port, const char *page) { printf("page %s at %d\n", strrchr(page, '/') + 1, port); return 0; }
void phone_off(void) { puts("page off"); }
void phone_look(phone_view *v) { *v = H; H.film = 0; }

static int turn(void) { const int t = turns; turns = -1; return t; }

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    fonts = argv[1];
    int which = !strcmp(argv[2], "pair") ? SCREEN_PAIR : !strcmp(argv[2], "songs") ? SCREEN_SONGS : !strcmp(argv[2], "films") ? SCREEN_FILMS :
                !strcmp(argv[2], "phone") ? SCREEN_PHONE : SCREEN_PLAYER;
    const int place = !strcmp(argv[3], "left") ? PLACE_LEFT : !strcmp(argv[3], "right") ? PLACE_RIGHT : PLACE_BOTTOM;
    if (argc > 4) movies[0] = argv[4];
    films_in(movies, 2);
    tg_ui_key(NULL, 0);
    while (which) which = screen_show(which, place, turn);
    puts("nothing shown");
    return 0;
}
