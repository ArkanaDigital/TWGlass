// SPDX-License-Identifier: AGPL-3.0-or-later
/* N3: the session owns the screen and its canvas. Only the receiver child writes NV12. */
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "film_decoder.h"
#include "fpvos_view_internal.h"
#include "music.h"
#include "music_shm.h"
#include "tg_avatar_contract.h"
#include "tg_music_contract.h"
#include "video_out.h"

struct fpvos_video_out {
    music_shm *screen;
    int w, h, started;
    uint64_t progress, last;
    _Atomic uint32_t decoded, pushed, skipped, errors;
};

void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int fail(fpvos_video_out *v, const char *why) {
    if (v) v->errors++;
    say("N3 video: %s", why);
    g_stop = 1;
    return -1;
}

static int shown(const music_shm *s) {
    return music_get(&s->state) == MUSIC_SHOWN && !music_get(&s->closed) &&
           s->magic == MUSIC_UI_MAGIC && s->version == MUSIC_SHM_VERSION &&
           s->owner > 1 && s->owner == getppid() && s->film == 1 &&
           !s->x && !s->y && s->w == MUSIC_PANEL_W && s->h == MUSIC_PANEL_H;
}

static int supported(int codec, int w, int h) {
    return codec == FPVOS_CODEC_HEVC && ((w == 1280 && h == 720) || (w == PANEL_W && h == PANEL_H));
}

/* ml_pics prefixes the first key picture with VPS, SPS and PPS, in that order.
 * film_size reads the SPS only. */
static int first_picture(const uint8_t *au, size_t n) {
    int expected = 32;
    for (size_t i = 0; i + 5 < n; i++) {
        if (au[i] || au[i + 1] || au[i + 2] != 1) continue;
        const int type = (au[i + 3] >> 1) & 63;
        if (type < 32) return expected == 35;
        if (type == expected && expected < 35) expected++;
    }
    return 0;
}

void fpvos_video_close(fpvos_video_out *v) {
    if (v && v->screen) munmap(v->screen, sizeof *v->screen);
    if (v) v->screen = NULL;
}

fpvos_video_out *fpvos_video_open(int codec, int w, int h, int hide_gui) {
    static fpvos_video_out v;
    (void)hide_gui;
    if (g_stop) return NULL;
    if (v.screen || v.started || !supported(codec, w, h)) {
        fail(&v, "unsupported or busy decoder");
        return NULL;
    }
    const int fd = open(TG_N3_UI_SHM, O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    if (fd >= 0) {
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == sizeof(music_shm)) {
            void *p = mmap(NULL, sizeof(music_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) v.screen = p;
        }
        close(fd);
    }
    if (!v.screen || !shown(v.screen)) {
        fpvos_video_close(&v);
        fail(&v, "session screen unavailable");
        return NULL;
    }
    v.w = w;
    v.h = h;
    return &v;
}

fpvos_video_out *fpvos_video_again(fpvos_video_out *v, int codec, int w, int h, int hide_gui) {
    (void)hide_gui;
    /* The first key picture can correct the guessed size. Once open, only exiting
     * releases the decoder. A NULL result tells ml-link to report the new size. */
    if (!v || v->started || !supported(codec, w, h)) {
        fpvos_video_close(v);
        fail(v, "picture size changed, restart required");
        return NULL;
    }
    v->w = w;
    v->h = h;
    return v;
}

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

static int present(fpvos_video_out *v, const film_frame *f) {
    const film_picture *p = &f->p;
    if (!p->luma || !p->chroma || p->w != v->w || p->h != v->h || p->stride < v->w || p->turn)
        return fail(v, "unexpected decoder output");
    music_shm *s = v->screen;
    const uint32_t seq = music_get(&s->picture);
    const uint64_t tag = (uint64_t)f->tag;
    if (music_get(&s->taken) != seq || tag <= v->last || now_us() - tag > TG_AVATAR_SAMPLE_AGE_MS * 1000u) {
        v->skipped++;
        return 0;
    }
    film_picture_rows(p, 0, MUSIC_PANEL_H, s->pixels, s->pixels + MUSIC_STRIDE * MUSIC_PANEL_H, MUSIC_STRIDE);
    if (g_stop || !shown(s)) return fail(v, "session screen closed");
    music_set(&s->picture, seq + 1);
    music_wake(&s->changes);
    v->last = tag;
    v->progress = now_us();
    v->pushed++;
    return 0;
}

int fpvos_video_submit_au(fpvos_video_out *v, const uint8_t *au, size_t len, uint64_t pts) {
    if (g_stop) return -1;
    if (!v || !v->screen || !shown(v->screen)) return fail(v, "session screen closed");
    if (!au || !len || !pts) return fail(v, "invalid access unit");
    const char *why;
    int w = v->w, h = v->h;
    const int size = film_size(CODEC_H265, au, len, &w, &h, &why);
    if (size < 0 || (!v->started && (!size || !first_picture(au, len))) || w != v->w || h != v->h)
        return fail(v, "missing or incompatible HEVC parameters");
    if (!v->started) {
        if (decoder_open(CODEC_H265, au, len, 0, &why)) return fail(v, why);
        v->started = 1;
        decoder_size(&w, &h);
        if (w != v->w || h != v->h) return fail(v, "unexpected decoder size");
        film_picture_fit(w, h, w, h, FILM_WHOLE);
        v->progress = now_us();
    }
    const int fed = decoder_feed(au, len, (int64_t)pts);
    if (fed < 0) return fail(v, "decoder stopped");
    if (!fed) v->errors++;

    /* One decoder pool, no queue of old pictures and no waits for the viewer. */
    film_frame latest = {0}, f;
    for (int i = 0; i < TG_AVATAR_N3_DECODER_FRAMES && decoder_take(&f); i++) {
        v->decoded++;
        if (latest.frame) {
            v->skipped++;
            if (f.tag <= latest.tag) { decoder_give(&f); continue; }
            decoder_give(&latest);
        }
        latest = f;
    }
    if (latest.frame) {
        const int result = present(v, &latest);
        decoder_give(&latest);
        if (result < 0) return result;
    }
    if (now_us() - v->progress > TG_AVATAR_VIDEO_REPORT_MS * 1000u) return fail(v, "no fresh pictures");
    return fed ? 0 : -2;
}

void fpvos_video_stats(const fpvos_video_out *v, uint32_t *decoded, uint32_t *pushed, uint32_t *skipped, uint32_t *errors) {
    if (!v) return;
    if (decoded) *decoded = v->decoded;
    if (pushed) *pushed = v->pushed;
    if (skipped) *skipped = v->skipped;
    if (errors) *errors = v->errors;
}

/* No panel control or refresh measurements on the N3 screen. */
void fpvos_video_show_ui(fpvos_video_out *v, int show) { (void)v; (void)show; }
void fpvos_video_pace(fpvos_video_out *v) { (void)v; }
void fpvos_video_first(void) {}
int fpvos_video_paced(fpvos_video_out *v) { (void)v; return -1; }
void fpvos_video_stays(fpvos_video_out *v, uint32_t n[5]) { (void)v; memset(n, 0, 5 * sizeof *n); }
void fpvos_video_handover(fpvos_video_out *v, uint32_t n[3]) { (void)v; memset(n, 0, 3 * sizeof *n); }
int fpvos_video_follow(fpvos_video_out *v, unsigned fps) { (void)v; (void)fps; return -1; }
void fpvos_video_captured(fpvos_video_out *v, uint64_t pts, uint64_t capture) { (void)v; (void)pts; (void)capture; }
int fpvos_video_panel_reset(void) { return -1; }
int fpvos_video_timing(fpvos_video_out *v, uint64_t *pts, uint32_t *decoder, uint32_t *panel) {
    (void)v; (void)pts; (void)decoder; (void)panel;
    return 0;
}
