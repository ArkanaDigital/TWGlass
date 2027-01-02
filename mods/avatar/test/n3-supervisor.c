// SPDX-License-Identifier: AGPL-3.0-or-later
/* Real journal reader, simulated clock and child. No processes or device files. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tg_avatar_contract.h"

typedef uint64_t u64;
typedef uint32_t u32;
typedef int64_t s64;
#define PATH_ANALOG_CMD "journal"
#define N3_RF_LOCK "."
#define N3_AVATAR_EXE "unused"
#define N3_HOT_C 80
#define sys_lseek lseek
#define sys_read read
#define sys_close close
#include "sdr_command_reader.h"

enum { SYS_clone, SYS_execve, SYS_exit_group, SYS_wait4, SYS_kill };
enum { NORMAL, COMMAND, HOT, STUCK, NO_CHILD, WAIT_ERROR };
static int g_avatar, four_owned, g_rf_hooked, g_spec_pending, g_shm, g_dvr_recording, g_dvr_want;
static int g_bb_active, g_bb_paused = 1, g_four_hot, temp;
static struct {
    int mode, locked, denied, started, polls, term, killed, marker, warnings;
    u64 us, stopped;
} sim;

static u64 now_us(void) { return sim.us; }
static int read_soc_temp_c(void) { return temp; }
static int four_lock(void) { if (sim.denied) return -1; assert(!sim.locked); sim.locked = 1; return 0; }
static void four_unlock(void) { assert(sim.locked && !sim.marker); sim.locked = 0; }
static void err_str(const char *s) { assert(*s); sim.warnings++; }
static void write_analog_status(int link, int db, u32 frames, u32 uptime) {
    (void)uptime;
    assert(!link && db == -110 && frames == 7 && sim.locked == !!g_avatar);
}
static int sys_open(const char *path, int flags, int mode) {
    if (!strcmp(path, N3_RF_LOCK "/" TG_AVATAR_N3_ACTIVE)) {
        assert(sim.locked);
        if (sim.marker <= 0) return sim.marker ? -EACCES : -ENOENT;
        return open(PATH_ANALOG_CMD, O_RDONLY); /* any valid descriptor */
    }
    assert(!strcmp(path, PATH_ANALOG_CMD));
    return open(path, flags, mode);
}
static void append(const char *line) {
    int fd = open(PATH_ANALOG_CMD, O_WRONLY | O_CREAT | O_APPEND, 0600);
    assert(fd >= 0 && write(fd, line, strlen(line)) == (ssize_t)strlen(line));
    close(fd);
}
static void sleep_ms(int ms) {
    sim.us += ms * 1000u;
    if (sim.polls != 2) return;
    if (sim.mode == COMMAND) append("hdzero-start\nset-mode ana");
    if (sim.mode == HOT || sim.mode == STUCK) g_four_hot = 1;
}
static s64 sc6(int call, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    assert(sim.locked && g_avatar == 1);
    if (call == SYS_clone) {
        assert(a == SIGCHLD && !sim.started);
        sim.started++;
        return sim.mode == NO_CHILD ? -EAGAIN : 123;
    }
    assert(a == 123);
    if (call == SYS_wait4) {
        assert(c == WNOHANG && sim.polls < 1000);
        if (++sim.polls == 1) return -EINTR;
        if (sim.mode == WAIT_ERROR) return -ECHILD;
        if (sim.mode == NORMAL || sim.killed || (sim.term && sim.mode != STUCK)) return 123;
        return 0;
    }
    assert(call == SYS_kill);
    if (b == SIGTERM) { assert(!sim.term); sim.term++; sim.stopped = now_us(); }
    else {
        assert(b == SIGKILL && sim.term && now_us() - sim.stopped >= TG_AVATAR_N3_STOP_MS * 1000ULL);
        sim.killed++;
    }
    return 0;
}
#include "s2_avatar.h"

static sdr_cmd_cursor begin(int mode) {
    memset(&sim, 0, sizeof sim);
    sim.mode = mode;
    sim.us = 1000000;
    g_avatar = g_four_hot = 0;
    unlink(PATH_ANALOG_CMD);
    append("avatar-start\n");
    return (sdr_cmd_cursor){ sizeof("avatar-start\n") - 1, 0 };
}

int main(void) {
    sdr_cmd_cursor cur = begin(NORMAL);
    int *busy[] = { &g_avatar, &four_owned, &g_rf_hooked, &g_spec_pending, &g_shm,
                    &g_dvr_recording, &g_dvr_want, &g_bb_active, &g_bb_paused };
    for (size_t i = 0; i < sizeof busy / sizeof *busy; i++) {
        *busy[i] ^= 1;
        avatar_session(&cur, now_us(), 7);
        *busy[i] ^= 1;
    }
    temp = N3_HOT_C;
    avatar_session(&cur, now_us(), 7);
    temp = 0;
    sim.denied = 1;
    avatar_session(&cur, now_us(), 7);
    sim.denied = 0;
    append("set-mode digital\n");
    avatar_session(&cur, now_us(), 7);
    assert(!sim.started && !sim.locked);

    for (int mode = NORMAL; mode <= NO_CHILD; mode++) {
        cur = begin(mode);
        avatar_session(&cur, now_us(), 7);
        assert(sim.started == 1 && !sim.locked && !g_avatar && !sim.warnings);
        assert(sim.term == (mode == COMMAND || mode == HOT || mode == STUCK));
        assert(sim.killed == (mode == STUCK));
        if (mode == COMMAND) {
            assert(cur.discard_line);
            append("log\nset-mode digital\n");
            int fd = open(PATH_ANALOG_CMD, O_RDONLY);
            char buf[128];
            assert(sdr_cmd_read(fd, &cur, buf, sizeof buf) > 0);
            assert(!strcmp(buf, "set-mode digital\n") && sdr_cmd_has_digital(buf) && !cur.discard_line);
            close(fd);
        }
    }
    for (int marker = -1; marker <= 1; marker++) {
        cur = begin(marker ? NORMAL : WAIT_ERROR);
        sim.marker = marker;
        avatar_session(&cur, now_us(), 7);
        assert(g_avatar == -1 && sim.locked && !avatar_idle());
        if (marker) assert(sim.warnings);
        avatar_session(&cur, now_us(), 7);
        assert(sim.started == 1);
    }
    unlink(PATH_ANALOG_CMD);
    return 0;
}
