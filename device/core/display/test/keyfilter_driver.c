/* Host driver for keyfilter.h. stdin, one command per line:
 *   hidden 0|1           an app is (not) in front: it takes all buttons
 *   claim <code>...      an app takes these buttons only (none: no codes)
 *   trigger <code>       this button's press is ours (0: none)
 *   hold <ms>            a trigger held this long asks for something else
 *   entry <line>         the settings file is a head line and this one ("|" for a tab): print the entry a hold opens
 *   ev <type> <code> <value> [<ms>]
 *   read                 filter the events given since the last read, print
 *                        the kept ones as "type code value", "tap" or "hold"
 *                        when the trigger asked for that, then "--"
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>
#include <string.h>

#include "../keyfilter.h"

int main(void) {
    static const unsigned codes[] = { 158, 28, 108, 103, 106, 105 };   /* the contract's buttons */
    kf_state s;
    memset(&s, 0, sizeof s);
    struct input_event ev[64];
    size_t n = 0;
    unsigned drop[6];
    int ndrop = 0, hidden, hold = 0;
    unsigned trigger = 0;
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        unsigned type, code, ms = 0;
        int value;
        if (sscanf(line, "hidden %d", &hidden) == 1) {
            ndrop = hidden ? 6 : 0;
            memcpy(drop, codes, sizeof drop);
            continue;
        }
        if (sscanf(line, "trigger %u", &trigger) == 1 || sscanf(line, "hold %d", &hold) == 1) continue;
        if (!strncmp(line, "entry ", 6)) {
            char text[160], entry[16];
            snprintf(text, sizeof text, "tinkerglass-settings\t1\n%s", line + 6);
            for (char *p = text; *p; p++) if (*p == '|') *p = '\t';
            kf_hold_entry(text, entry, sizeof entry);
            printf("%s\n--\n", entry);
            continue;
        }
        if (!strncmp(line, "claim", 5)) {
            ndrop = 0;
            char *p = line + 5;
            int used;
            while (ndrop < 6 && sscanf(p, "%u%n", &code, &used) == 1) { drop[ndrop++] = code; p += used; }
            continue;
        }
        if (sscanf(line, "ev %u %u %d %u", &type, &code, &value, &ms) >= 3 && n < 64) {
            memset(&ev[n], 0, sizeof ev[n]);
            ev[n].type = (unsigned short)type;
            ev[n].code = (unsigned short)code;
            ev[n].value = value;
            ev[n].input_event_sec = 1000 + ms / 1000;
            ev[n].input_event_usec = ms % 1000 * 1000;
            n++;
            continue;
        }
        if (!strncmp(line, "read", 4)) {
            int fired = 0;
            size_t k = kf_filter(&s, ev, n, drop, ndrop, codes, 6, trigger, hold, &fired);
            for (size_t i = 0; i < k; i++) printf("%u %u %d\n", ev[i].type, ev[i].code, ev[i].value);
            if (fired) puts(fired == KF_HOLD ? "hold" : "tap");
            printf("--\n");
            n = 0;
        }
    }
    return 0;
}
