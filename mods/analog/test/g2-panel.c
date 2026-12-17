// SPDX-License-Identifier: AGPL-3.0-or-later
/* Substitute only the USB source. Inspect the canvas between reads, when
 * the foreground decoder cannot be part-way through publishing a field. */
#include "../g2/pigeon.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int waiting;

int pigeon_find(char *path, size_t size) {
    assert(size >= sizeof(G2_USB_ROOT "/001/002"));
    strcpy(path, G2_USB_ROOT "/001/002");
    return 0;
}

int pigeon_open(const char *path) {
    if (!strcmp(path, G2_USB_ROOT "/001/003")) {
        waiting = 1;
        return 0;
    }
    if (!strcmp(path, G2_USB_ROOT "/001/004")) return -1;
    assert(!strcmp(path, G2_USB_ROOT "/001/002"));
    return 0;
}

static void check_panel(int blank) {
    static uint32_t seq;
    uint32_t header[16], row[640];
    FILE *in = fopen(G2_DIR "/" G2_CANVAS, "rb");
    assert(in && fread(header, sizeof header, 1, in) == 1);
    assert(header[0] == 0x5244534f && header[1] == 640 && header[2] == 360);
    assert(header[3] >= seq && !(header[3] & 1) && header[4] == 1 && header[9] == 1);
    seq = header[3];
    assert(!fseek(in, 180 * sizeof row, SEEK_CUR) && fread(row, sizeof row, 1, in) == 1);
    fclose(in);
    if (blank) {
        for (unsigned x = 0; x < 640; ++x) assert(row[x] == 0xff000000u);
    } else {
        assert((uint8_t)(row[200] >> 8) > 180 && (uint8_t)(row[440] >> 8) < 70);
    }
}

ssize_t pigeon_read(const int8_t **samples, int timeout_ms) {
    static int8_t buf[G2_PIGEON_BYTES - 1];
    static unsigned remaining = G2_FM_RATE / 5, stage;
    *samples = NULL;
    if (waiting) {
        static int tries;
        if (++tries > 100) return -1;
        usleep(timeout_ms * 1000);
        return 0;
    }
    if (!remaining) {
        switch (stage++) {
        case 0:
            check_panel(0);
            usleep((G2_GAP_MS + 5) * 1000);
            *samples = buf;
            return 1;
        case 1:
            /* A short gap resets the decoder but keeps the picture. */
            check_panel(0);
            usleep(G2_SIGNAL_MS * 1000);
            return 0;
        case 2:
            check_panel(1);
            remaining = G2_FM_RATE / 5;
            break;
        default:
            check_panel(0);
            raise(SIGTERM);
            return 0;
        }
    }
    unsigned n = remaining < sizeof buf ? remaining : sizeof buf;
    assert(fread(buf, 1, n, stdin) == n);
    remaining -= n;
    *samples = buf;
    return n;
}

void pigeon_close(void) {}
