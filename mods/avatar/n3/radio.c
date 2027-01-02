// SPDX-License-Identifier: AGPL-3.0-or-later
/* The receiver child has no command-line entry point. The N3 daemon owns
 * the switch lock until the receiver, its UI and recovery have all exited. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include "tg_avatar_contract.h"
#include "tg_contract.h"
#include "tg_music_contract.h"
#include "fpvos_session.h"
#include "fpvos_view_internal.h"

#define AV_ASSET(name, path, len) \
    __asm__(".pushsection .rodata\n.balign 16\n.hidden av_" #name "\nav_" #name ":\n.incbin \"" path "\"\n.popsection"); \
    extern const unsigned char av_##name[len];
#include "embedded.inc"
#undef AV_ASSET

uint8_t *load_asset_file(const char *name, size_t max, size_t *length) {
#define AV_ASSET(id, path, len) \
    if (!strcmp(name, #id ".bin") && len <= max) { \
        uint8_t *copy = malloc(len); \
        if (copy) { memcpy(copy, av_##id, len); *length = len; } \
        return copy; \
    }
#include "embedded.inc"
#undef AV_ASSET
    return NULL;
}

FILE *n3_tables(const char *name) {
    if (strcmp(name, "ml_tables.bin")) return NULL;
    return fmemopen((void *)av_ml_tables, sizeof av_ml_tables, "r");
}

const char *fpvos_run_root(void) { return N3_DIR; }

static int property_is(const char *name, const char *value) {
    char found[PROP_VALUE_MAX];
    return __system_property_get(name, found) > 0 && !strcmp(found, value);
}

int n3_target(pid_t daemon) {
    FILE *f = fopen(N3_RF_LOCK "/pid", "re");
    int owner = 0;
    if (!f) return 0;
    int ok = fscanf(f, "%d", &owner) == 1 && owner > 1 && owner == daemon;
    fclose(f);
    return ok && property_is("ro.product.device", TG_AVATAR_N3_DEVICE) &&
        property_is("ro.build.version.incremental", N3_BUILD);
}

#define MARK N3_RF_LOCK "/" TG_AVATAR_N3_ACTIVE
#define SET TG_PATH_RADIO_FIRMWARE "/" TG_AVATAR_N3_FIRMWARE_SET
static pid_t supervisor, daemon_pid;

int fpvos_radio_load(const s2_load_plan *plan, const volatile int *stop) {
    if (*stop || getppid() != supervisor || !n3_target(daemon_pid) || kill(daemon_pid, 0) ||
        access(TG_N3_FLAG, F_OK) || access(TG_N3_UI_SHM, F_OK) ||
        !property_is("init.svc.dji_sdrs_agent", "running") ||
        access(TG_PATH_RADIO_FIRMWARE "/bootarea.img", R_OK) ||
        access(SET "/scp.img", R_OK) || access(SET "/share_info.bin", R_OK) ||
        access(TG_PATH_RADIO_CALIBRATION "/amt.bin", R_OK) ||
        access(SET "/rf_nvram.bin", R_OK) || access(SET "/ipc.bin", R_OK)) return -1;
    const int fd = open(MARK, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    close(fd);
    return s2_radio_load_volatile(plan, stop);
}

int fpvos_radio_stock(void) {
    if (access(MARK, F_OK)) return errno == ENOENT ? 0 : -1;
    if (s2_radio_stock(1)) return -1;
    return unlink(MARK);
}

static void stop_radio(int sig) { (void)sig; g_stop = 1; }

int n3_link(int argc, char **argv, pid_t owner, pid_t daemon) {
    supervisor = owner;
    daemon_pid = daemon;
    signal(SIGINT, stop_radio);
    signal(SIGTERM, stop_radio);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    int result = cmd_ml_link(argc, argv);
    /* A partial load can fail before ml-link considers the radio its own. */
    return fpvos_radio_stock() ? 1 : result;
}
