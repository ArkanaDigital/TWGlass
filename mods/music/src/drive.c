// SPDX-License-Identifier: AGPL-3.0-or-later
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "drive.h"
#include "music.h"
#include "tg_music_contract.h"
#include "tgc.h"

#define LOOK_MS 1000
#define PARTS 16
#define TRIES 5                     /* a drive's partitions, and their nodes in /dev, come up a moment after it */

static char mounted[32];            /* its partition */
static int turns, tries;
static const char *why = "";

#ifdef TG_HOST                      /* the test's */
int drive_mount(const char *node, const char *type, const char *options);
void drive_unmount(void);
static const char *blocks(void) { return getenv("TG_BLOCKS"); }
#else
static int drive_mount(const char *node, const char *type, const char *options) {
    return mount(node, TG_MUSIC_DRIVE, type, MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME, options);
}
static void drive_unmount(void) { umount2(TG_MUSIC_DRIVE, MNT_DETACH); }
static const char *blocks(void) { return "/sys/class/block"; }
#endif

typedef struct { char name[32]; long long size; } part;

static long long number(const char *name, const char *file) {
    char p[TGC_PATH_MAX], v[32] = "";
    snprintf(p, sizeof p, "%s/%s/%s", blocks(), name, file);
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    if (!fgets(v, sizeof v, f)) v[0] = 0;
    fclose(f);
    return atoll(v);
}

static int by_size(const void *a, const void *b) {
    const long long d = ((const part *)b)->size - ((const part *)a)->size;
    return d < 0 ? -1 : d > 0;
}

/* Every partition of every drive (sda1), and a drive itself (sda) when it has none. The largest first: a Mac puts a
 * small one of its own before the one people use. */
static int parts(part *out) {
    DIR *d = opendir(blocks());
    int n = 0, k = 0;
    if (!d) return 0;
    for (struct dirent *e; n < PARTS && (e = readdir(d));) {
        if (strncmp(e->d_name, "sd", 2) || strlen(e->d_name) >= sizeof out->name) continue;
        snprintf(out[n].name, sizeof out->name, "%s", e->d_name);
        out[n++].size = number(e->d_name, "size");
    }
    closedir(d);
    for (int i = 0; i < n; i++) {
        const size_t len = strlen(out[i].name);
        int whole = !isdigit((unsigned char)out[i].name[len - 1]), split = 0;
        for (int j = 0; whole && j < n; j++) split |= j != i && !strncmp(out[j].name, out[i].name, len) && isdigit((unsigned char)out[j].name[len]);
        out[i].size = split ? 0 : out[i].size;
    }
    qsort(out, (size_t)n, sizeof *out, by_size);
    while (k < n && out[k].size > 0) k++;
    return k;
}

static int attach(const part *p) {
    /* the names in UTF-8, as on the card; both have it from DJI's own mount of the card and from Android's */
    static const char *const kinds[][2] = { { "exfat", "iocharset=utf8" }, { "vfat", "utf8,shortname=mixed" } };
    char node[64];
    snprintf(node, sizeof node, "/dev/block/%s", p->name);
    for (int i = 0; i < 2; i++) {
        if (drive_mount(node, kinds[i][0], kinds[i][1]) < 0) continue;
        snprintf(mounted, sizeof mounted, "%s", p->name);
        say("drive: %s, %s, %lld MB", p->name, kinds[i][0], p->size / 2048);
        return 1;
    }
    return 0;
}

int drive_look(void) {
    static int64_t next;
    const int64_t now = tgc_mono_ms();
    part found[PARTS];
    if (now < next) return turns;
    if (!next) drive_unmount();     /* left by one that was killed */
    next = now + LOOK_MS;
    if (mounted[0]) {
        if (number(mounted, "size") > 0) return turns;
        say("drive: gone");
        drive_off();
        return ++turns;
    }
    const int n = parts(found);
    if (!n) {
        if (why[0]) turns++;
        tries = 0;
        why = "";
        return turns;
    }
    if (tries >= TRIES) return turns;
    if (!tries) mkdir(TG_MUSIC_DRIVE, 0700);
    for (int i = 0; i < n; i++) if (attach(&found[i])) { tries = 0; return ++turns; }
    if (++tries < TRIES) return turns;
    say("drive: %s: %s", found[0].name, strerror(errno));
    why = "The USB drive cannot be read. Format it as exFAT or FAT32.";
    return ++turns;
}

const char *drive_why(void) { return why; }

void drive_off(void) {
    if (mounted[0]) drive_unmount();
    mounted[0] = 0;
}

int drive_has(const char *path) { return !strncmp(path, TG_MUSIC_DRIVE "/", sizeof TG_MUSIC_DRIVE); }
