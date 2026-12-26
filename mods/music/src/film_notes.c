// SPDX-License-Identifier: AGPL-3.0-or-later
/* A file of lines in the mod's data folder: "<picture> <late> <subtitles>", then "<ms> <file name>" for each film that
 * was left before its end, the last one first. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "film_notes.h"
#include "song.h"
#include "tgc.h"

#define FILMS 50
#define TEXT_MAX (FILMS * 300)

static const char *file_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

void film_name(const char *path, char *out, size_t n) {
    song_name(path, out, n);
    if (strchr(out, ' ')) return;
    for (char *p = out; *p; p++) if (*p == '.' || *p == '_') *p = ' ';
}

void film_format(const char *is, char out[24]) {
    static const char *const known[][2] = { { "eac3", "E-AC-3" }, { "ec-3", "E-AC-3" }, { "ac3", "AC-3" }, { "ac-3", "AC-3" }, { "truehd", "TrueHD" },
        { "dts", "DTS" }, { "opus", "Opus" }, { "flac", "FLAC" }, { "vorbis", "Vorbis" }, { "alac", "ALAC" }, { "pcm", "PCM" } };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) if (strcasestr(is, known[i][0])) { snprintf(out, 24, "%s", known[i][1]); return; }
    snprintf(out, 24, "%.23s", strncmp(is, "A_", 2) ? is : is + 2);
}

static char *load(char where[TGC_PATH_MAX]) {
    char *text = calloc(1, TEXT_MAX);
    tgc_join(where, TGC_PATH_MAX, getenv("TG_DATA_DIR"), "films");
    if (text && tgc_read(where, text, TEXT_MAX) < 0) text[0] = 0;
    return text;
}

int64_t film_left(const char *path, int *last) {
    char where[TGC_PATH_MAX];
    char *text = load(where), *rest = text;
    int64_t at = 0;
    strsep(&rest, "\n");
    *last = 0;
    for (int i = 0; rest && *rest && !at; i++) {
        const char *line = strsep(&rest, "\n"), *name = strchr(line, ' ');
        if (!name || strcmp(name + 1, file_name(path))) continue;
        at = atoll(line) * 1000;
        *last = !i;
    }
    free(text);
    return at > 0 ? at : 0;
}

void film_habits_get(film_habits *h) {
    char where[TGC_PATH_MAX];
    char *text = load(where), subtitles[sizeof h->subtitles + 1] = " ";       /* with the blank before them */
    memset(h, 0, sizeof *h);
    if (text && sscanf(text, "%d %d%48[^\n]", &h->picture, &h->late, subtitles) >= 2) snprintf(h->subtitles, sizeof h->subtitles, "%s", subtitles + 1);
    if (h->picture < 0 || h->picture > 2) h->picture = 0;
    if (h->late < -500 || h->late > 500) h->late = 0;
    free(text);
}

void film_leave(const char *path, int64_t at, const film_habits *h) {
    char where[TGC_PATH_MAX];
    char *text = load(where), *rest = text, *out = malloc(TEXT_MAX);
    int n = 0;
    if (text && out) {
        n = snprintf(out, TEXT_MAX, "%d %d %s\n", h->picture, h->late, h->subtitles);
        if (at > 0) n += snprintf(out + n, TEXT_MAX - (size_t)n, "%lld %s\n", (long long)(at / 1000), file_name(path));
        strsep(&rest, "\n");
        for (char *line; (line = strsep(&rest, "\n"));) {
            const char *name = strchr(line, ' ');
            const size_t len = strlen(line);
            if (!name || !strcmp(name + 1, file_name(path)) || (size_t)n + len + 2 > TEXT_MAX) continue;
            memcpy(out + n, line, len);
            n += (int)len;
            out[n++] = '\n';
        }
        tgc_write_atomic(where, out, (size_t)n, 0600);
    }
    free(text);
    free(out);
}
