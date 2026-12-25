// SPDX-License-Identifier: AGPL-3.0-or-later
/* The part of tgc the Music program needs on Goggles N3: no tgd, no schema under /vendor. Settings
 * are key=value lines in the mod's one config file, with the same names and defaults as the G3 mod. */
#include "tgc.h"
#include "tg_music_contract.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

char *tgc_path(char *out, size_t n, const char *abs) {
#ifdef TG_HOST
    const char *root = getenv("TG_ROOT");
    if (root && *root && abs[0] == '/' && strncmp(abs, root, strlen(root)) != 0) {
        snprintf(out, n, "%s%s", root, abs);
        return out;
    }
#endif
    snprintf(out, n, "%s", abs);
    return out;
}

char *tgc_join(char *out, size_t n, const char *dir, const char *name) {
    char tmp[TGC_PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s/%s", dir, name);
    return tgc_path(out, n, tmp);
}

int tgc_exists(const char *path) { return access(path, F_OK) == 0; }

int tgc_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

long tgc_read(const char *path, char *buf, size_t n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got + 1 < n) {
        ssize_t r = read(fd, buf + got, n - 1 - got);
        if (r < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    buf[got] = 0;
    return (long)got;
}

int tgc_write_atomic(const char *path, const void *data, size_t len, mode_t mode) {
    char tmp[TGC_PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    const char *p = data;
    while (len) {
        ssize_t w = write(fd, p, len);
        if (w < 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        p += w; len -= (size_t)w;
    }
    fchmod(fd, mode);
    close(fd);
    if (rename(tmp, path) < 0) { unlink(tmp); return -1; }
    return 0;
}

int tgc_write_str(const char *path, const char *s) { return tgc_write_atomic(path, s, strlen(s), 0644); }

int tgc_mkdirs(const char *path, mode_t mode) {
    char tmp[TGC_PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, mode) < 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    if (mkdir(tmp, mode) < 0 && errno != EEXIST) return -1;
    return tgc_is_dir(tmp) ? 0 : -1;
}

int64_t tgc_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t tgc_mono_ms(void) {
    struct timespec ts;
#ifdef CLOCK_BOOTTIME
    clock_gettime(CLOCK_BOOTTIME, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void tgc_sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {}
}

/* ---- the G3 mod's settings, in TG_N3_CONFIG ---------------------------------------------------- */

static int n3_setting(const char *key, char *out, size_t n) {
    static const struct { const char *key, *def; } known[] = {
        { "position", "Bottom" }, { "shuffle", "false" }, { "volume", "40" },
    };
    const char *def = NULL;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (!strcmp(key, known[i].key)) def = known[i].def;
    if (!def) return -1;
    char text[8192];
    char p[TGC_PATH_MAX];
    tgc_path(p, sizeof p, TG_N3_CONFIG);
    int stored = 0;
    if (tgc_read(p, text, sizeof text) > 0) {
        const size_t kl = strlen(key);
        for (const char *l = text; l && *l;) {
            if (!strncmp(l, key, kl) && l[kl] == '=') {
                snprintf(out, n, "%.*s", (int)strcspn(l + kl + 1, "\r\n"), l + kl + 1);
                stored = 1;
                break;
            }
            l = strchr(l, '\n');
            if (l) l++;
        }
    }
    if (!stored) snprintf(out, n, "%s", def);
    if (!strcmp(key, "position") && strcmp(out, "Bottom") && strcmp(out, "Left") && strcmp(out, "Right"))
        snprintf(out, n, "Bottom");
    if (!strcmp(key, "shuffle") && strcmp(out, "true") && strcmp(out, "1") && strcmp(out, "on"))
        snprintf(out, n, "false");
    if (!strcmp(key, "volume")) {
        char *end;
        long v = strtol(out, &end, 10);
        if (!*out || *end) snprintf(out, n, "40");
        else snprintf(out, n, "%ld", v < 0 ? 0 : v > 100 ? 100 : v);
    }
    return (int)strlen(out);
}

int tgc_cfg_get(const char *mod, const char *key, char *out, size_t n) {
    if (mod && !strcmp(mod, TG_MUSIC_MOD)) return n3_setting(key, out, n);
    return -1;
}

int tgc_cfg_set(const char *mod, int count, const char *const *keys, const char *const *values,
                int *reload, char *bad, size_t badn) {
    (void)reload;
    if (!mod || strcmp(mod, TG_MUSIC_MOD)) { errno = ENOENT; return -1; }
    char path[TGC_PATH_MAX], old[4096] = "", out[8192];
    tgc_path(path, sizeof path, TG_N3_CONFIG);
    long got = tgc_read(path, old, sizeof old);
    (void)got;
    size_t used = 0;
    for (const char *l = old; l && *l;) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        if (len) {
            int skip = 0;
            for (int i = 0; i < count; i++) {
                const size_t kl = strlen(keys[i]);
                if (len > kl && !strncmp(l, keys[i], kl) && l[kl] == '=') skip = 1;
            }
            if (!skip && used + len + 1 < sizeof out) {
                memcpy(out + used, l, len);
                used += len;
                out[used++] = '\n';
            }
        }
        l = nl ? nl + 1 : NULL;
    }
    for (int i = 0; i < count; i++) {
        char probe[96];
        if (n3_setting(keys[i], probe, sizeof probe) < 0) {
            if (bad && badn) snprintf(bad, badn, "%s", keys[i]);
            errno = ENOENT;
            return -1;
        }
        int k = snprintf(out + used, sizeof out - used, "%s=%s\n", keys[i], values[i]);
        if (k > 0 && used + (size_t)k < sizeof out) used += (size_t)k;
    }
    return tgc_write_atomic(path, out, used, 0600);
}
