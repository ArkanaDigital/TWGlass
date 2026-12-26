/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A film's file, MP4 or Matroska: what is in it, and its packets one after the other. */
#ifndef MUSIC_FILM_FILE_H
#define MUSIC_FILM_FILE_H

#include <stddef.h>
#include <stdint.h>

#define FILM_TRACKS 32
#define FILM_GOES_ON INT64_MIN      /* a packet's time: right after the one before it */

enum { TRACK_OTHER, TRACK_VIDEO, TRACK_SOUND, TRACK_TEXT };
enum { CODEC_OTHER, CODEC_H264, CODEC_H265, CODEC_AAC, CODEC_MP3, CODEC_PLAIN, CODEC_ASS, CODEC_TX3G };

typedef struct {
    int kind, codec;
    char format[24];                /* the file's own word for it */
    char language[4], name[48];     /* "eng"; both may be "" */
    int w, h;                       /* video: how it is to be seen, so with the shape of its pixels */
    int turn;                       /* video: by so many quarter turns to the right; phones store upright films lying */
    uint8_t *config;                /* AAC: its AudioSpecificConfig */
    size_t config_n;
} film_track;

typedef struct {
    int track, key;
    int64_t us, lasts;              /* when it is seen or heard; text: for how long, 0: until the next one */
    const uint8_t *data;            /* until the next call; video as a decoder takes it, with what a key picture needs */
    size_t size;
} film_packet;

typedef struct film_file film_file;

film_file *film_open(const char *path, const char **why);   /* NULL, and why: a sentence for the screen */
void film_close(film_file *f);
int film_tracks(const film_file *f, const film_track **t);
int64_t film_length(const film_file *f);                    /* microseconds, 0: not told */
void film_hear(film_file *f, int track);                    /* the one sound track whose packets come; -1: none */
int film_next(film_file *f, film_packet *p);                /* 0 at the end, -1 when the file is gone */
/* To the last key picture at or before `us`, or with `on` to the first one at or after it. Returns its time, -1 when
 * the file has no index. */
int64_t film_seek(film_file *f, int64_t us, int on);
void film_shape(film_file *f, float *bar, int n);           /* how much happens over the film, 0..1: its data rate */
int64_t film_peek(const char *path);                        /* the length alone, quickly */

/* Films in TG_MUSIC_PHONE are read from these pieces. `patience`: for how many ms one that is missing is waited for. */
struct film_pieces;
void film_from(struct film_pieces *p, int patience);
void film_patience(int ms);
int film_waits(void);                                       /* for how many ms that has been so just now */
#endif
