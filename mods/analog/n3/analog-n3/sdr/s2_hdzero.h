/*
 * s2_hdzero.h: the daemon's HDZero session. The radio's packets go through a pipe to the decoder, a second
 * process of the same program (mods/hdzero/n3/decode.c). Included by s2_sdr_daemon.c and, with a radio and
 * a decoder of its own, by mods/hdzero/test/n3-session.c.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */
#ifndef S2_HDZERO_H
#define S2_HDZERO_H

/* Never insert FM gap fills into IQ. A full pipe can only skip a whole IQP packet: the sequence gap then tells the
 * decoder to start a new lock. */
static void hdz_push(u8 *src, u32 n)
{
    // One write per packet, two whole pipe pages. USB reads cut packets at
    // 2 KiB, and writing the pieces left half-empty pages: the pipe then
    // refused a write its fill level allowed (N3 bench 2026-12-17).
    static u8 pkt[HDZ_PACKET_BYTES] __attribute__((aligned(64)));
    while (n) {
        u32 take = HDZ_PACKET_BYTES - g_hdz_offset;
        if (take > n) take = n;
        u8 *whole = src;
        if (take != HDZ_PACKET_BYTES) {
            for (u32 i = 0u; i < take; i++) pkt[g_hdz_offset + i] = src[i];
            whole = pkt;
        }
        g_hdz_offset = (g_hdz_offset + take) % HDZ_PACKET_BYTES;
        src += take;
        n -= take;
        if (g_hdz_offset) break; /* the packet continues in the next USB read */
        const u32 level = hdz_radio_level(whole);
        // A gain step comes with an epoch's start: read the level in its last 4 ms.
        if (++g_hdz_count > HDZ_PACKETS - 16u && level > g_hdz_level) g_hdz_level = level;
        if (g_hdz_probe) {
            // The radio's ring still holds up to 2 ms from before the tune or the gain step.
            if (g_hdz_count > 8u) hdz_probe_packet(g_hdz_probe, whole);
            continue;
        }
        if (g_hdz_drop) continue;   /* no reader yet, or it is gone: only drain the epoch */
        ((u16 *)(void *)whole)[5] = (u16)g_hdz_mhz;   /* the header's peak, which the radio leaves at 0 */
        ((u32 *)(void *)whole)[3] = g_hdz_card;       /* and its count of lost samples */
        // Leave room for the partly consumed page at the pipe head.
        const int skip = g_hdz_capacity >= 2u * HDZ_PACKET_BYTES &&
            !sys_ioctl(g_hdz_fifo, FIONREAD, &g_hdz_used) && g_hdz_used > g_hdz_capacity - 2u * HDZ_PACKET_BYTES;
        g_hdz_skipped += (u32)skip;
        if (!skip && (g_hdz_wrote = sys_write(g_hdz_fifo, whole, HDZ_PACKET_BYTES)) != HDZ_PACKET_BYTES)
            g_hdz_drop = 1;
    }
}

/* Linux arm64 struct stat. Validate the private reader's FIFO both before
 * opening it and on the actual descriptor. The decoder alone removes it. */
struct hdz_stat { u64 dev, ino; u32 mode, nlink, uid, gid; u64 rest[12]; };
_Static_assert(sizeof(struct hdz_stat) == 128, "arm64 stat");

static int hdz_fifo_open(void)
{
    struct hdz_stat path, opened;
    if (sc6(SYS_newfstatat, (u64)AT_FDCWD, (u64)N3_IQP_FIFO, (u64)&path, AT_SYMLINK_NOFOLLOW, 0, 0) ||
        path.mode != (S_IFIFO | 0600u) || path.nlink != 1u || path.uid != sc6(SYS_geteuid, 0, 0, 0, 0, 0, 0))
        return -1;
    int fd = (int)sys_open(N3_IQP_FIFO, O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0);
    if (fd < 0) return -1;
    if (sc6(SYS_fstat, (u64)fd, (u64)&opened, 0, 0, 0, 0) || path.dev != opened.dev ||
        path.ino != opened.ino || path.mode != opened.mode || path.uid != opened.uid || opened.nlink != 1u) {
        sys_close(fd);
        return -1;
    }
    return fd;
}

/* The menu's lines for a running session leave what it wants in g_hdz_want. Any other control, Back and the return
 * to DJI among them, ends the session: 1. */
static int hdz_asked(int journal, sdr_cmd_cursor *cursor)
{
    char lines[256];
    if (sys_lseek(journal, 0, SEEK_END) == cursor->offset) return 0;
    if (sdr_cmd_read(journal, cursor, lines, sizeof lines) < 0) return 1;
    for (char *line = lines, *next; *line; line = next) {
        for (next = line; *next && *next != '\n'; next++) {}
        if (*next) *next++ = 0;
        if (starts_with(line, "hdzero-channel ") && hdz_ch_index(parse_dec(line + 15)) >= 0)
            g_hdz_want = (u32)parse_dec(line + 15);
        else if (streq(line, "hdzero-search")) g_hdz_want = 1u;
        else if (!streq(line, "hdzero-start")) return 1;
    }
    return 0;
}

static int hdz_reader_gone(void)
{
    struct pollfd pfd = { g_hdz_fifo, POLLOUT, 0 };
    struct timespec ts = {0, 0};
    return sc6(SYS_ppoll, (u64)&pfd, 1, (u64)&ts, 0, 8, 0) < 0 || (pfd.revents & (POLLERR | POLLHUP));
}

static int hdz_cancelled(int journal, sdr_cmd_cursor *cursor, u64 deadline)
{
    return now_us() >= deadline || hdz_asked(journal, cursor) || hdz_reader_gone();
}

/* One line per session stage in sdr-daemon.log: a refused or silent session
 * otherwise looks the same from the decoder's side. */
static void hdz_log(const char *stage, u64 a, s64 b)
{
    char line[128], *p = buf_str(line, "hdzero: ");
    p = buf_str(p, stage); p = buf_str(p, " ");
    p = buf_u64(p, a);     p = buf_str(p, " ");
    p = buf_s64(p, b);     p = buf_str(p, "\n");
    out_str(line);
}

/* The channel page of the menu and of a search, kept as on Goggles 3 (mods/hdzero/channel_conf.h). */
#define PATH_HDZERO_CONF ODJI_DIR "/hdzero.conf"
static u32 hdz_saved_channel(void)
{
    char conf[64];
    const s64 fd = sys_open(PATH_HDZERO_CONF, O_RDONLY, 0);
    const s64 n = fd < 0 ? 0 : sys_read((int)fd, conf, sizeof conf - 1u);
    if (fd >= 0) sys_close((int)fd);
    conf[n > 0 ? n : 0] = 0;
    for (const char *p = conf; *p; p++)
        if (starts_with(p, "freq_mhz=") && hdz_ch_index(parse_dec(p + 9)) >= 0) return (u32)parse_dec(p + 9);
    return N3_CHANNEL_MHZ;
}

static void hdz_save_channel(void)
{
    char conf[64], *p = buf_str(conf, "channel=");
    p = buf_str(p, hdz_ch_label((int)g_hdz_mhz)); p = buf_str(p, "\nfreq_mhz=");
    p = buf_u64(p, g_hdz_mhz);                    p = buf_str(p, "\n");
    write_file_atomic(PATH_HDZERO_CONF ".tmp", PATH_HDZERO_CONF, conf, (size_t)(p - conf));
}

extern int hdz_start_decoder(int *pid, unsigned mhz);
extern int hdz_finish_decoder(int pid);

// The gain follows the level as in Analog, within limits of its own. The radio's
// noise falls with the gain down to index 20, so index 10 costs no range. At the
// lower limit that noise is 32 dB below the signal, and peaks are pressed from a
// level of 400 on. Each step spoils up to five symbols of a picture: few steps.
#define HDZ_GAIN    0x0c0bu
#define HDZ_LEVEL_HI 320u
#define HDZ_LEVEL_LO 50u

/* 64 packets, 17 ms. */
static int hdz_epoch(int fd, struct odji_rsp *rsp)
{
    g_hdz_level = g_hdz_count = 0u;
    if (s2_cmd_stream_to_ring(fd, CMD_HDZ_IQP, HDZ_WIRE_TOTAL, 0, 0, rsp, 3000)) return -1;
    if (g_hdz_level && !g_hdz_probe) {
        if (!g_ch0_pending && !g_ch0_hold) {
            n3_ch0_update_atten();
            g_hdz_dbm = compute_rssi_dbm(g_hdz_level);
        }
        n3_ch0_agc(g_hdz_level);
        g_ch0_hot = -1;   // 16 dB between the limits: no swinging to guard against
    }
    return 0;
}

/* The next request brings this gain. */
static void hdz_gain(int idx)
{
    if (g_ch0_idx < 0) return;   /* the gain could not be read when the session began: left alone */
    g_ch0_idx = idx;
    g_ch0_pending = ch0_word(idx);
    g_ch0_m_pk = 0u;
    n3_ch0_update_atten();
}

/* 1: the radio answers, but it did not go there. */
static int hdz_tune(int fd, u32 mhz)
{
    const u32 nf = mhz_to_nf(mhz);
    for (unsigned tries = 0u; tries < 3u; tries++) {
        struct odji_rsp rsp;
        u32 tuned[2] = {0};
        if (s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tuned, sizeof tuned, 3000) || rsp.len != sizeof tuned) return -1;
        if (tuned[0] != nf) continue;
        g_hdz_mhz = mhz;
        hdz_gain(g_ch0_top);
        return 0;
    }
    return 1;
}

/* Tunes to the strongest HDZero camera, or back if there is none or a new control came in. One epoch per channel, and up
 * to two more at less gain where the level is too high to compare. */
static int hdz_search(int fd, int journal, const sdr_cmd_cursor *cursor)
{
    static hdz_probe_t heard;
    struct odji_rsp rsp;
    const u32 before = g_hdz_mhz;
    u32 best = 0u;
    s32 best_db = 0;
    float best_tilt = 0;
    int rc = 0;
    for (int i = 0; !rc && i < HDZ_NUM_CH; i++) {
        if (sys_lseek(journal, 0, SEEK_END) != cursor->offset) { best = 0u; break; }
        const u32 mhz = (u32)HDZ_CH[i].freq_mhz;
        if ((rc = hdz_tune(fd, mhz)) > 0) { rc = 0; continue; }
        if (rc) break;
        for (;;) {
            mset(&heard, 0, sizeof heard);
            g_hdz_probe = &heard;
            rc = hdz_epoch(fd, &rsp);
            g_hdz_probe = NULL;
            if (rc || g_hdz_level < HDZ_LEVEL_HI || g_ch0_idx < 0 || g_ch0_idx >= g_ch0_max) break;
            hdz_gain(g_ch0_idx + 20 < g_ch0_max ? g_ch0_idx + 20 : g_ch0_max);
        }
        const float score = hdz_probe_score(&heard), tilt = hdz_probe_tilt(&heard);
        const s32 db = approx_20log10(g_hdz_level + 1u) + g_ch0_atten_db;
        if (rc || score < HDZ_CAMERA) continue;
        hdz_log("search heard, dB", mhz, db);
        // A camera is heard on its neighbours too, up to 10 MHz away. Its own channel is the one it fills evenly.
        const int beside = best && mhz < best + 12u && best < mhz + 12u;
        if (!best || (beside ? tilt < best_tilt : db > best_db)) { best = mhz; best_db = db; best_tilt = tilt; }
    }
    hdz_log("search found, instead of", best, before);
    return rc ? rc : hdz_tune(fd, best ? best : before);
}

/* As many epochs as the kernel gives, up to four: a full pipe costs the decoder its lock. With the radio a two-epoch
 * pipe overflowed three times in 121 s, by about 54 packets each time (N3 2026-12-18): the decoder had stopped for
 * some 60 ms. It catches up faster than the samples arrive. */
static void hdz_feed(int fifo)
{
    s64 size = -1;
    for (u32 epochs = 4u; size < 0 && epochs; epochs >>= 1)
        size = sc6(SYS_fcntl, fifo, F_SETPIPE_SZ, epochs * HDZ_WIRE_TOTAL, 0, 0, 0);
    if (size < 0) size = sc6(SYS_fcntl, fifo, F_GETPIPE_SZ, 0, 0, 0, 0);
    hdz_log("pipe bytes", size > 0 ? (u64)size : 0u, 0);
    g_hdz_capacity = size > 0 ? (u32)size : 0u;
    g_hdz_offset = 0u;
    g_hdz_drop = 0;
    __atomic_store_n(&g_hdz_fifo, fifo, __ATOMIC_RELEASE);
}

/* Beside the radio's interrupts, which are all on core 0: the decoder's sample threads have the other cores, and DJI's
 * kernel stops every real-time thread of a core once they ran 950 ms of a second together (docs/safety.md, 2026-12-25).
 * What a pinned thread starts is pinned too, so never start anything while it is. */
static void hdz_pin(u64 cores)
{
    sc6(SYS_sched_setaffinity, 0, sizeof cores, (u64)&cores, 0, 0, 0);
}

static void hdz_status(u64 t_start, u32 frames)
{
    g_hdz_card = 1u | hud_flags(0) | (u32)g_hdz_dbm << 24;
    write_analog_status(g_hdz_dbm > LINK_DBM, g_hdz_dbm, frames, (u32)((now_us() - t_start) / 1000000ULL));
}

static void hdz_live(sdr_cmd_cursor *cursor, u64 t_start, u32 frames, int continuous, int onboard)
{
    int child = -1, fd = -1;
    int journal = (int)sys_open(PATH_ANALOG_CMD, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0);
    struct hdz_stat st;
    if (journal < 0 || ignore_signal(SIGPIPE) || g_spec_pending || g_shm ||
        __atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE) || __atomic_load_n(&g_dvr_want, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&g_bb_active, __ATOMIC_ACQUIRE) || !__atomic_load_n(&g_bb_paused, __ATOMIC_ACQUIRE) ||
        sc6(SYS_newfstatat, (u64)AT_FDCWD, (u64)PATH_SHM_BIN, (u64)&st, AT_SYMLINK_NOFOLLOW, 0, 0) != -2 ||
        (onboard && sc6(SYS_newfstatat, (u64)AT_FDCWD, (u64)N3_IQP_FIFO, (u64)&st, AT_SYMLINK_NOFOLLOW, 0, 0) != -2) ||
        sys_lseek(journal, 0, SEEK_END) != cursor->offset) {
        hdz_log("receiver not idle, journal fd", (u64)(journal >= 0), g_shm ? 1 : 0);
        if (journal >= 0) sys_close(journal);
        return;
    }
    g_hdz_mhz = onboard ? hdz_saved_channel() : N3_CHANNEL_MHZ;
    g_hdz_want = 0u;
    g_hdz_dbm = -110;
    int fifo = onboard ? hdz_start_decoder(&child, g_hdz_mhz) : hdz_fifo_open();
    if (fifo < 0) {
        hdz_log("reader unavailable, onboard", onboard, fifo);
        sys_close(journal);
        return;
    }
    // Both the USB diagnostic and the local decoder use the same radio
    // ownership, transfer and recovery path. Never change the Analog tuning.
    __atomic_store_n(&g_hdz_onboard, onboard, __ATOMIC_RELAXED);
    __atomic_store_n(&g_hdz_tuning, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_hdz_fifo, fifo, __ATOMIC_RELEASE);
    hdz_status(t_start, frames);
    u64 deadline = now_us() + N3_SETUP_MS * 1000ULL;
    struct odji_rsp rsp = {0};
    u32 bw = 0u, tuned[2] = {0}, epoch = 0;
    const u32 analog_gain = g_ch0_gain, analog_hi = g_ch0_agc_pk_hi, analog_lo = g_ch0_agc_pk_lo;
    g_stream_err_site = 0u;
    if (ensure_analog_rf(&fd) || hdz_cancelled(journal, cursor, deadline)) { hdz_log("radio setup ended, fd", (u64)(fd >= 0), 0); goto restore; }
    // A Narrow signal needs the 20 MHz of the radio's second scan slot. The
    // request for 20 MHz sets that slot's code, which it takes when it changes.
    // On its first slot the radio fills the ring at half the rate and an epoch
    // of 17 ms takes 34. Check that before the decoder gets samples: the slot
    // change interrupts the stream for longer than it waits.
    int slot = 0;
    const u32 nf = mhz_to_nf(g_hdz_mhz);
    g_usb_2k_framing = g_spec_disabled = 0;
    g_hdz_drop = 1;
    g_hdz_offset = 0u;
    g_ch0_gain = HDZ_GAIN;
    g_ch0_agc_pk_hi = HDZ_LEVEL_HI;
    g_ch0_agc_pk_lo = HDZ_LEVEL_LO;
    g_ch0_max = CH0_MAX_IDX;
    g_ch0_steady = 1;
    for (unsigned attempt = 0; attempt < 3u && !slot; ++attempt) {
        hdz_status(t_start, frames);
        int rc = -1;
        if (s2_cmd(fd, CMD_SET_BW, 5u, 0, 0, 0, &rsp, &bw, sizeof bw, 3000) || rsp.status || rsp.len != sizeof bw ||
            !(rc = n3_scan_slot(fd, 1u)) ||
            s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tuned, sizeof tuned, 3000) || rsp.len != sizeof tuned ||
            hdz_cancelled(journal, cursor, deadline)) { hdz_log("tune refused, slot status", (u64)(rc + 1), rsp.status); goto restore; }
        n3_ch0_gain_apply(fd);
        u64 mark = 0u;
        mset(g_hdz_why, 0, sizeof g_hdz_why);
        for (unsigned i = 0; i < 5u; ++i) {
            if (i == 1u) mark = now_us();
            if (hdz_epoch(fd, &rsp)) { hdz_log("stream refused, status", rsp.status, 0); goto restore; }
        }
        const u64 ms = (now_us() - mark) / 1000u;
        hdz_log("second scan slot, ms for 4 epochs, channel", ms, tuned[0]);
        if (hdz_cancelled(journal, cursor, deadline)) goto restore;
        slot = ms < 4u * 26u && tuned[0] == nf;
    }
    if (!slot) goto report;
    __atomic_store_n(&g_hdz_tuning, 0, __ATOMIC_RELAXED);
    hdz_pin(1u);
    hdz_feed(fifo);
    g_hdz_skipped = g_hdz_slept = 0u;
    mset(g_hdz_why, 0, sizeof g_hdz_why);
    const u64 began = now_us();
    u64 fed = began;       /* since when this decoder gets them */
    u64 moved = began;     /* when a decoder last took samples */
    unsigned failed = 0u;
    deadline = began + (continuous ? N3_STALLED_MS : N3_BENCH_MS) * 1000ULL;
    for (; !hdz_asked(journal, cursor); ++epoch) {
        if (!(epoch & 31u)) hdz_status(t_start, frames);
        const u64 now = now_us();
        if (g_hdz_drop || now >= deadline || hdz_reader_gone()) {
            // The bench is over, or its decoder left. A session's own decoder
            // is replaced. Its last picture stays on the panel until the new
            // one has something to show. After three that took no samples for
            // even a second there is a reason that will not go away.
            if (g_hdz_drop) hdz_log("pipe write ended the stream, bytes waiting, result", g_hdz_used, g_hdz_wrote);
            failed = moved > fed + 1000000u ? 1u : failed + 1u;
            hdz_log("decoder left or stopped, times in a row, after ms", failed, (s64)((now - fed) / 1000u));
            if (child < 0 || failed > 3u) break;
            // Take the queued epoch first: the radio cannot keep it for as long as this may take.
            if (g_spec_pending && spec_consume(fd, 3000)) break;
            hdz_pin(~0ULL);
            // One that hangs must not tidy up now: the next goes on in its picture file.
            sc6(SYS_kill, (u64)child, 9u, 0, 0, 0, 0);
            sys_close(fifo);
            hdz_log("local decoder exit", 0, hdz_finish_decoder(child));
            child = -1;
            fifo = hdz_start_decoder(&child, g_hdz_mhz);
            if (fifo < 0) break;
            hdz_pin(1u);
            hdz_feed(fifo);
            fed = moved = now_us();
            deadline = fed + 2u * N3_STALLED_MS * 1000ULL;   /* it has to start first */
        }
        if (g_hdz_want) {
            const u32 want = g_hdz_want, before = g_hdz_mhz;
            g_hdz_want = 0u;
            if (want == 1u) {
                // The decoder shows SEARCHING for a packet from "channel 1", until it gets samples again.
                if (g_spec_pending && spec_consume(fd, 3000)) break;
                static u32 mark[HDZ_PACKET_BYTES / 4u] __attribute__((aligned(64))) = { 0x31505149u, 0x28u << 16, HDZ_PAIRS };
                g_hdz_mhz = 1u;
                hdz_push((u8 *)mark, sizeof mark);
                g_hdz_mhz = before;
                __atomic_store_n(&g_hdz_searching, 1, __ATOMIC_RELAXED);
                hdz_status(t_start, frames);
            }
            int rc = want == 1u ? hdz_search(fd, journal, cursor) : hdz_tune(fd, want);
            if (rc > 0) {
                hdz_log("channel not taken, back to", want, before);
                rc = hdz_tune(fd, before);
            }
            __atomic_store_n(&g_hdz_searching, 0, __ATOMIC_RELAXED);
            if (rc) { hdz_log("channel change failed", want, rc); break; }
            if (onboard) hdz_save_channel();
            hdz_status(t_start, frames);
            if (continuous) deadline = now_us() + N3_STALLED_MS * 1000ULL;
        }
        const u32 skipped = g_hdz_skipped;
        n3_ch0_gain_retry(fd);
        if (hdz_epoch(fd, &rsp)) break;
        // Only progress extends a continuous session. A hung decoder can
        // leave its FIFO open while every full packet gets skipped.
        if (g_hdz_skipped - skipped < HDZ_PACKETS) {
            moved = now_us();
            if (continuous) deadline = moved + N3_STALLED_MS * 1000ULL;
        }
    }
    hdz_log("stream epochs, ms", epoch, (s64)((now_us() - began) / 1000ULL));
    if (g_stream_err_site) hdz_log("stream stopped at site, code", g_stream_err_site, g_stream_err_rc);
report:
    hdz_log("gaps: control rewritten, ring lap", g_hdz_why[0], g_hdz_why[1]);
    hdz_log("gaps: receiver paused, ring overrun", g_hdz_why[2], g_hdz_why[3]);
    hdz_log("packets skipped for a full pipe", g_hdz_skipped, 0);
    hdz_log("last level, gain index", g_hdz_level, g_ch0_idx);
    // An epoch is 17 ms: how many of them the radio's task slept shows the time it has left.
    hdz_log("radio's sleeps of 1 ms, copy through fast RAM", g_hdz_slept, g_hdz_fast);
restore:
    hdz_pin(~0ULL);
    if (fifo >= 0) sys_close(fifo);
    if (child > 0) hdz_log("local decoder exit", 0, hdz_finish_decoder(child));
    // A decoder that had to be stopped leaves its last picture on the panel.
    if (onboard) sys_unlink(PATH_SHM_BIN);
    // Reap any pipelined request. The decoder, not the Analog daemon, owns
    // the video mapping and will unmap it on EOF or on its own deadline.
    if (fd >= 0) close_sparrow2_bulk10(fd);
    g_usb_2k_framing = g_spec_disabled = 0;
    g_ch0_gain = analog_gain;
    g_ch0_agc_pk_hi = analog_hi;
    g_ch0_agc_pk_lo = analog_lo;
    g_ch0_max = CH0_AGC_MAX_IDX;
    g_ch0_steady = 0;
    g_ch0_pending = 0u;
    g_rf_hooked = run_rf_switch("revert") != 0;
    g_seize_on = g_seize_stub = 0;
    __atomic_store_n(&g_hdz_fifo, -1, __ATOMIC_RELEASE);
    /* Ignore controls queued for the old session. If the last append is
     * incomplete, also discard its tail when it arrives. */
    sdr_cmd_tail(journal, cursor);
    char last;
    if (cursor->offset && (sys_lseek(journal, cursor->offset - 1, SEEK_SET) < 0 ||
        sys_read(journal, &last, 1) != 1 || last != '\n')) cursor->discard_line = 1;
    sys_close(journal);
    write_analog_status(0, -110, frames, (u32)((now_us() - t_start) / 1000000ULL));
}

#endif
