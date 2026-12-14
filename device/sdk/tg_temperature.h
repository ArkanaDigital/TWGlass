/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Read-only G3 blackbox temperature reports. Field names and units follow
 * tinkerglass-org/tinkerglass#135. One reader per process, off the video path. */
#ifndef TG_TEMPERATURE_H
#define TG_TEMPERATURE_H

#include "tg_contract.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { TEMP_CPU, TEMP_RADIO, TEMP_RF, TEMP_LEFT, TEMP_RIGHT, TEMP_PACK, TEMP_COUNT };
enum { TEMP_NORMAL, TEMP_WARM, TEMP_HOT };
typedef struct { int c10, level; int64_t until; } tg_temp;
typedef struct {
    tg_temp sensor[TEMP_COUNT];
    int64_t next;
    ino_t inode;
    off_t pos;
} tg_temperatures;

static inline int tg_temp_limit(int id, int hot) {
    if (id == TEMP_PACK) return hot ? TG_TEMP_PACK_HOT : TG_TEMP_PACK_WARM;
    if (id >= TEMP_LEFT) return hot ? TG_TEMP_PANEL_HOT : TG_TEMP_PANEL_WARM;
    return hot ? TG_TEMP_CHIP_HOT : TG_TEMP_CHIP_WARM;
}

/* Prefer CPU at rest. A hotter advisory always wins, even on a cooler sensor. */
static inline int tg_temp_primary(const tg_temperatures *t) {
    int best = -1;
    for (int i = 0; i < TEMP_COUNT; i++)
        if (t->sensor[i].c10 && (best < 0 || t->sensor[i].level > t->sensor[best].level)) best = i;
    return best;
}

static inline void tg_temp_line(tg_temperatures *t, const char *line, int64_t now) {
    static const char *const marker[] = { TG_TEMP_CPU, TG_TEMP_RADIO, TG_TEMP_RF, TG_TEMP_PANEL, TG_TEMP_PANEL, TG_TEMP_PACK };
    static const char *const key[] = { TG_TEMP_GROUP_KEY, TG_TEMP_GROUP_KEY, TG_TEMP_GROUP_KEY,
                                       TG_TEMP_LEFT, TG_TEMP_RIGHT, TG_TEMP_PACK_KEY };
    for (int i = 0; i < TEMP_COUNT; i++) {
        const char *p = strstr(line, marker[i]);
        if (!p) continue;
        const char *v = strstr(p + strlen(marker[i]), key[i]);
        if (!v || v - p >= TG_TEMP_VALUE_WINDOW) continue;
        v += strlen(key[i]);
        while (*v == ' ' || *v == '\t') v++;
        if (*v < '0' || *v > '9') continue;
        char *end;
        double value = strtod(v, &end);
        if (*end && !strchr(" ,;\t\r)]|", *end)) continue;
        if (i == TEMP_LEFT || i == TEMP_RIGHT) value *= 10;
        if (!(value >= 1 && value < 10 * TG_TEMP_MAX_C)) continue;
        tg_temp *s = &t->sensor[i];
        const int warm = tg_temp_limit(i, 0) - (s->level >= TEMP_WARM ? TG_TEMP_HYSTERESIS : 0);
        const int hot = tg_temp_limit(i, 1) - (s->level == TEMP_HOT ? TG_TEMP_HYSTERESIS : 0);
        s->c10 = (int)(value + 0.5);
        s->level = s->c10 >= hot * 10 ? TEMP_HOT : s->c10 >= warm * 10 ? TEMP_WARM : TEMP_NORMAL;
        s->until = now + TG_TEMP_EXPIRE_MS;
    }
}

static inline void tg_temp_poll(tg_temperatures *t, const char *path, int64_t now) {
    for (int i = 0; i < TEMP_COUNT; i++)
        if (t->sensor[i].until <= now) t->sensor[i] = (tg_temp){0};
    if (now < t->next) return;
    // After a pause (e.g. the HUD was off) the unconsumed lines could all be old.
    if (now - t->next >= TG_TEMP_EXPIRE_MS - TG_TEMP_INTERVAL_MS) t->inode = 0;
    t->next = now + TG_TEMP_INTERVAL_MS;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        if (fd >= 0) close(fd);
        *t = (tg_temperatures){ .next = t->next };
        return;
    }
    // Log timestamps need not use the current clock. Never revive old readings at startup.
    if (t->inode != st.st_ino || st.st_size < t->pos) {
        *t = (tg_temperatures){ .inode = st.st_ino, .pos = st.st_size, .next = t->next };
        close(fd);
        return;
    }
    static char buf[TG_TEMP_READ_MAX];
    int cut = st.st_size - t->pos > TG_TEMP_READ_MAX;
    if (cut) t->pos = st.st_size - TG_TEMP_READ_MAX;
    ssize_t n = st.st_size > t->pos ? pread(fd, buf, st.st_size - t->pos, t->pos) : 0;
    close(fd);
    if (n <= 0) return;
    char *start = buf;
    for (ssize_t j = 0; j < n; j++) {
        if (buf[j] != '\n' && buf[j]) continue;
        buf[j] = 0;
        if (!cut) tg_temp_line(t, start, now);
        cut = 0;
        start = buf + j + 1;
    }
    t->pos += start - buf;  // Leave an incomplete line for the next read.
}
#endif
