// SPDX-License-Identifier: AGPL-3.0-or-later
/* drive_driver   drive.c with a clock of its own and without mount(2). $TG_BLOCKS stands for /sys/class/block; on stdin:
 *   takes <node> <type>    what can be mounted from now on; "takes - -" nothing
 *   look                   a second later; prints how often a drive has come or gone, and why one cannot be read */
#include <stdarg.h>
#include <stdint.h>

#include "tgc.h"
static int64_t now = 1000;
static int64_t test_ms(void) { return now; }
#define tgc_mono_ms test_ms
#include "../src/drive.c"

static char node_ok[64], type_ok[16];

int drive_mount(const char *node, const char *type, const char *options) {
    const int ok = !strcmp(node, node_ok) && !strcmp(type, type_ok);
    printf("%s %s %s: %s\n", node, type, options, ok ? "mounted" : "refused");
    errno = EINVAL;
    return ok ? 0 : -1;
}
void drive_unmount(void) { puts("unmounted"); }
void say(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); puts(""); va_end(ap); }

int main(void) {
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        if (sscanf(line, "takes %63s %15s", node_ok, type_ok) == 2) continue;
        now += 1000;
        const int n = drive_look();
        printf("%d%s%s\n", n, drive_why()[0] ? " " : "", drive_why());
        if (drive_look() != n) return 1;        /* not again within the second */
    }
    drive_off();
    printf("%d %d\n", drive_has(TG_MUSIC_DRIVE "/a.mkv"), drive_has(TG_MUSIC_DRIVE "2/a.mkv"));
    return 0;
}
