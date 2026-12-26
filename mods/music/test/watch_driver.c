// SPDX-License-Identifier: AGPL-3.0-or-later
/* watch_driver <film> <from ms>   A film on the whole screen as the goggles' buttons run it, with the stand-in headphones
 * and the laptop's decoder (film_decoder.c). A script on stdin, in real time:
 *   wait <ms>   key <NAME>   held <NAME> (a repeat)   bt <0|1>   usb <0|1>   found (a jump has led somewhere)
 *   late <ms>               for so long the film has waited for a phone's next piece; 0: it has come
 *   see                     what stands on the screen: the place in whole seconds, what runs, and every text
 *   dump <file>             the whole screen as a PPM
 *   twice                   whether the bar's glass is the same worked out and copied; spoils the screen
 *   drawn                   how many pictures were drawn since the last time, how many with less than 15 ms left for it
 * The end of the script is EXIT. Prints what went wrong, if anything did.
 * watch_driver show <film> <from ms> <ms>   The same as the player starts it, in a process of its own, which another
 * screen ends after so many ms: prints that screen, what the film is called meanwhile, and what went wrong. With
 * $TG_FILM_HANGS the film's screen takes no turn after its first. A film in TG_MUSIC_PHONE is $TG_PHONE, of which each
 * piece takes the phone five seconds. */
#define HANGS_MS 1500
#include "../src/film.c"

#include "headphones.h"
#include "ui_internal.h"

static tg_ui UI;
static int held;
static tg_ui_picture drawn;
static void *drawn_with;
static int pictures, hurried;

void ui_log(tg_ui *ui, char level, const char *fmt, ...) { (void)ui; (void)level; (void)fmt; }
void ui_state_pane(tg_ui *ui, const tg_ui_screen *s) { (void)ui; (void)s; }
void ui_state_message(tg_ui *ui, const char *a, const char *b) { (void)ui; (void)a; (void)b; }
void ui_state_dropdown(tg_ui *ui, const char *t, const char *const *o, int n, int c, int s) { (void)ui; (void)t; (void)o; (void)n; (void)c; (void)s; }
void ui_state_dialog(tg_ui *ui, const char *t, const char *x, const char *o, const char *a, int d, int f) { (void)ui; (void)t; (void)x; (void)o; (void)a; (void)d; (void)f; }
void ui_state_detail(tg_ui *ui, const char *t, const char *x, int f, int l) { (void)ui; (void)t; (void)x; (void)f; (void)l; }
void ui_state_modal_end(tg_ui *ui) { (void)ui; }
tg_ui *tg_ui_open_popup_at(const char *app, int x, int y, int w, int h) { (void)app; (void)x; (void)y; (void)w; (void)h; return NULL; }
int tg_ui_present(tg_ui *ui) { (void)ui; return -1; }
void tg_ui_key_sounds(tg_ui *ui) { (void)ui; }

tg_ui *tg_ui_open(const char *app) {
    (void)app;
    UI.px = malloc((size_t)TG_UI_W * TG_UI_H * 4);
    memset(UI.px, 0xff, (size_t)TG_UI_W * TG_UI_H * 4);         /* the toolkit's own first frame */
    return ui_fonts_load(&UI, getenv("TG_UI_FONTS")) < 0 ? NULL : &UI;
}
void tg_ui_close(tg_ui *ui) { ui_fonts_free(ui); free(ui->px); }
uint32_t *tg_ui_pixels(tg_ui *ui) { return ui->px; }
int tg_ui_held(tg_ui *ui) { (void)ui; return held; }

/* where the film says that nothing is drawn, nothing may be: the toolkit does not look there */
int tg_ui_present_over(tg_ui *ui, tg_ui_picture draw, void *user, int top, int bottom, int64_t at) {
    static const uint32_t none[TG_UI_W];
    const int64_t left = at - tgc_mono_ms();
    for (int y = 0; y < TG_UI_H; y++)
        if ((y < top || y >= bottom) && memcmp(ui->px + (size_t)y * TG_UI_W, none, sizeof none)) {
            printf("drawn in row %d, outside %d to %d\n", y, top, bottom);
            exit(1);
        }
    drawn = draw;
    drawn_with = user;
    if (at) { pictures++; hurried += left < 15; }
    if (left > 0) usleep((useconds_t)left * 1000);              /* as the goggles do: shown at its time */
    return 0;
}

static int twice(void) {
    static uint32_t first[TG_UI_W * TG_UI_H];
    const box b = { BAR.x, BAR.y, BAR.w - 8, BAR.h };           /* a size it has not had yet */
    memset(UI.px, 0x11, sizeof first);
    pebble(&UI, b);
    memcpy(first, UI.px, sizeof first);
    for (int y = b.y; y < b.y + b.h; y++) memset(UI.px + (size_t)y * TG_UI_W + b.x, 0x22, (size_t)b.w * 4);
    pebble(&UI, b);
    return !memcmp(first, UI.px, sizeof first);
}

static uint8_t part(double v) { return v < 0 ? 0 : v > 1 ? 255 : (uint8_t)(v * 255 + .5); }

static void dump(const char *path) {
    FILE *o = fopen(path, "wb");
    uint8_t *luma = calloc(TG_UI_H * 3 / 2, TG_UI_W), *chroma = luma + TG_UI_W * TG_UI_H;
    if (!o || !luma) exit(2);
    drawn(drawn_with, 0, TG_UI_H, luma, chroma, TG_UI_W);
    fprintf(o, "P6 %d %d 255\n", TG_UI_W, TG_UI_H);
    for (int i = 0; i < TG_UI_W * TG_UI_H; i++) {
        const uint8_t *c = chroma + i / TG_UI_W / 2 * TG_UI_W + (i % TG_UI_W & ~1);
        const double y = (luma[i] - 16) / 219., u = (c[0] - 128) / 224., v = (c[1] - 128) / 224., a = (UI.px[i] >> 24) / 255.;
        const double rgb[3] = { y + 1.5748 * v, y - .1873 * u - .4681 * v, y + 1.8556 * u };
        for (int k = 0; k < 3; k++) fputc(part((UI.px[i] >> (16 - 8 * k) & 255) / 255. * a + part(rgb[k]) / 255. * (1 - a)), o);
    }
    free(luma);
    fclose(o);
}

static void see(void) {
    look l;
    look_now(&l, tgc_mono_ms());
    for (char *p = l.subtitle; *p; p++) if (*p == '\n') *p = '|';
    printf("%lld s %s%s", (long long)(f.v.at / SECOND), l.playing ? "plays" : "stands", l.bar ? "" : ", bare");
    if (l.bar) printf(", %s at %d, %s", l.out, l.stick.volume, l.length);
    if (l.row) printf(", row %d: %s; %s; %s", l.row, l.value[R_SUBTITLES], l.value[R_PICTURE], l.value[R_SOUND]);
    if (l.say[0]) printf(", says: %s", l.say);
    if (l.subtitle[0]) printf(", reads: %s", l.subtitle);
    puts("");
}

int tg_ui_key(tg_ui *ui, int timeout_ms) {
    static const char *const names[] = { "", "UP", "DOWN", "LEFT", "RIGHT", "OK", "BACK", "EXIT" };
    static int64_t until;
    static int finding;
    const int64_t end = tgc_mono_ms() + timeout_ms;
    (void)ui;
    while (getenv("TG_FILM_HANGS")) pause();
    for (;;) {
        if (finding && f.v.searching) { usleep((useconds_t)timeout_ms * 1000); return TG_UI_NONE; }
        finding = 0;
        char line[256], a[128] = "";
        int n = 0;
        const int64_t now = tgc_mono_ms(), next = until < end ? until : end;
        if (next > now) usleep((useconds_t)(next - now) * 1000);
        if (until > end) return TG_UI_NONE;
        if (!fgets(line, sizeof line, stdin)) return TG_UI_EXIT;
        held = !strncmp(line, "held ", 5);
        if (sscanf(line, "wait %d", &n) == 1) { until = tgc_mono_ms() + n; continue; }
        if (sscanf(line, "bt %d", &n) == 1) { phase = n ? BT_CONNECTED : BT_OFF; continue; }
        if (sscanf(line, "usb %d", &n) == 1) { usb_in = n; continue; }
        if (sscanf(line, "late %d", &n) == 1) {
            static film_pieces far;
            film_from(&far, SENDS_MS);
            atomic_store(&far.waits, n ? tgc_mono_ms() - n : 0);
            continue;
        }
        if (!strncmp(line, "found", 5)) { finding = 1; continue; }
        if (!strncmp(line, "see", 3)) { see(); continue; }
        if (sscanf(line, "dump %127s", a) == 1) { dump(a); continue; }
        if (!strncmp(line, "twice", 5)) { puts(twice() ? "the same" : "another"); continue; }
        if (!strncmp(line, "drawn", 5)) { printf("%d %d\n", pictures, hurried); pictures = hurried = 0; continue; }
        if (sscanf(line, "%*s %127s", a) == 1) for (int k = 1; k < 8; k++) if (!strcmp(a, names[k])) return k;
        exit(2);
    }
}

static void *phone(void *to) {
    film_pieces *p = to;
    const int fd = open(getenv("TG_PHONE"), O_RDONLY);
    for (;; usleep(10000)) {
        const int64_t n = atomic_load(&p->near[0]);
        if (atomic_load(&p->piece[n % PIECES].is) == n) continue;
        usleep(5000000);
        if (pread(fd, p->piece[n % PIECES].data, PIECE, n * PIECE) > 0) atomic_store(&p->piece[n % PIECES].is, n);
    }
}

void phone_shows(film_link *l, const char *path) {
    film_pieces *p = (film_pieces *)(l + 1);
    pthread_t sends;
    struct stat st;
    (void)path;
    if (stat(getenv("TG_PHONE"), &st) < 0) exit(2);
    p->size = (uint64_t)st.st_size;
    for (int i = 0; i < PIECES; i++) atomic_store(&p->piece[i].is, -1);
    pthread_create(&sends, NULL, phone, p);
}
void phone_ended(const char *why) { (void)why; }

static int64_t leaves;
static int turn(void) {
    static int told;
    if (!told++) puts(film_shown());
    return tgc_mono_ms() > leaves ? SCREEN_SONGS : -1;
}

int main(int argc, char **argv) {
    static const char *nowhere = "/nowhere";
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "film")) _exit(film_main(atoi(argv[2]), atoll(argv[3]), argv[4]));
    phase = BT_CONNECTED;
    player_start(&nowhere, 1, 50);
    if (!strcmp(argv[1], "show")) {
        char why[128];
        leaves = tgc_mono_ms() + atoi(argv[4]);
        const int next = film_show(argv[2], atoll(argv[3]) * 1000, turn, why);
        printf("%d %s\n", next, why);
    } else {
        const int fd = shared();
        if (ftruncate(fd, sizeof(film_link)) < 0) return 2;
        film_link *l = mmap(NULL, sizeof *l, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        l->state = FILM_PLAYING;
        player_film(l);
        film_main(fd, atoll(argv[2]) * 1000, argv[1]);
        if (l->why[0]) puts(l->why);
    }
    fflush(stdout);
    _exit(0);
}
