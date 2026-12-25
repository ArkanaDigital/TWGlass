// SPDX-License-Identifier: AGPL-3.0-or-later
#include <dlfcn.h>
#include <stdlib.h>

#include "film_sound.h"
#include "mp3dec.h"

/* Android's libAACdec.so, which is Fraunhofer's FDK AAC: names, numbers and the start of its CStreamInfo as in its
 * aacdecoder_lib.h (https://android.googlesource.com/platform/external/aac) */
enum { AAC_RAW = 0, AAC_MOST_CHANNELS = 0x12, AAC_CONCEAL = 0x100, AAC_BY_NOISE = 1, AAC_NEW_START = 4 };
#define AAC_FRAMES 2048
#define CHANNELS 8

#define AAC(X) \
    X(void *, Open, (int transport, unsigned layers)) \
    X(int, ConfigRaw, (void *, uint8_t **, const unsigned *)) \
    X(int, SetParam, (void *, int what, int value)) \
    X(int, Fill, (void *, uint8_t **, const unsigned *, unsigned *left)) \
    X(int, DecodeFrame, (void *, int16_t *, int samples, unsigned flags)) \
    X(const int *, GetStreamInfo, (void *)) \
    X(void, Close, (void *))
#define DECLARE(type, name, args) static type (*aac##name) args;
AAC(DECLARE)

static void *aac;
static ma_dr_mp3dec mp3;
static int mp3_open, fresh;
static int16_t out[AAC_FRAMES * CHANNELS];

static int load(void) {
    static void *so;
    const char *test = getenv("TG_FILM_AAC");       /* on another machine: its build of the same library */
    if (so) return 0;
    if (!(so = dlopen(test ? test : "libAACdec.so", RTLD_NOW))) return -1;
#define LOAD(type, name, args) if (!(aac##name = (type (*) args)dlsym(so, "aacDecoder_" #name))) { so = NULL; return -1; }
    AAC(LOAD)
    return 0;
}

int film_sound_open(const film_track *t) {
    film_sound_close();
    fresh = 1;
    if (t->codec == CODEC_MP3) {
        ma_dr_mp3dec_init(&mp3);
        mp3_open = 1;
        return 0;
    }
    if (t->codec != CODEC_AAC || load() < 0 || !(aac = aacOpen(AAC_RAW, 1))) return -1;
    uint8_t *config = t->config;
    const unsigned n = (unsigned)t->config_n;
    /* its usual way to cover a damaged frame looks one ahead: the sound would come a frame late */
    if (aacConfigRaw(aac, &config, &n) == 0 && aacSetParam(aac, AAC_MOST_CHANNELS, 2) == 0 && aacSetParam(aac, AAC_CONCEAL, AAC_BY_NOISE) == 0) return 0;
    film_sound_close();
    return -1;
}

static int stereo(int frames, int channels) {
    for (int i = frames - 1; channels == 1 && i >= 0; i--) out[2 * i] = out[2 * i + 1] = out[i];
    return channels < 1 || channels > 2 ? 0 : frames;
}

int film_sound_decode(const uint8_t *p, size_t n, const int16_t **pcm, int *rate) {
    *pcm = out;
    if (mp3_open) {
        ma_dr_mp3dec_frame_info info;
        const int frames = ma_dr_mp3dec_decode_frame(&mp3, p, (int)n, out, &info);
        *rate = info.hz;
        return stereo(frames, info.channels);
    }
    if (!aac) return 0;
    uint8_t *from = (uint8_t *)p;
    unsigned size = (unsigned)n, left = size;
    if (aacFill(aac, &from, &size, &left) || aacDecodeFrame(aac, out, AAC_FRAMES * CHANNELS, fresh ? AAC_NEW_START : 0)) return 0;
    fresh = 0;
    const int *info = aacGetStreamInfo(aac);
    *rate = info[0];
    return stereo(info[1], info[2]);
}

void film_sound_jump(void) {
    fresh = 1;
    if (mp3_open) ma_dr_mp3dec_init(&mp3);
}

void film_sound_close(void) {
    if (aac) aacClose(aac);
    aac = NULL;
    mp3_open = 0;
}
