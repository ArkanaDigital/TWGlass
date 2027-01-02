/* Open Avatar radio ownership and recovery. SPDX-License-Identifier: AGPL-3.0-or-later */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "avatar_radio.h"
#include "fpvos_session.h"
#include "fpvos_view_internal.h"
#include "radio_fpvos.h"
#include "tg_status.h"

static int marker(char *path, size_t cap) {
    int n = snprintf(path, cap, "%s/avatar/" TG_FPVOS_RADIO_FILE, fpvos_run_root());
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static int read_id(const char *path, char *out, size_t cap) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, out, cap - 1);
    close(fd);
    if (n <= 0) return -1;
    out[n] = 0;
    return 0;
}

int fpvos_radio_load(const s2_load_plan *plan, const volatile int *stop) {
    char path[320], id[64];
    /* Check again after preparing the decoder, immediately before stopping O4. */
    if (*stop || !avatar_permitted(AVATAR_READY) || radio_fpvos(fpvos_run_root())) {
        fprintf(stderr, "Open Avatar: O4 idle status missing or radio busy\n");
        return -1;
    }
    if (marker(path, sizeof path) || read_id(TG_AVATAR_BOOT_ID, id, sizeof id) ||
        tg_status_store(path, id) != 0) return -1;
    return s2_radio_load_volatile(plan, stop);
}

int fpvos_radio_stock(void) {
    char path[320], id[64], mark[64];
    if (marker(path, sizeof path)) return -1;
    /* The receiver normally restores O4 itself. A failed start, a second
     * restore or a different boot must never reset another radio session. */
    if (access(path, F_OK) != 0) return errno == ENOENT ? 0 : -1;
    if (read_id(path, mark, sizeof mark) || read_id(TG_AVATAR_BOOT_ID, id, sizeof id)) return -1;
    if (!strcmp(id, mark) && !radio_fpvos(fpvos_run_root()) && s2_radio_stock(1) != 0) return -1;
    return unlink(path);
}
