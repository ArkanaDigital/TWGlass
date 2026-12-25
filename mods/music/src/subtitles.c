// SPDX-License-Identifier: AGPL-3.0-or-later
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "plain.h"
#include "subtitles.h"

#define FILE_MAX (4u << 20)
#define LINES_MAX 20000             /* a long film has 3000 */
#define TEXT_MAX 4096               /* bytes of one, with its marks */
#define UNTOLD 5000000              /* microseconds one stays that does not say how long */

struct subtitles {
    struct line { int64_t from, to; char *text; } *l;       /* by their beginning */
    int n, room, kept, lost;
    char shown[SUBTITLE_TEXT];
};

/* ---- one of them: its letters without the marks around them -------------------------------------------- */

typedef struct { const uint8_t *p, *end; } text;

static unsigned letter(text *t) {
    unsigned c = *t->p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more) c &= 0x3fu >> more;
    for (; more && t->p < t->end && (*t->p & 0xc0) == 0x80; more--) c = c << 6 | (*t->p++ & 0x3fu);
    return c;
}

static int begins(text t, const char *with) {
    const size_t n = strlen(with);
    return (size_t)(t.end - t.p) >= n && !memcmp(t.p, with, n);
}

/* past "<i>", "</font>", "<00:01:02.345>", "{\an8}"; 0 when that is not what stands here. A drawing in ASS has its lines
 * as text between {\p1} and {\p0}. */
static int mark(text *t, int ass, int *drawing) {
    const uint8_t *q = t->p;
    if (*q == '<' && t->end - q > 2 && (isalpha(q[1]) || q[1] == '/' || (isdigit(q[1]) && t->end - q > 3 && q[3] == ':'))) {
        while (q < t->end && *q != '>') q++;
    } else if (*q == '{' && (ass || begins(*t, "{\\"))) {
        for (; q < t->end && *q != '}'; q++)
            if (t->end - q > 2 && q[0] == '\\' && q[1] == 'p' && isdigit(q[2])) *drawing = q[2] != '0';
    } else return 0;
    if (q == t->end) return 0;
    t->p = q + 1;
    return 1;
}

static void put_line(subtitles *s, int64_t from, int64_t to, text t, int ass) {
    static const struct { const char *is; char c; } named[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&nbsp;", ' ' } };
    char out[SUBTITLE_TEXT];
    size_t k = 0, begin = 0;        /* begin: of the line being written */
    int drawing = 0, lost = 0;
    if (s->n == LINES_MAX) return;
    if (t.end - t.p > TEXT_MAX) t.end = t.p + TEXT_MAX;
    while (t.p < t.end) {
        if (mark(&t, ass, &drawing)) continue;
        unsigned c = 0;
        for (size_t i = 0; !c && i < sizeof named / sizeof named[0]; i++)
            if (begins(t, named[i].is)) { c = (unsigned char)named[i].c; t.p += strlen(named[i].is); }
        if (!c && ass && t.end - t.p > 1 && *t.p == '\\' && strchr("Nnh", t.p[1])) { c = t.p[1] == 'h' ? ' ' : '\n'; t.p += 2; }
        if (!c) c = letter(&t);
        if (drawing || c == '\r' || c == 0xfeff || (c >= 0x200b && c <= 0x200f) || (c >= 0x202a && c <= 0x202e)) continue;
        if (c == '\n') {
            while (k > begin && out[k - 1] == ' ') k--;
            if (k > begin && k + 1 < sizeof out) { out[k++] = '\n'; begin = k; }
        } else if (c == ' ' && k == begin) continue;
        else if (c == 0x2026) for (int i = 0; i < 3; i++) plain_put(out, &k, sizeof out, '.');
        else if (c == 0x266a || c == 0x266b) plain_put(out, &k, sizeof out, '~');       /* somebody sings */
        else lost += plain_put(out, &k, sizeof out, c);
    }
    while (k && (out[k - 1] == ' ' || out[k - 1] == '\n')) k--;
    out[k] = 0;
    s->lost += lost;
    s->kept += (int)k;
    if (!k || lost > (int)k || to <= from) return;
    int i = s->n;
    while (i && s->l[i - 1].from > from) i--;
    for (int j = i; j && s->l[j - 1].from == from; j--)     /* read once more after a jump back */
        if (!strcmp(s->l[j - 1].text, out)) return;
    if (s->n == s->room) {
        struct line *l = realloc(s->l, (size_t)(s->room + 256) * sizeof *l);
        if (!l) return;
        s->l = l;
        s->room += 256;
    }
    char *copy = strdup(out);
    if (!copy) return;
    memmove(s->l + i + 1, s->l + i, (size_t)(s->n++ - i) * sizeof *s->l);
    s->l[i] = (struct line){ from, to, copy };
}

/* ---- from inside the film ---------------------------------------------------------------------------------- */

static uint8_t *from_utf16(const uint8_t *p, size_t n, int big, size_t *got);

void subtitles_add(subtitles *s, int codec, const film_packet *p) {
    text t = { p->data, p->data + p->size };
    uint8_t *wide = NULL;
    if (codec == CODEC_TX3G) {
        if (p->size < 2) return;
        const size_t n = (size_t)t.p[0] << 8 | t.p[1];
        t.p += 2;
        if (n < (size_t)(t.end - t.p)) t.end = t.p + n;     /* what follows says how it should look */
        if (n > 1 && t.end - t.p > 1 && ((t.p[0] == 0xfe && t.p[1] == 0xff) || (t.p[0] == 0xff && t.p[1] == 0xfe))) {
            size_t got;
            if (!(wide = from_utf16(t.p + 2, (size_t)(t.end - t.p) - 2, t.p[0] == 0xfe, &got))) return;
            t = (text){ wide, wide + got };
        }
    }
    for (int commas = codec == CODEC_ASS ? 8 : 0; commas && t.p < t.end;) commas -= *t.p++ == ',';
    put_line(s, p->us, p->us + (p->lasts ? p->lasts : UNTOLD), t, codec == CODEC_ASS);
    free(wide);
}

/* ---- files --------------------------------------------------------------------------------------------------- */

static size_t put_utf8(uint8_t *o, unsigned c) {
    if (c < 0x80) { o[0] = (uint8_t)c; return 1; }
    if (c < 0x800) { o[0] = (uint8_t)(0xc0 | c >> 6); o[1] = (uint8_t)(0x80 | (c & 63)); return 2; }
    o[0] = (uint8_t)(0xe0 | (c >> 12 & 15)); o[1] = (uint8_t)(0x80 | (c >> 6 & 63)); o[2] = (uint8_t)(0x80 | (c & 63));
    return 3;
}

static uint8_t *from_utf16(const uint8_t *p, size_t n, int big, size_t *got) {
    uint8_t *o = malloc(n / 2 * 3 + 1);
    *got = 0;
    for (size_t i = 0; o && i + 1 < n; i += 2) *got += put_utf8(o + *got, (unsigned)(big ? p[i] << 8 | p[i + 1] : p[i + 1] << 8 | p[i]));
    return o;
}

/* Windows' letters for western languages: what an old .srt has that is no UTF-8 */
static uint8_t *from_1252(const uint8_t *p, size_t n, size_t *got) {
    static const uint16_t c1[32] = { 0x20ac, 0, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17d, 0,
                                     0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0, 0x17e, 0x178 };
    uint8_t *o = malloc(n * 3 + 1);
    *got = 0;
    for (size_t i = 0; o && i < n; i++) *got += put_utf8(o + *got, p[i] >= 0x80 && p[i] < 0xa0 ? c1[p[i] - 0x80] : p[i]);
    return o;
}

static int is_utf8(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n;) {
        const uint8_t c = p[i++];
        int more = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (more < 0) return 0;
        for (; more; more--) if (i == n || (p[i++] & 0xc0) != 0x80) return 0;
    }
    return 1;
}

/* "00:01:02,345", or without its hours as in WebVTT; 0 when it is none */
static int a_time(const char *p, int64_t *us) {
    int64_t v = 0, part = 0;
    int digits = 0, colons = 0, places = 0;
    while (*p == ' ' || *p == '\t') p++;
    for (; isdigit((unsigned char)*p) || (*p == ':' && digits); p++) {
        if (*p == ':') { v = (v + part) * 60; part = 0; colons++; continue; }
        part = part * 10 + *p - '0';
        if (++digits > 9) return 0;
    }
    if (!colons || colons > 2) return 0;
    v = (v + part) * 1000000;
    if (*p == ',' || *p == '.')
        for (int64_t place = 100000; isdigit((unsigned char)*++p); place /= 10) if (places++ < 6) v += (*p - '0') * place;
    *us = v;
    return 1;
}

static void srt(subtitles *s, char *p) {
    int64_t from = 0, to = 0;
    int open = 0;                   /* between a line of times and the empty one after its text */
    char *begin = p;
    for (char *line = p; line; line = p) {
        if ((p = strchr(line, '\n'))) *p++ = 0;
        const char *arrow = strstr(line, "-->");
        /* YouTube's begin with a line that has a space in it */
        const int empty = !line[strspn(line, " \t\r")] && !(line == begin && *line == ' ');
        int64_t a, b;
        const int times = arrow && a_time(line, &a) && a_time(arrow + 3, &b);
        if ((times || empty || !p) && open) {
            const char *end = times || empty ? line : line + strlen(line);
            for (char *z = begin; z < end; z++) if (!*z) *z = '\n';
            put_line(s, from, to, (text){ (const uint8_t *)begin, (const uint8_t *)end }, 0);
            open = 0;
        }
        if (times) { from = a; to = b; begin = p; open = p != NULL; }
    }
}

subtitles *subtitles_read(const char *path) {
    subtitles *s = calloc(1, sizeof *s);
    if (!s || !path) return s;
    FILE *f = fopen(path, "rb");
    uint8_t *b = f ? malloc(FILE_MAX) : NULL, *t = NULL;
    size_t n = b ? fread(b, 1, FILE_MAX, f) : 0, got = 0;
    if (f) fclose(f);
    if (n >= 2 && ((b[0] == 0xff && b[1] == 0xfe) || (b[0] == 0xfe && b[1] == 0xff))) t = from_utf16(b + 2, n - 2, b[0] == 0xfe, &got);
    else if (n && !is_utf8(b, n)) t = from_1252(b, n, &got);
    else if (n && (t = malloc(n + 1))) memcpy(t, b, got = n);
    free(b);
    if (t) {
        t[got] = 0;
        for (size_t i = 0; i < got; i++) if (!t[i]) t[i] = ' ';
        srt(s, (char *)t);
        free(t);
    }
    if (s->n || subtitles_foreign(s)) return s;
    subtitles_free(s);
    return NULL;
}

void subtitles_free(subtitles *s) {
    for (int i = 0; s && i < s->n; i++) free(s->l[i].text);
    if (s) free(s->l);
    free(s);
}

int subtitles_foreign(const subtitles *s) { return s->lost > s->kept; }

const char *subtitles_at(subtitles *s, int64_t us) {
    size_t k = 0;
    for (int i = 0; i < s->n && s->l[i].from <= us; i++)
        if (us < s->l[i].to && k < sizeof s->shown)         /* two at once: one above the other */
            k += (size_t)snprintf(s->shown + k, sizeof s->shown - k, "%s%s", k ? "\n" : "", s->l[i].text);
    if (!k) s->shown[0] = 0;
    return s->shown;
}

/* ---- which there are ------------------------------------------------------------------------------------------- */

const char *language_name(const char *code) {
    static const char *const names[][4] = {
        { "Indonesian", "ind", "id", "in" }, { "English", "eng", "en", "" }, { "Malay", "may", "msa", "ms" }, { "Arabic", "ara", "ar", "" },
        { "Japanese", "jpn", "ja", "" }, { "Korean", "kor", "ko", "" }, { "Chinese", "chi", "zho", "zh" }, { "Thai", "tha", "th", "" },
        { "Vietnamese", "vie", "vi", "" }, { "Hindi", "hin", "hi", "" }, { "Turkish", "tur", "tr", "" }, { "Russian", "rus", "ru", "" },
        { "French", "fre", "fra", "fr" }, { "German", "ger", "deu", "de" }, { "Dutch", "dut", "nld", "nl" }, { "Spanish", "spa", "es", "" },
        { "Portuguese", "por", "pt", "" }, { "Italian", "ita", "it", "" }, { "Polish", "pol", "pl", "" },
    };
    for (size_t i = 0; *code && i < sizeof names / sizeof names[0]; i++)
        for (int k = 1; k < 4; k++) if (!strcasecmp(code, names[i][k])) return names[i][0];
    return code;
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const subtitle_file *)a)->name, ((const subtitle_file *)b)->name); }

int subtitles_beside(const char *film, subtitle_file *list, int most) {
    static const char *const films[] = { ".mp4", ".m4v", ".mov", ".mkv" };
    const char *slash = strrchr(film, '/'), *name = slash ? slash + 1 : film, *dot = strrchr(name, '.');
    const size_t stem = dot ? (size_t)(dot - name) : strlen(name);
    char dir[512];
    int n = 0, others = 0;
    snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - film) : 1, slash ? film : ".");
    DIR *d = opendir(dir);
    /* first the films there, then the subtitles */
    for (int pass = 0; d && pass < 2; pass++, rewinddir(d))
        for (struct dirent *e; (e = readdir(d));) {
            const char *is = strrchr(e->d_name, '.');
            if (e->d_name[0] == '.' || !is) continue;
            for (size_t i = 0; !pass && i < sizeof films / sizeof films[0]; i++) others += !strcasecmp(is, films[i]) && strcmp(e->d_name, name);
            if (!pass || n == most || (strcasecmp(is, ".srt") && strcasecmp(is, ".vtt"))) continue;
            const int ours = !strncasecmp(e->d_name, name, stem) && !isalnum((unsigned char)e->d_name[stem]);
            if (!ours && others) continue;
            subtitle_file *s = &list[n];
            const char *word = e->d_name + (ours ? stem : 0);
            while (word < is && !isalnum((unsigned char)*word)) word++;
            char code[40];
            if (snprintf(s->path, sizeof s->path, "%s/%s", dir, e->d_name) >= (int)sizeof s->path) continue;
            plain_utf8(code, sizeof code, word, (size_t)(is - word));
            snprintf(s->name, sizeof s->name, "%s", code[0] ? language_name(code) : "From the file");
            n++;
        }
    if (d) closedir(d);
    qsort(list, (size_t)n, sizeof *list, by_name);
    return n;
}
