// SPDX-License-Identifier: AGPL-3.0-or-later
/* N3 film sound: MP3 through the songs' decoder and AAC through the libavcodec 56 (FFmpeg n2.5)
 * already on the N3, since this firmware has no libAACdec.so. Loaded with dlopen so the program
 * keeps no link dependency on it; FFmpeg's 2.5 struct offsets are checked against the headers. */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "film_sound.h"
#include "mp3dec.h"

#define AAC_FRAMES 2048
#define AAC_CHANNELS 8
#define AAC_OUT (AAC_FRAMES * AAC_CHANNELS)

/* Fields of the N3's libavcodec 56.13.100 (checked in its disassembly): AVCodecContext has 24
 * extra bytes before extradata, so its audio fields sit at 0x1e8/0x1ec; AVFrame matches FFmpeg
 * n2.5. Its AVPacket is larger and has data at 0x18 and size at 0x2c. */
#define CTX_EXTRADATA 144
#define CTX_EXTRADATA_SIZE 152
#define CTX_CHANNELS 492
#define CTX_SAMPLE_RATE 488
#define FRAME_DATA 0
#define FRAME_NB_SAMPLES 112
#define FRAME_FORMAT 116
#define FRAME_CHANNELS 620
#define FRAME_SAMPLE_RATE 452
#define PKT_DATA 24
#define PKT_SIZE 44
#define PKT_SIZE_BYTES 160

enum { SAMPLE_U8 = 0, SAMPLE_S16 = 1, SAMPLE_S32 = 2, SAMPLE_FLT = 3, SAMPLE_DBL = 4,
       SAMPLE_U8P = 5, SAMPLE_S16P = 6, SAMPLE_S32P = 7, SAMPLE_FLTP = 8, SAMPLE_DBLP = 9 };

static struct {
    void *so_codec, *so_util;
    void *(*find_decoder_by_name)(const char *);
    void *(*alloc_context3)(const void *);
    int (*open2)(void *, const void *, void **);
    int (*close)(void *);
    void (*free_context)(void **);
    int (*decode_audio4)(void *, void *, int *, void *);
    void (*init_packet)(void *);
    void (*flush_buffers)(void *);
    void (*register_all)(void);
    void *(*frame_alloc)(void);
    void (*frame_free)(void **);
    void (*frame_unref)(void *);
    void *(*mallocz)(size_t);
    void (*av_free)(void *);
    void *ctx, *frame, *extradata;
    int opened, rate, channels;
} a;
static ma_dr_mp3dec mp3;
static int mp3_open;
static int16_t out[AAC_OUT];

static int load_aac(void) {
    if (a.so_codec) return 0;
    a.so_codec = dlopen("libavcodec.so", RTLD_NOW | RTLD_LOCAL);
    a.so_util = dlopen("libavutil.so", RTLD_NOW | RTLD_LOCAL);
    if (!a.so_codec || !a.so_util) return -1;
#define SYM(var, so, name) if (!(*(void **)&a.var = dlsym(a.so, name))) return -1
    SYM(find_decoder_by_name, so_codec, "avcodec_find_decoder_by_name");
    SYM(alloc_context3, so_codec, "avcodec_alloc_context3");
    SYM(open2, so_codec, "avcodec_open2");
    SYM(close, so_codec, "avcodec_close");
    SYM(free_context, so_codec, "avcodec_free_context");
    SYM(decode_audio4, so_codec, "avcodec_decode_audio4");
    SYM(init_packet, so_codec, "av_init_packet");
    SYM(flush_buffers, so_codec, "avcodec_flush_buffers");
    SYM(register_all, so_codec, "avcodec_register_all");
    SYM(frame_alloc, so_util, "av_frame_alloc");
    SYM(frame_free, so_util, "av_frame_free");
    SYM(frame_unref, so_util, "av_frame_unref");
    SYM(mallocz, so_util, "av_mallocz");
    SYM(av_free, so_util, "av_free");
#undef SYM
    if (a.register_all) a.register_all();
    return 0;
}

/* AudioSpecificConfig: sampling frequency and channel count, for contexts that need them set */
static void asc_info(const uint8_t *p, size_t n, int *rate, int *channels) {
    static const int rates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
    static const int chans[] = { 0, 1, 2, 3, 4, 5, 6, 8 };
    int bit = 0, obj = 0, idx = 0, ch = 0;
#define READ(bits, dst) do { int _n = (bits); unsigned _v = 0; while (_n-- > 0) { if ((size_t)(bit >> 3) < n) _v = _v << 1 | (p[bit >> 3] >> (7 - (bit & 7)) & 1); bit++; } dst = (int)_v; } while (0)
    READ(5, obj);
    if (obj == 31) { int ext; READ(6, ext); obj = 32 + ext; }
    READ(4, idx);
    if (idx == 15) { int r; READ(24, r); *rate = r; }
    else if (idx >= 0 && idx < (int)(sizeof rates / sizeof rates[0])) *rate = rates[idx];
    READ(4, ch);
    *channels = ch > 0 && ch < (int)(sizeof chans / sizeof chans[0]) ? chans[ch] : 2;
#undef READ
    (void)obj;
}

int film_sound_open(const film_track *t) {
    film_sound_close();
    if (t->codec == CODEC_MP3) {
        ma_dr_mp3dec_init(&mp3);
        mp3_open = 1;
        return 0;
    }
    if (t->codec != CODEC_AAC || load_aac() < 0) return -1;
    void *codec = a.find_decoder_by_name("aac");
    if (!codec) return -1;
    a.ctx = a.alloc_context3(codec);
    if (!a.ctx) return -1;
    int rate = 48000, channels = 2;
    if (t->config && t->config_n) asc_info(t->config, t->config_n, &rate, &channels);
    a.extradata = a.mallocz((size_t)t->config_n + 32);
    if (!a.extradata) { a.free_context(&a.ctx); return -1; }
    if (t->config_n && t->config) memcpy(a.extradata, t->config, t->config_n);
    memcpy((char *)a.ctx + CTX_EXTRADATA, &a.extradata, sizeof(void *));
    int size = (int)t->config_n;
    memcpy((char *)a.ctx + CTX_EXTRADATA_SIZE, &size, sizeof(int));
    memcpy((char *)a.ctx + CTX_CHANNELS, &channels, sizeof(int));
    memcpy((char *)a.ctx + CTX_SAMPLE_RATE, &rate, sizeof(int));
    if (a.open2(a.ctx, codec, NULL) < 0) { film_sound_close(); return -1; }
    a.frame = a.frame_alloc();
    if (!a.frame) { film_sound_close(); return -1; }
    a.opened = 1;
    a.rate = rate; a.channels = channels;
    return 0;
}

static int16_t clipf(float v) {
    if (v > 32767.f) return 32767;
    if (v < -32768.f) return -32768;
    return (int16_t)lrintf(v);
}

static float sample(const void *frame, int fmt, int ch, int i, int channels) {
    const uint8_t *base = *(const uint8_t *const *)((const uint8_t *)frame + FRAME_DATA + ch * 8);
    if (!base) return 0;
    switch (fmt) {
    case SAMPLE_FLTP: return ((const float *)base)[i];
    case SAMPLE_S16P: return (float)((const int16_t *)base)[i];
    case SAMPLE_S32P: return (float)((const int32_t *)base)[i] / 2147483648.f;
    case SAMPLE_U8P: return ((const uint8_t *)base)[i] / 128.f - 1.f;
    case SAMPLE_DBLP: return (float)((const double *)base)[i];
    case SAMPLE_FLT: return ((const float *)base)[i * channels + ch];
    case SAMPLE_S16: return (float)((const int16_t *)base)[i * channels + ch];
    case SAMPLE_S32: return (float)((const int32_t *)base)[i * channels + ch] / 2147483648.f;
    case SAMPLE_U8: return ((const uint8_t *)base)[i * channels + ch] / 128.f - 1.f;
    default: return (float)((const int16_t *)base)[i * channels + ch];
    }
}

int film_sound_decode(const uint8_t *p, size_t n, const int16_t **pcm, int *rate) {
    *pcm = out;
    if (mp3_open) {
        ma_dr_mp3dec_frame_info info;
        const int frames = ma_dr_mp3dec_decode_frame(&mp3, p, (int)n, out, &info);
        *rate = info.hz;
        if (info.channels == 1)
            for (int i = frames - 1; i >= 0; i--) out[2 * i] = out[2 * i + 1] = out[i];
        return info.channels < 1 || info.channels > 2 ? 0 : frames;
    }
    if (!a.opened) return 0;
    uint8_t pkt[PKT_SIZE_BYTES];
    memset(pkt, 0, sizeof pkt);
    a.init_packet(pkt);
    const uint8_t *data = p;
    int size = (int)n;
    memcpy(pkt + PKT_DATA, &data, sizeof data);
    memcpy(pkt + PKT_SIZE, &size, sizeof size);
    int got = 0;
    const int r = a.decode_audio4(a.ctx, a.frame, &got, pkt);
    if (r < 0 || !got) return 0;
    const int frames = *(const int *)((const uint8_t *)a.frame + FRAME_NB_SAMPLES);
    const int fmt = *(const int *)((const uint8_t *)a.frame + FRAME_FORMAT);
    int channels = *(const int *)((const uint8_t *)a.frame + FRAME_CHANNELS);
    if (channels <= 0 || channels > AAC_CHANNELS) channels = a.channels > 0 ? a.channels : 2;
    int sr = *(const int *)((const uint8_t *)a.frame + FRAME_SAMPLE_RATE);
    if (sr <= 0) sr = a.rate > 0 ? a.rate : 48000;
    *rate = sr;
    if (frames <= 0 || frames > AAC_FRAMES || channels <= 0) { a.frame_unref(a.frame); return 0; }
    for (int i = 0; i < frames; i++) {
        float l, rch;
        if (channels == 1) {
            l = rch = sample(a.frame, fmt, 0, i, 1) * 32767.f;
        } else if (channels == 6) {     /* FL FR FC LFE BL BR */
            const float fl = sample(a.frame, fmt, 0, i, channels), fr = sample(a.frame, fmt, 1, i, channels);
            const float fc = sample(a.frame, fmt, 2, i, channels), bl = sample(a.frame, fmt, 4, i, channels), br = sample(a.frame, fmt, 5, i, channels);
            l = (fl + 0.7071f * fc + 0.7071f * bl) * 32767.f;
            rch = (fr + 0.7071f * fc + 0.7071f * br) * 32767.f;
        } else {
            l = sample(a.frame, fmt, 0, i, channels) * 32767.f;
            rch = sample(a.frame, fmt, 1, i, channels) * 32767.f;
        }
        out[2 * i] = clipf(l);
        out[2 * i + 1] = clipf(rch);
    }
    a.frame_unref(a.frame);
    return frames;
}

void film_sound_jump(void) {
    if (mp3_open) ma_dr_mp3dec_init(&mp3);
    else if (a.opened && a.flush_buffers) a.flush_buffers(a.ctx);
}

void film_sound_close(void) {
    if (a.frame) { a.frame_free(&a.frame); }
    if (a.ctx) { if (a.opened && a.close) a.close(a.ctx); a.free_context(&a.ctx); }
    if (a.extradata) { a.av_free(a.extradata); a.extradata = NULL; }
    a.opened = 0;
    mp3_open = 0;
}
