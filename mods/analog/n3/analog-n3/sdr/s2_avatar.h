/* SPDX-License-Identifier: GPL-3.0-or-later
 * The daemon is the only switch arbiter. tw-avatar asks on the goggles
 * before starting its receiver, and keeps the menu responsive during restore. */
#ifndef S2_AVATAR_H
#define S2_AVATAR_H

static void avatar_status(int state, u64 start, u32 frames)
{
    __atomic_store_n(&g_avatar, state, __ATOMIC_RELEASE);
    write_analog_status(0, -110, frames, (u32)((now_us() - start) / 1000000ULL));
}

static int avatar_idle(void)
{
    return !g_avatar && !four_owned && !g_rf_hooked && !g_spec_pending && !g_shm &&
        !__atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&g_dvr_want, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&g_bb_active, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&g_bb_paused, __ATOMIC_ACQUIRE) && read_soc_temp_c() < N3_HOT_C;
}

static void avatar_session(sdr_cmd_cursor *cursor, u64 start, u32 frames)
{
    if (!avatar_idle()) return;
    const int journal = (int)sys_open(PATH_ANALOG_CMD, O_RDONLY | O_NONBLOCK, 0);
    if (journal < 0) return;
    if (sys_lseek(journal, 0, SEEK_END) != cursor->offset || four_lock() < 0) {
        sys_close(journal);
        return;
    }
    avatar_status(1, start, frames);
    const s64 child = sc6(SYS_clone, SIGCHLD, 0, 0, 0, 0, 0);
    if (!child) {
        const char *argv[] = { N3_AVATAR_EXE, NULL }, *env[] = { NULL };
        sys_close(journal);
        sc6(SYS_execve, (u64)argv[0], (u64)argv, (u64)env, 0, 0, 0);
        sc6(SYS_exit_group, 127, 0, 0, 0, 0, 0);
    }
    u64 stopping = 0, next = 0;
    int status = 0;
    while (child > 0) {
        s64 done = sc6(SYS_wait4, child, (u64)&status, WNOHANG, 0, 0, 0);
        if (done == -4) continue;
        if (done == child) break;
        if (done < 0) {
            sys_close(journal);
            avatar_status(-1, start, frames);
            return;
        }
        const u64 now = now_us();
        if (now >= next) {
            avatar_status(1, start, frames);
            next = now + TG_AVATAR_GUARD_MS * 1000ULL;
        }
        /* Only the in-goggles viewer handles tuning. A competing command
         * ends this session, and is never replayed on the stock radio. */
        if (!stopping && (sys_lseek(journal, 0, SEEK_END) != cursor->offset || __atomic_load_n(&g_four_hot, __ATOMIC_ACQUIRE))) {
            sc6(SYS_kill, child, SIGTERM, 0, 0, 0, 0);
            stopping = now;
        }
        if (stopping && now - stopping > TG_AVATAR_N3_STOP_MS * 1000ULL)
            sc6(SYS_kill, child, SIGKILL, 0, 0, 0, 0);
        sleep_ms(100);
    }
    sdr_cmd_tail(journal, cursor);
    char last;
    if (cursor->offset && (sys_lseek(journal, cursor->offset - 1, SEEK_SET) < 0 ||
        sys_read(journal, &last, 1) != 1 || last != '\n')) cursor->discard_line = 1;
    sys_close(journal);

    /* The loader removes this marker only after the stock USB device
     * reappears. Never unlock or start another mode on an uncertain radio. */
    const int marker = (int)sys_open(N3_RF_LOCK "/" TG_AVATAR_N3_ACTIVE, O_RDONLY, 0);
    if (marker >= 0) sys_close(marker);
    if (marker != -2) {
        err_str("[avatar] DJI restore unconfirmed. Power-cycle the goggles.\n");
        avatar_status(-1, start, frames);
        return;
    }
    four_unlock();
    avatar_status(0, start, frames);
}
#endif
