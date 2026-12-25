// SPDX-License-Identifier: AGPL-3.0-or-later
/* list <folder>...          the songs found, by their shown names
 * decode <file> <rate> <out>  title, artist, length, frames; the samples to <out> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/song.h"

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "list")) {
        static songs_t s;
        songs_scan(&s, (const char *const *)argv + 2, argc - 2, SONG_ENDINGS);
        for (int i = 0; i < s.n; i++) {
            char name[SONG_TEXT];
            song_name(s.path[i], name, sizeof name);
            puts(name);
        }
        songs_free(&s);
        return 0;
    }
    if (argc < 5) return 2;
    const int rate = atoi(argv[3]);
    song_t *s = song_open(argv[2], rate);
    if (!s) { puts("no song"); return 0; }
    FILE *f = fopen(argv[4], "wb");
    int16_t pcm[2 * 1000];
    long total = 0;
    int n;
    printf("%s|%s|%.2f\n", song_title(s), song_artist(s), song_length(s));
    while ((n = song_read(s, pcm, 1000)) > 0) {
        fwrite(pcm, 4, (size_t)n, f);
        total += n;
    }
    printf("%ld frames, %.2f s, end %d\n", total, song_position(s), n);
    fclose(f);
    song_close(s);
    return 0;
}
