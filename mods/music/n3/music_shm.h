// SPDX-License-Identifier: AGPL-3.0-or-later
/* The two RAM files the Music program shares with mod_music_view inside dji_glasses: the UI canvas
 * over the stock UI (or over a cleared layer during a film), and the film's 1920x1080 NV12 frame
 * for the display's video layer. Writers fill the pixels, then bump seq with release ordering. */
#ifndef MUSIC_SHM_H
#define MUSIC_SHM_H

#include <stdint.h>

#define MUSIC_UI_MAGIC 0x4d554933u      /* "3IUM" */
#define MUSIC_VIDEO_MAGIC 0x4d564933u   /* "3IVM" */
#define MUSIC_SHM_VERSION 1u
#define MUSIC_PANEL_W 1920
#define MUSIC_PANEL_H 1080
#define MUSIC_STRIDE 2048
#define MUSIC_FRAME_BYTES (MUSIC_STRIDE * MUSIC_PANEL_H * 3 / 2)

/* active: 0 closed, 1 a card/bar over the stock UI, 2 a film (UI layer cleared, video layer shown). */
typedef struct {
    uint32_t magic, version;
    volatile uint32_t seq;
    volatile uint32_t active;
    int32_t x, y, w, h;             /* where the canvas may have pixels */
    volatile uint32_t film;         /* 1: the video file belongs to this UI */
    volatile uint32_t ovl_top, ovl_bottom;     /* rows of the canvas that a film's bar/subtitles use */
    uint32_t pad[4];
    uint32_t canvas[MUSIC_PANEL_W * MUSIC_PANEL_H];
} music_ui_shm;

typedef struct {
    uint32_t magic, version;
    volatile uint32_t seq;
    volatile uint32_t active;
    uint32_t width, height, stride;
    uint32_t pad[4];
    uint8_t data[MUSIC_FRAME_BYTES];
} music_video_shm;

_Static_assert(sizeof(music_video_shm) > MUSIC_FRAME_BYTES, "video frame fits");

#endif /* MUSIC_SHM_H */
