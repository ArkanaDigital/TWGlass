// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "tg_music_contract.h"
#undef TG_N3_UI_SHM
#define TG_N3_UI_SHM "session.shm"
#include "../n3/video.c"

volatile sig_atomic_t g_stop;

/* FFmpeg libx265's parameter sets for a black 1280x720 frame. The host decoder
 * only needs the slice header, it generates the NV12 itself. */
static const uint8_t first[] = {
    0,0,0,1,0x40,1,0x0c,1,0xff,0xff,1,0x60,0,0,3,0,0x90,0,0,3,0,0,3,0,0x5d,0x95,0x98,9,
    0,0,0,1,0x42,1,1,1,0x60,0,0,3,0,0x90,0,0,3,0,0,3,0,0x5d,0xa0,2,0x80,0x80,0x2d,0x16,
    0x59,0x59,0xa4,0x93,0x2b,0xc0,0x5a,2,0,0,3,0,2,0,0,3,0,2,0x10,
    0,0,0,1,0x44,1,0xc1,0x72,0xb4,0x62,0x40,0,0,0,1,0x28,1,0x80
};
static const uint8_t slice[] = { 0,0,1,2,1,0x80 };

static void refused(void) {
    assert(!fpvos_video_open(FPVOS_CODEC_HEVC, 1280, 720, 0) && g_stop);
    g_stop = 0;
}

int main(void) {
    int fd = open(TG_N3_UI_SHM, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    refused();
    assert(!ftruncate(fd, sizeof(music_shm)));
    music_shm *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(s != MAP_FAILED);
    close(fd);
    s->magic = MUSIC_UI_MAGIC;
    s->version = MUSIC_SHM_VERSION;
    s->owner = getppid();
    s->w = MUSIC_PANEL_W;
    s->h = MUSIC_PANEL_H;
    s->film = 1;
    refused();
    music_set(&s->state, MUSIC_SHOWN);
    s->owner = getpid(); refused(); s->owner = getppid();
    s->version++; refused(); s->version--;
    s->film = 0; refused(); s->film = 1;
    s->h--; refused(); s->h++;
    s->canvas[0] = 42;
    fpvos_video_out *v = fpvos_video_open(FPVOS_CODEC_HEVC, 1920, 1080, 0);
    assert(v && fpvos_video_again(v, FPVOS_CODEC_HEVC, 1280, 720, 0) == v);
    assert(fpvos_video_follow(v, 60) < 0 && fpvos_video_paced(v) < 0);
    assert(fpvos_video_submit_au(v, first + 28, sizeof first - 28, now_us()) < 0 && g_stop);
    g_stop = 0;
    const uint64_t t = now_us() - 10000;
    assert(!fpvos_video_submit_au(v, first, sizeof first, t - TG_AVATAR_SAMPLE_AGE_MS * 1000u));
    for (int i = 1; i <= 4; i++) assert(!fpvos_video_submit_au(v, slice, sizeof slice, t + i));
    assert(s->picture == 1 && s->changes == 1 && s->pixels[MUSIC_STRIDE * MUSIC_PANEL_H] == 128);
    s->pixels[0] = 255;
    assert(!fpvos_video_submit_au(v, slice, sizeof slice, t + 5));
    assert(s->picture == 1 && s->pixels[0] == 255);
    music_set(&s->taken, 1);
    assert(!fpvos_video_submit_au(v, slice, sizeof slice, t + 6));
    assert(s->picture == 2 && s->changes == 2 && s->canvas[0] == 42);
    uint32_t decoded, pushed, skipped;
    fpvos_video_stats(v, &decoded, &pushed, &skipped, NULL);
    assert(decoded == 4 && pushed == 2 && skipped == 2);
    music_set(&s->closed, 1);
    assert(fpvos_video_submit_au(v, slice, sizeof slice, t + 7) < 0 && g_stop);
    g_stop = 0;
    assert(!fpvos_video_again(v, FPVOS_CODEC_HEVC, 1920, 1080, 0) && g_stop);
    assert(s->picture == 2 && s->canvas[0] == 42);
    munmap(s, sizeof *s);
    unlink(TG_N3_UI_SHM);
    return 0;
}
