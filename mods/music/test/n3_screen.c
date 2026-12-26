// SPDX-License-Identifier: AGPL-3.0-or-later
// The Music program's screen on the N3, both sides of it. This process stands for DJI's UI, with
// display-hook and music_view.c inside and a thread that goes on drawing and pushing as DJI's does.
// The program is a process of its own with ui_n3.c, and is told by a letter what to do.
#define ODJI_DISPLAY_HOOK_TEST 1
#include "../../analog/n3/analog-n3/mods/mods/display-hook/display_hook.c"

#include "tgc.h"
#include "tg_music_contract.h"
/* The test runs in a folder of its own. */
#undef TG_N3_UI_SHM
#undef TG_N3_FLAG
#undef TG_N3_FONTS
#undef TG_N3_VIEW_LOG
#undef TG_PATH_INPUT_DIR
#define TG_N3_UI_SHM "screen"
#define TG_N3_FLAG "music-on"
#define TG_N3_FONTS "fonts"
#define TG_N3_VIEW_LOG "view.log"
#define TG_PATH_INPUT_DIR "input"
#define LIVE_FILES "live"
#include "../n3/music_view.c"
#include "../n3/ui_n3.c"
#include <assert.h>
#include <sys/wait.h>

enum { W = DH_FRAME_W, H = DH_FRAME_H, X0 = 300, Y0 = 640, CARD_W = 1100, CARD_H = 330, TOP = 850, BOTTOM = 1040, PICTURES = 60 };
typedef struct { uint8_t head[0x20]; void *mem; } frame_t;      /* where display-hook looks for the memory */
static frame_t frames[2];
static uint32_t px[2][W * H], seen[W * H];
static volatile int copy, taken, held, mapped, hurry, running = 1;
static volatile unsigned long draws, pictures, torn;
static void *last_picture;
static int (*returned)(void *, int8_t, void *, void *);

/* ---- the goggles' display ------------------------------------------------------------------------- */

static int display(void *h, int plane, void *buf)
{
    if (!plane) {
        if (copy) { memcpy(seen, px[buf == &frames[1]], sizeof seen); copy = 0; }
        return 0;
    }
    if (buf) {                                  /* each picture has one shade: two of them would be a torn one */
        const uint8_t *p = ((vp_frame_t *)buf)->mem;
        if (memcmp(p, p + 1, MUSIC_FRAME_BYTES - 1)) torn++;
        pictures++;
    }
    if (last_picture) returned(h, VP_PLANE, last_picture, NULL);
    last_picture = buf;
    return 0;
}
int duss_hal_display_aquire_plane(void *d, uint32_t type, int8_t *plane) { (void)d; (void)type; (void)plane; usleep(30000); return taken ? -1 : (held = 1, 0); }
int duss_hal_display_release_plane(void *d, int8_t plane) { (void)d; (void)plane; last_picture = NULL; return held = 0; }
int duss_hal_display_plane_blending_set(void *d, int8_t plane, vp_blend_t *b) { (void)d; (void)plane; return b->x || b->y; }
int duss_hal_display_register_frame_cycle_callback(void *d, int8_t plane, int (*cb)(void *, int8_t, void *, void *), void *user) { (void)d; (void)plane; (void)user; returned = cb; return 0; }
int duss_hal_mem_sync(void *mem, uint32_t flags) { (void)flags; return !mem; }
int fb_mem_init(void) { return mapped++, 0; }
int fb_mem_deinit(void) { return mapped--, 0; }
void *fb_mem_alloc(void *ion, uint32_t size, uint32_t flags, void **mem) { (void)ion; (void)flags; mapped++; return *mem = calloc(1, size); }
int fb_mem_free(void **mem) { free(*mem); *mem = NULL; return mapped--, 0; }

/* DJI's UI: always the same picture, so that every other one on the screen is ours. */
static uint32_t own(int x, int y) { return 0xff000000u | (uint32_t)(x * 7 + y * 13) * 2654435761u >> 8; }
static void *dji(void *arg)
{
    while (running) {
        const int back = g_last_buf == &frames[0];
        if (hurry) g_ew_begin_us = 0;           /* else it is held back under a film, and the two sides seldom meet */
        dh_ew_begin(px[back]);
        dh_ew_end(1);
        duss_hal_display_push_frame(frames, 0, &frames[back]);
        draws++;
        usleep(2000);
    }
    return arg;
}

/* ---- the program ---------------------------------------------------------------------------------- */

int ui_fonts_load(tg_ui *ui, const char *dir) { (void)ui; (void)dir; return 0; }       /* draw.c has them, but nothing is written here */
void ui_fonts_free(tg_ui *ui) { (void)ui; }

/* What it draws: clear, half clear and solid spots. The next version changes every fifth row. */
static uint32_t ink(int x, int y, int version)
{
    const uint32_t n = (uint32_t)(x / 9 * 31 + y * 17 + (y % 5 ? 0 : version * 101)) * 2654435761u;
    return n >> 30 ? (n & 0xffffffu) | (n >> 30 == 1 ? 0x60000000u : 0xff000000u) : 0;
}
static void shade(void *n, int y0, int y1, uint8_t *y, uint8_t *uv, int stride)
{
    assert(y0 == 0 && y1 == H && uv == y + stride * H && stride == MUSIC_STRIDE);
    memset(y, (int)((uintptr_t)n % 251), MUSIC_FRAME_BYTES);
}
static void program(int in, int out)
{
    tg_ui *ui = NULL;
    int film = 0;
    for (char c; read(in, &c, 1) == 1;) {
        char ok = 1;
        if (c == 'c') ok = (ui = tg_ui_open_popup_at("music", X0, Y0, CARD_W, CARD_H)) != NULL;
        else if (c == 'f') ok = film = (ui = tg_ui_open("music")) != NULL;
        else if (c == 'p')
            for (uintptr_t n = 1; n <= PICTURES; n++)      /* every other one is late: it has to wait for the last one's copy */
                tg_ui_present_over(ui, shade, (void *)n, TOP, BOTTOM, n % 2 ? tgc_mono_ms() + 10 : 0);
        else if (c == 'n') ok = tg_ui_key(ui, 50) == TG_UI_NONE;
        else if (c == 'e') ok = tg_ui_key(ui, 3000) == TG_UI_EXIT;
        else if (c == 'x') { tg_ui_close(ui); film = 0; }
        else {
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) tg_ui_pixels(ui)[y * W + x] = ink(x, y, c);
            ok = !(film ? tg_ui_present_over(ui, NULL, NULL, TOP, BOTTOM, 0) : tg_ui_present(ui));
        }
        if (write(out, &ok, 1) != 1) break;
    }
    _exit(0);
}
typedef struct { pid_t pid; int to, from; } player_t;
static player_t start(void)
{
    int in[2], out[2];
    assert(!pipe(in) && !pipe(out));
    const pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) { close(in[1]); close(out[0]); program(in[0], out[1]); }
    close(in[0]);
    close(out[1]);
    return (player_t){ pid, in[1], out[0] };
}
static void tell(player_t p, char what) { assert(write(p.to, &what, 1) == 1); }
static int says(player_t p) { char ok = 0; assert(read(p.from, &ok, 1) == 1); return ok; }

/* ---- what has to be seen -------------------------------------------------------------------------- */

/* `version` of the card or, over a clear layer, of the film's bar; 0: DJI's own screen. */
static int same(int film, int version)
{
    copy = 1;
    for (int ms = 0; copy; ms++) { if (ms > 1500) return 0; usleep(1000); }
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const int in = version && (film ? y >= TOP && y < BOTTOM : x >= X0 && x < X0 + CARD_W && y >= Y0 && y < Y0 + CARD_H);
        const uint32_t below = version && film ? 0 : own(x, y), top = in ? ink(x, y, version) : 0;
        if (seen[y * W + x] != (top >> 24 ? over(below, top) : below)) return 0;
    }
    return 1;
}
static void shows(int film, int version, const char *what)
{
    int tries = 0;
    while (!same(film, version)) if (++tries > 40) { fprintf(stderr, "not on the display: %s\n", what); exit(1); }
}
static void given_back(const char *what)
{
    shows(0, 0, what);
    /* no memory is kept, DJI's UI has its keys */
    for (int ms = 0; held || mapped || !access(TG_N3_UI_SHM, F_OK) || !access(TG_N3_FLAG, F_OK); ms++) { assert(ms < 2000); usleep(1000); }
}
/* What has gone to the display's UI layer beside DJI's own drawing. */
static unsigned long added(void)
{
    pthread_mutex_lock(&g_push_mtx);
    const unsigned long n = g_pushes - g_stock_pushes - g_ew_away;
    pthread_mutex_unlock(&g_push_mtx);
    return n;
}
static void stuck(int sig)
{
    char t[120];
    const int n = snprintf(t, sizeof t, "stuck: DJI's UI has drawn %lu times, %lu film pictures\n", draws, pictures);
    if (write(2, t, (size_t)n) < 0) {}
    signal(sig, SIG_DFL);
    _exit(1);
}

int main(void)
{
    mkdir(TG_N3_FONTS, 0755);
    player_t a = start(), b = start(), c = start();     /* before this process has threads */
    signal(SIGALRM, stuck);
    alarm(60);
    g_real = display;
    for (int i = 0; i < 2; i++) {
        frames[i].mem = px[i];
        g_buf_map[i] = (dh_buf_map_t){ &frames[i], px[i], i };
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) px[i][y * W + x] = own(x, y);
    }
    g_buf_map_cnt = 2;
    pthread_t ui;
    assert(!pthread_create(&ui, NULL, dji, NULL));
    tell(c, 'c'); assert(says(c));              /* it dies before the view has seen its screen */
    assert(!kill(c.pid, SIGKILL) && waitpid(c.pid, NULL, 0) == c.pid);
    g_run = 1;
    assert(!pthread_create(&g_thread, NULL, worker, NULL));
    given_back("DJI's screen after a program that nobody has seen");

    for (int i = 0; i < 3; i++) {
        tell(a, 'c'); assert(says(a));
        for (char v = 1; v < 4; v++) { tell(a, v); assert(says(a)); shows(0, v, "the card"); }
        const unsigned long before = added();
        usleep(300000);
        assert(added() == before);              /* a card that stands still is no work */
        tell(a, 'x'); assert(says(a));
        given_back("DJI's screen after the card");
    }
    for (int i = 0; i < 4; i++) {               /* the first version of this stopped here for good, DJI's UI with it */
        const unsigned long before = pictures;
        hurry = i < 3;
        tell(a, 'f'); assert(says(a));
        tell(a, 1); assert(says(a));
        shows(1, 1, "the film's bar");
        tell(a, 'p'); assert(says(a));
        assert(pictures - before >= PICTURES / 2 && !torn);
        shows(1, 1, "the film's bar over its pictures");
        if (!hurry) {                           /* paused: DJI's UI may rest, nobody sees what it draws */
            const unsigned long drawn = draws;
            const uint64_t t0 = now_us();
            usleep(600000);
            assert(draws - drawn <= 1 + (now_us() - t0) / 400000);
        }
        tell(a, 'x'); assert(says(a));
        given_back("DJI's screen after the film");
    }
    for (int i = 0; i < 2; i++) {               /* live video: DJI's has the layer for the pictures, sdr-view's its file */
        if (i) close(open("live", O_CREAT | O_WRONLY, 0600));
        else taken = 1;
        g_vp.retry_us = 0;
        tell(a, 'f'); assert(!says(a));
        given_back("DJI's screen after a film that was refused");
        taken = 0;
        unlink("live");
    }
    g_vp.retry_us = 0;                          /* analog or HDZero starts under a film: the film ends */
    tell(a, 'f'); assert(says(a));
    tell(a, 'n'); assert(says(a));
    tell(a, 'e');
    close(open("live", O_CREAT | O_WRONLY, 0600));
    assert(says(a));
    unlink("live");
    tell(a, 'x'); assert(says(a));
    given_back("DJI's screen after a film that live video has ended");

    for (int film = 0; film < 2; film++) {      /* the program dies in the middle */
        player_t p = film ? b : a;
        g_vp.retry_us = 0;
        tell(p, film ? 'f' : 'c'); assert(says(p));
        tell(p, 2); assert(says(p));
        shows(film, 2, "the screen of a program that is about to die");
        if (film) { tell(p, 'p'); usleep(100000); }
        assert(!kill(p.pid, SIGKILL) && waitpid(p.pid, NULL, 0) == p.pid);
        if (!film) {                            /* and the next screen opens before the view has noticed */
            tell(b, 'c'); assert(says(b));
            tell(b, 3); assert(says(b));
            shows(0, 3, "the next screen");
            usleep(2 * LOOKS_MS * 1000);
            assert(!access(TG_N3_FLAG, F_OK) && same(0, 3));
            tell(b, 'x'); assert(says(b));
        }
        given_back("DJI's screen after the program's death");
    }
    g_run = 0;
    pthread_join(g_thread, NULL);
    running = 0;
    pthread_join(ui, NULL);
    printf("DJI's UI has drawn %lu times, %lu film pictures\n", draws, pictures);
    return 0;
}
