/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The goggles' font has ASCII only: names of songs and headsets are brought down to it, accents off and typographic
 * marks as plain ones ("Ann’s AirPods"). */
#ifndef MUSIC_PLAIN_H
#define MUSIC_PLAIN_H

#include <stddef.h>

/* adds a letter's likeness at out[*k]; 1 when it has none */
static inline int plain_put(char *out, size_t *k, size_t cap, unsigned c) {
    static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";      /* from U+00C0 */
    if (c == 0x2018 || c == 0x2019 || c == 0x02bc) c = '\'';
    else if (c == 0x201c || c == 0x201d) c = '"';
    else if (c >= 0x2010 && c <= 0x2015) c = '-';
    else if (c == 0xa0 || c == '\t') c = ' ';
    else if (c >= 0xc0 && c < 0x100) c = (unsigned char)latin[c - 0xc0];
    if (c < 0x20 || c > 0x7e) return 1;
    if (c == ' ' && (!*k || out[*k - 1] == ' ')) return 0;
    if (*k + 1 < cap) out[(*k)++] = (char)c;
    return 0;
}

static inline void plain_end(char *out, size_t k) {
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
}

/* UTF-8 in, at most n bytes of it; returns how many letters were left out */
static inline int plain_utf8(char *out, size_t cap, const char *s, size_t n) {
    size_t k = 0;
    int lost = 0;
    for (size_t i = 0; i < n && s[i];) {
        unsigned c = (unsigned char)s[i++];
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3fu >> more;
        for (; more && i < n && ((unsigned char)s[i] & 0xc0) == 0x80; more--) c = c << 6 | ((unsigned char)s[i++] & 0x3f);
        lost += plain_put(out, &k, cap, c);
    }
    plain_end(out, k);
    return lost;
}
#endif
