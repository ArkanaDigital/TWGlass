// SPDX-License-Identifier: AGPL-3.0-or-later
/* wifi_driver <step>...   The goggles' Wi-Fi as the phone card asks for it (src/wifi.c), with $TG_NETWORK_BIN in place of
 * the Network mod's program. Steps: on, off, settled (until it neither starts nor tries again; prints every state on the
 * way once), look (prints it if it is another one than before), wait=<ms>, anew=starting|up|off (the program's own). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/wifi.h"

void say(const char *fmt, ...) { (void)fmt; }

static int look(void) {
    static const char *const phases[] = { "off", "starting", "on", "failed" };
    static wifi_view was = { .phase = -1 };
    wifi_view v;
    wifi_look(&v);
    if (memcmp(&v, &was, sizeof v))
        printf("%s|%s|%s|%s|%s|%s\n", phases[v.phase], v.hotspot ? "its own" : "", v.name, v.password, v.address, v.why);
    was = v;
    return v.phase;
}

static void settled(void) {
    for (int ms = 0; ms < 10000; ms += 10, usleep(10000)) if (look() != WIFI_STARTING) return;
    puts("never settled");
}

static void anew(const char *what) {
    char line[128];
    snprintf(line, sizeof line, "TG_MOD_ID=network TG_RUN_DIR=\"$TG_RUN_DIR/../network\" TG_CONFIG_FILE=network.conf \"$TG_NETWORK_BIN\" anew %s", what);
    fflush(stdout);
    if (system(line)) puts("not anew");
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "on")) wifi_on();
        else if (!strcmp(argv[i], "off")) wifi_off();
        else if (!strcmp(argv[i], "settled")) settled();
        else if (!strcmp(argv[i], "look")) look();
        else if (!strncmp(argv[i], "anew=", 5)) anew(argv[i] + 5);
        else if (!strncmp(argv[i], "wait=", 5)) usleep((useconds_t)atoi(argv[i] + 5) * 1000);
        else return 2;
    }
    return 0;
}
