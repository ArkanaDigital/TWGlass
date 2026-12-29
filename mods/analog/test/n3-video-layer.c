// SPDX-License-Identifier: AGPL-3.0-or-later
// The N3's whole presenter (sdr_view.c comes before this file) with HDZero's writer and a copy of the
// analog receiver's beside it, and a display that only takes notes. The picture belongs on the video
// layer, below a UI layer that is clear but for the menu, the HUD and the top bar. Without that layer
// it is painted on the UI layer.
#include <assert.h>
#include <math.h>
#include <sys/ioctl.h>
#include "../../hdzero/n3/display.h"

enum { MID = SV_FRAME_H / 2 * SV_FRAME_W + SV_FRAME_W / 2, MENU_X = 100, MENU_Y = 900, MENU = 60 };
#define DJI 0xff00ff00u

static uint32_t *ui[2];              /* DJI's two buffers, in turn on display */
static volatile int front, taken, keeps, menu;
static volatile int held, mapped;    /* the layer, and pieces of picture memory */
static volatile unsigned pushed, asked, drawn;  /* pictures there, tries to get it, draws of the UI layer */
static vp_frame_t *volatile shown;   /* on the video layer */
static int (*returned)(void *, int8_t, void *, void *);
static void (*pre_push)(void);
static const uint8_t *volatile lent;  /* the picture that the PC mirror copies */

/* DJI's menus over the picture, as input-guard has them */
static volatile int over, own_dvr, dji, rec_s = -1;
void odji_ui_over_video(int on, int dvr) { over = on; own_dvr = dvr; }
int odji_ui_shown(void) { return dji; }
int odji_ui_theirs(void) { return dji; }
int odji_ui_recording_s(void) { return rec_s; }

void *odji_display_hook_get_handle(void) { return ui; }
uint32_t *odji_display_hook_get_active_surface(void) { return ui[front]; }
int odji_display_hook_repush(void) { return 0; }
void odji_display_hook_set_sdr_pre_push(void (*f)(void)) { pre_push = f; }
int odji_display_hook_push_flip(void (*draw)(uint32_t *, int, void *), void *arg)
{
    draw(ui[!front], 1, arg);
    front = !front;
    drawn++;
    return 0;
}
int odji_display_hook_push_direct(int plane, void *frame, const uint8_t *px, int w, int h, int stride)
{
    vp_frame_t *last = shown, *f = frame;
    assert(held && plane == VP_PLANE && f != last);
    if (!f) return 0;           /* the layer goes away */
    assert(px == f->mem && f->format == VP_NV12 && f->stride == (unsigned)stride && stride % 256 == 0 && stride >= w);
    assert(f->width == (unsigned)w && f->height == (unsigned)h && f->uv_offset == (unsigned)(stride * h));
    /* Every picture sent here has one shade: two of them would be a torn one. */
    assert(px[0] == px[h / 2 * stride] && px[0] == px[stride * (h - 1) + w - 1] && px != lent);
    shown = f;
    pushed++;
    if (last && !keeps) returned(ui, VP_PLANE, last, NULL);
    return 0;
}
const uint8_t *odji_display_hook_held(void) { return lent; }
int duss_hal_display_aquire_plane(void *d, uint32_t type, int8_t *plane)
{
    assert(d == ui && type == 6 && *plane == VP_PLANE && !held);
    asked++;
    if (taken) return -1;
    return held = 1, 0;
}
int duss_hal_display_release_plane(void *d, int8_t plane)
{
    assert(d == ui && plane == VP_PLANE && held && mapped);
    shown = NULL;
    return held = 0;
}
int duss_hal_display_plane_blending_set(void *d, int8_t plane, vp_blend_t *b)
{
    return !(d == ui && plane == VP_PLANE && b->enable && b->alpha == 255 && b->x == (SV_FRAME_W - g_vp.w) / 2 && b->y == (SV_FRAME_H - g_vp.h) / 2);
}
int duss_hal_display_register_frame_cycle_callback(void *d, int8_t plane, int (*cb)(void *, int8_t, void *, void *), void *user)
{
    returned = cb;
    return d != ui || plane != VP_PLANE || user;
}
int duss_hal_mem_sync(void *mem, uint32_t to_device) { return !mem || to_device != 1; }
int fb_mem_init(void) { return mapped++, 0; }
int fb_mem_deinit(void) { return mapped--, 0; }
void *fb_mem_alloc(void *ion, uint32_t size, uint32_t flags, void **mem)
{
    assert(!ion && size == (uint32_t)(VP_PITCH(g_vp.w) * g_vp.h * 3 / 2) && !flags);
    mapped++;
    return *mem = calloc(1, size);
}
int fb_mem_free(void **mem)
{
    free(*mem);
    *mem = NULL;
    return mapped--, 0;
}

static uint32_t sheet[SV_FRAME_W * SV_FRAME_H];
static unsigned long menu_version(void) { return (unsigned long)menu; }
static int no_composite(uint32_t *fb, int stride) { (void)fb; (void)stride; return 0; }
static const uint32_t *menu_layer(int *y0, int *y1, const uint16_t **x0, const uint16_t **x1)
{
    static uint16_t from[SV_FRAME_H], to[SV_FRAME_H];
    for (int y = MENU_Y; y < MENU_Y + MENU; y++) {
        from[y] = MENU_X;
        to[y] = MENU_X + MENU;
    }
    *y0 = MENU_Y; *y1 = MENU_Y + MENU; *x0 = from; *x1 = to;
    return sheet;
}

static int near(double want, int got) { return fabs(floor(want + .5) - got) <= 1; }

/* Four pixels for one, and the same colour in the numbers this layer expects. */
static void colours(void)
{
    static uint8_t src[VP_SRC_W * VP_SRC_H * 3 / 2], dst[VP_LUMA * 3 / 2];
    unsigned seed = 1;
    for (size_t i = 0; i < sizeof src; i++) src[i] = (uint8_t)((seed = seed * 1664525u + 1013904223u) >> 24);
    memset(dst, 99, sizeof dst);
    vp_enlarge(dst, src);
    for (int y = 0; y < VP_H; y++) {
        for (int x = 0; x < VP_STRIDE; x++) {
            const uint8_t *uv = dst + VP_LUMA + y / 2 * VP_STRIDE + x / 2 * 2;
            if (x >= VP_W) {
                assert(dst[y * VP_STRIDE + x] == 99 && uv[0] == 99 && uv[1] == 99);
                continue;
            }
            const uint8_t *c = src + VP_SRC_W * VP_SRC_H + y / 4 * VP_SRC_W + x / 4 * 2;
            const double l = src[y / 2 * VP_SRC_W + x / 2], cb = c[0] - 128, cr = c[1] - 128;
            const double r = l + 1.402 * cr, g = l - .344136 * cb - .714136 * cr, b = l + 1.772 * cb;
            const double grey = .2126 * r + .7152 * g + .0722 * b, bt709 = 16 + grey * 219 / 255;
            assert(near(bt709 < 0 ? 0 : bt709 > 255 ? 255 : bt709, dst[y * VP_STRIDE + x]));
            assert(near(128 + (b - grey) / 1.8556 * 224 / 255, uv[0]) && near(128 + (r - grey) / 1.5748 * 224 / 255, uv[1]));
        }
    }
}

static hdz_n3_display_t writer;
static uint8_t shade;
static uint8_t next_shade(void) { return shade = (uint8_t)(shade == 200 ? 60 : shade + 20); }

static void hdzero(unsigned pause_us)
{
    static uint8_t px[VP_SRC_W * VP_SRC_H * 3 / 2];
    next_shade();
    memset(px, shade, VP_SRC_W * VP_SRC_H);
    memset(px + VP_SRC_W * VP_SRC_H, 128, VP_SRC_W * VP_SRC_H / 2);
    assert(!hdz_n3_frame(&writer, px, VP_SRC_W, VP_SRC_H));
    usleep(pause_us);
}

/* The analog receiver's side of the file, as in s2_sdr_daemon.c: shm3_begin, shm3_stage, shm3_commit */
static sdr_shm3_t *tv;
static unsigned tv_lines = 240, tv_fmt = SHM3_FMT_FIELD, tv_scaler, tv_flags = 1 | 1 << 15 | 1 << 16;    /* 4:3, HUD beside it */
static int tv_dbm = -50, tv_rec;
static uint32_t tv_bar;

static void tv_open(void)
{
    const int fd = open(N3_ANALOG_VIDEO, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !ftruncate(fd, sizeof *tv));
    tv = mmap(NULL, sizeof *tv, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(tv != MAP_FAILED);
    close(fd);
    tv->version = SDR_SHM3_VERSION;
    tv->hdr_size = offsetof(sdr_shm3_t, ovl);
    tv->nslots = SHM3_NSLOTS;
    tv->max_w = SHM3_MAX_W;
    tv->max_h = SHM3_MAX_H;
    tv->ovl_w = SHM3_OVL_W;
    tv->ovl_h = SHM3_OVL_H;
    tv->build_slot = 1;
}

static void tv_close(void)
{
    tv->mode = 0;
    tv->commit_seq++;
    hdz_wake(tv);
    munmap(tv, sizeof *tv);
    unlink(N3_ANALOG_VIDEO);
}

static void field(unsigned pause_us)
{
    static uint32_t gen;
    const unsigned s = sdr_shm3_next_slot(tv->active_slot), grey = 0xff000000u | next_shade() * 0x10101u;
    sdr_shm3_slot_t *sl = &tv->slot[s];
    __atomic_store_n(&sl->gen, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&sl->rows_ready, 0, __ATOMIC_SEQ_CST);
    sl->w = sl->stride = SHM3_MAX_W;
    sl->h = tv_lines;
    sl->frame_h = tv_fmt & SHM3_FMT_FIELD ? 2 * tv_lines : tv_lines;
    sl->fmt = tv_fmt | (tv_fmt & SHM3_FMT_FIELD && ++gen % 2 ? SHM3_FMT_PARITY : 0);
    __atomic_store_n(&sl->gen, gen += !(tv_fmt & SHM3_FMT_FIELD), __ATOMIC_SEQ_CST);
    __atomic_store_n(&tv->build_slot, s, __ATOMIC_RELEASE);
    for (unsigned strip = 1; strip <= 4; strip++) {
        for (unsigned i = (strip - 1) * tv_lines / 4 * SHM3_MAX_W; i < strip * tv_lines / 4 * SHM3_MAX_W; i++) tv->pixels[s][i] = grey;
        usleep(pause_us / 4);
        if (strip == 4) break;
        __atomic_store_n(&sl->rows_ready, strip * tv_lines / 4, __ATOMIC_RELEASE);
        hdz_wake(tv);
    }
    tv->ovl_gen++;
    for (unsigned i = 0; i < SHM3_OVL_W * SHM3_OVL_H; i++) tv->ovl[i] = tv_bar;
    tv->ovl_gen++;
    tv->mode = 1;
    tv->flags = tv_flags;
    tv->hud_meta = G3H_META_VALID_BIT | 1 << 9 | (unsigned)tv_rec << 10;
    tv->signal_db = tv_dbm;
    tv->scaler_mode = tv_scaler;
    tv->frame_ts_us = sl->ts_us = (uint64_t)sv_now_us();
    __atomic_store_n(&sl->rows_ready, tv_lines, __ATOMIC_RELEASE);
    __atomic_store_n(&tv->active_slot, s, __ATOMIC_RELEASE);
    __atomic_store_n(&tv->commit_seq, tv->commit_seq + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&tv->magic, SDR_SHM3_MAGIC, __ATOMIC_RELEASE);
    hdz_wake(tv);
}

static void (*picture)(unsigned pause_us) = hdzero;

/* The mirror takes its time with a picture: that one stays as it is, and the others go on. */
static void mirrored(void)
{
    const vp_frame_t *f = shown;
    const size_t n = f->y_bytes;
    uint8_t *before = malloc(n);
    lent = f->mem;
    memcpy(before, f->mem, n);
    const unsigned first = pushed;
    for (int i = 0; i < 60; i++) picture(16000);
    assert(pushed - first >= 45 && !memcmp(before, (const void *)lent, n));
    lent = NULL;
    free(before);
}

/* Pictures at the camera's pace until it is so, for four seconds at most. */
#define UNTIL(so) do { const long end = sv_now_ms() + 4000; while (!(so)) { assert(sv_now_ms() < end); picture(16000); } } while (0)

static int clear(int with_menu)
{
    const uint32_t *px = ui[front];
    for (int y = 0; y < SV_FRAME_H; y++)
        for (int x = 0; x < SV_FRAME_W; x++) {
            const int in = with_menu && y >= MENU_Y && y < MENU_Y + MENU && x >= MENU_X && x < MENU_X + MENU;
            /* Half see-through orange, in the display's terms: colour multiplied by alpha. */
            if (px[y * SV_FRAME_W + x] != (in ? 0x80804000u : 0)) return 0;
        }
    return 1;
}
static int painted(void) { return ui[front][MID] >> 24 == 255 && ui[front][MID] != DJI; }

/* What lies above an analog picture, and where that one is clear */
static int hud(void)
{
    unsigned n = 0;
    for (int y = 60; y < SV_FRAME_H; y++) for (int x = (SV_FRAME_W + VP_W) / 2; x < SV_FRAME_W; x++) n += ui[front][y * SV_FRAME_W + x] >> 24 > 0;
    return n > 2000;
}
static int above(int with_menu)
{
    const uint32_t *px = ui[front];
    for (int y = 0; y < SV_FRAME_H; y++)
        for (int x = (SV_FRAME_W - VP_W) / 2 + 1; x < MENU_X + MENU + VP_W / 2; x++) {
            const int in = with_menu && y >= MENU_Y && y < MENU_Y + MENU && x >= MENU_X && x < MENU_X + MENU;
            if (px[y * SV_FRAME_W + x] != (in ? 0x80804000u : y < 48 ? tv_bar : 0)) return 0;
        }
    return hud();
}
/* The REC sign beside a 4:3 picture's upper right corner */
static int rec_sign(void)
{
    unsigned n = 0;
    for (int y = 48; y < 48 + G3H_REC_H; y++) for (int x = 1660 - G3H_REC_W; x < 1660; x++) n += ui[front][y * SV_FRAME_W + x] >> 24 > 0;
    return n > 500;
}

/* A menu of DJI's is open: the layer above the picture is its own, and the video runs on. Then ours is back at once. */
static void dji_menu(void)
{
    UNTIL(over);
    dji = 1;
    for (int i = 0; i < 2; i++) for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) ui[i][k] = DJI;
    pre_push();
    menu ^= 1;
    const unsigned pictures = pushed, draws = drawn;
    for (int i = 0; i < 60; i++) picture(16000);
    assert(pushed - pictures >= 45 && drawn == draws && ui[front][0] == DJI && ui[front][MID] == DJI);
    menu ^= 1;
    for (int i = 0; i < 10; i++) picture(16000);
    assert(drawn == draws);
    dji = 0;
    picture(16000);
    UNTIL(drawn > draws && !ui[front][MID]);
}

static int size(int w, int h) { const vp_frame_t *f = shown; return f && f->width == (unsigned)w && f->height == (unsigned)h; }

static void analog(void)
{
    picture = field;
    tv_open();
    taken = 1;
    UNTIL(painted() && hud());
    taken = 0;
    UNTIL(size(1440, 1080) && above(0));
    /* Each field is a picture, and the layer above is drawn only when something in it changes. */
    unsigned before = pushed, draws = drawn;
    for (int i = 0; i < 60; i++) picture(16000);
    assert(pushed - before >= 45 && drawn == draws);
    mirrored();
    tv_dbm = -70;
    UNTIL(drawn > draws);
    tv_bar = 0xff204060u;
    UNTIL(above(0));
    tv_bar = 0;
    for (int i = 0; i < 1500; i++) picture(0);
    UNTIL(above(0));

    menu = 1;
    UNTIL(above(1));
    for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) ui[front][k] = DJI;
    pre_push();
    assert(above(1));
    menu = 0;
    UNTIL(above(0));
    dji_menu();
    UNTIL(above(0));

    /* DJI's recorder runs: our HUD says so. Our own recorder has the sign already, and DJI's must know of it. */
    assert(!rec_sign() && !own_dvr);
    rec_s = 65;
    UNTIL(rec_sign() && !own_dvr);
    rec_s = -1;
    UNTIL(!rec_sign());
    tv_rec = 1;
    UNTIL(rec_sign() && own_dvr);
    tv_rec = 0;
    UNTIL(!rec_sign() && !own_dvr);

    tv_lines = 288;                             /* PAL */
    before = pushed;
    UNTIL(pushed - before > 10 && size(1440, 1080));
    tv_flags &= ~1u;
    UNTIL(size(1920, 1080));
    tv_flags |= 1;
    tv_lines = 240;
    tv_scaler = SHM3_SCALER_NATIVE2X;
    UNTIL(size(1280, 960));
    tv_scaler = SHM3_SCALER_SMOOTH;
    UNTIL(size(1440, 1080) && above(0));

    tv_fmt = 0;                                 /* a whole frame, not a field */
    tv_lines = 480;
    UNTIL(painted() && hud());
    before = pushed;
    for (int i = 0; i < 10; i++) picture(16000);
    assert(pushed == before);
    tv_fmt = SHM3_FMT_FIELD;
    tv_lines = 240;
    UNTIL(pushed > before && above(0));

    keeps = 1;
    UNTIL(!held && painted());
    assert(!mapped && !over);
    keeps = 0;
    tv_close();
}

static int keys;
static void left(void)
{
    const struct sv_input_event press = { .type = 1, .code = TG_KEY_LEFT_CODE, .value = 1 };
    int unread = 1;
    assert(write(keys, &press, sizeof press) == sizeof press);
    UNTIL(!ioctl(keys, FIONREAD, &unread) && !unread);
    picture(16000);
}

/* LEFT opens the menu over live video, but not while one of Music's screens has the keys. */
static void buttons(void)
{
    close(open(SV_MUSIC_ON, O_CREAT | O_WRONLY, 0600));
    for (int i = 0; i < 10; i++) picture(16000);
    left();
    assert(access(SV_ANALOG_ON, F_OK));
    unlink(SV_MUSIC_ON);
    UNTIL((left(), !access(SV_ANALOG_ON, F_OK)));
    unlink(SV_ANALOG_ON);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    colours();
    assert(!mkfifo(SV_EV_PATHS[2], 0600) && (keys = open(SV_EV_PATHS[2], O_RDWR)) >= 0);
    for (int i = 0; i < 2; i++) {
        char name[256];
        snprintf(name, sizeof name, "%s/ion%d", argv[1], i);
        const int fd = open(name, O_RDWR | O_CREAT, 0600);
        assert(fd >= 0 && !ftruncate(fd, SV_FRAME_BYTES));
        ui[i] = mmap(NULL, SV_FRAME_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        assert(ui[i] != MAP_FAILED);
        for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) ui[i][k] = DJI;
    }
    for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) sheet[k] = 0x80ff8000u;
    g_menu_ver = menu_version;
    g_menu_composite = no_composite;
    g_menu_layer = menu_layer;
    g_menu_blend = odji_analog_menu_blend;

    /* DJI's live view has the layer for a while: painted meanwhile, and asked for once a second. */
    taken = 1;
    g_run = 1;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, sv_worker_main, NULL));
    UNTIL(painted());
    for (int i = 0; i < 40; i++) picture(16000);
    assert(!held && !mapped && !pushed && asked >= 1 && asked <= 4 && !over);
    taken = 0;
    UNTIL(pushed && clear(0));
    unsigned before = pushed;
    for (int i = 0; i < 60; i++) picture(16000);
    assert(pushed - before >= 45);
    mirrored();
    /* Faster than anyone can read them: none of these may be a torn one. */
    for (int i = 0; i < 2000; i++) picture(0);

    menu = 1;
    UNTIL(clear(1));
    for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) ui[front][k] = DJI; /* DJI's UI draws, then pushes */
    pre_push();
    assert(clear(1));
    menu = 0;
    UNTIL(clear(0));
    dji_menu();
    UNTIL(clear(0));
    buttons();

    /* A display that keeps every buffer: back to painting, and no more of it in this session. */
    keeps = 1;
    UNTIL(!held && painted());
    assert(!mapped);
    asked = 0;
    for (int i = 0; i < 80; i++) picture(16000);
    assert(!asked && painted());
    keeps = 0;

    for (int session = 0; session < 2; session++) {
        assert(!hdz_n3_close(&writer));
        for (int i = 0; i < 300 && (ui[front][MID] != DJI || mapped); i++) usleep(10000);
        assert(ui[front][MID] == DJI && !held && !mapped && !over);
        if (session) break;
        UNTIL(held && clear(0));
        /* A status screen comes once, and the menu opens and closes over it all the same. */
        usleep(2100000);
        for (int open = 1; open >= 0; open--) {
            menu = open;
            for (int i = 0; i < 300 && !clear(open); i++) usleep(10000);
            assert(clear(open));
        }
        /* So does one of DJI's. */
        dji = 1;
        usleep(100000);
        for (int k = 0; k < SV_FRAME_W * SV_FRAME_H; k++) ui[front][k] = DJI;
        usleep(400000);
        assert(ui[front][MID] == DJI);
        dji = 0;
        for (int i = 0; i < 300 && !clear(0); i++) usleep(10000);
        assert(clear(0));
        /* What changes beside it meanwhile, such as the goggles' battery, shows too. */
        writer.m->flags |= 32 | 64 | 1 << 15 | 1 << 16;
        writer.m->hud_meta = G3H_META_VALID_BIT;
        for (int i = 0; i < 300 && !hud(); i++) usleep(10000);
        assert(hud());
    }
    analog();
    for (int i = 0; i < 300 && ui[front][MID] != DJI; i++) usleep(10000);
    assert(ui[front][MID] == DJI && !held && !mapped);
    g_run = 0;
    pthread_join(thread, NULL);
    return 0;
}
