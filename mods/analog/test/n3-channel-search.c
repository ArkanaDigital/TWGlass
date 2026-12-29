// SPDX-License-Identifier: GPL-3.0-or-later
// Behind the N3 daemon (n3-radio.ts): both of its searches for a channel, with a camera on the air and
// without one, and with Wi-Fi beside it.
#define CHECK(x) do { if (!(x)) { err_str("failed: " #x "\n"); return 1; } } while (0)

int main(int argc, char **argv)
{
    int fd = -1;
    u32 band = 4u, ch = 0u, mhz = 5658u;
    s32 db = 0;
    (void)argc;
    radio.dir = argv[1];
    CHECK(!ensure_analog_rf(&fd));
    CHECK(!run_live_scan(fd, 0, &band, &ch, &db) && band == 4u && ch == 0u);
    CHECK(!quick_scan_raceband(fd, &band, &ch, &mhz) && mhz == 5658u);
    radio.wifi = 5785;
    CHECK(!run_live_scan(fd, 0, &band, &ch, &db) && band == 4u && ch == 0u);
    CHECK(!quick_scan_raceband(fd, &band, &ch, &mhz) && mhz == 5658u);
    for (u32 b = 0u; b < 5u; b++)
        for (u32 c = 0u; c < 8u; c++) {
            radio.camera[0].mhz = (int)BAND_FREQ[b][c];
            radio.camera[0].db = 30;
            CHECK(run_live_scan(fd, 0, &band, &ch, &db) && BAND_FREQ[band][ch] == BAND_FREQ[b][c]);
            if (b == 4u) CHECK(quick_scan_raceband(fd, &band, &ch, &mhz) && mhz == BAND_FREQ[b][c]);
        }
    CHECK(!scan_allowed("find-start common", 1) && scan_allowed("find-start common", 0));
    CHECK(!scan_allowed("spectrum all", 0) && scan_allowed("spectrum all", 1));
    CHECK(!scan_allowed("spectrum bad", 1) && !scan_allowed("find-start", 0));
    g_dvr_want = 1;
    CHECK(!scan_allowed("spectrum common", 1) && !scan_allowed("find-start all", 0));
    g_dvr_want = 0;
    g_dvr_recording = 1;
    CHECK(!scan_allowed("spectrum all", 1) && scan_allowed("search common", 1));
    g_dvr_recording = 0;
    spectrum_bin bins[88];
    u32 count = spectrum_channels(bins, 0);
    CHECK(count == 46 && !spectrum_extreme(bins, count, 0)); /* omit H8, deduplicate R7 and F8 */
    bins[0].db = -103; bins[1].db = -52;
    CHECK(spectrum_extreme(bins, count, 1) == bins+1 && spectrum_extreme(bins, count, 0) == bins);
    count = spectrum_channels(bins, 1);
    CHECK(count > 46 && count <= 88);
    for (u32 i = 0; i < count; i++)
        CHECK(!bins[i].db && mhz_to_nf(bins[i].mhz) && (!i || bins[i-1].mhz < bins[i].mhz));

    s64 journal = sys_open(PATH_ANALOG_CMD, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(journal >= 0);
    sys_close((int)journal);
    const u32 seq = g_shm->commit_seq;
    const u64 start = now_us();
    run_spectrum(fd, 0, 0);
    const u64 took = now_us() - start;
    CHECK(took >= N3_SPECTRUM_MS*1000ULL && took < N3_SPECTRUM_MS*1000ULL + 300000u);
    CHECK(g_shm->mode == 2 && g_shm->commit_seq > seq + 2);
    CHECK(g_shm->slot[g_shm->active_slot].fmt & SHM3_FMT_UI);
    s64 flag = sys_open(PATH_ANALOG_ON, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(flag >= 0);
    sys_close((int)flag);
    u32 after = g_shm->commit_seq;
    run_spectrum(fd, 0, 0);
    CHECK(g_shm->commit_seq == after);
    sys_unlink(PATH_ANALOG_ON);
    radio.control[0].at = radio.time + 500000;
    radio.control[0].line = "set-mode digital\n";
    const u64 before = now_us();
    run_spectrum(fd, 0, 0);
    CHECK(g_shm->commit_seq > after && now_us() - before < 1000000u);
    /* Cancellation does not consume the request to leave analog. */
    sdr_cmd_cursor cursor = {0,0};
    char line[64];
    journal = sys_open(PATH_ANALOG_CMD, O_RDONLY, 0);
    CHECK(sdr_cmd_read((int)journal, &cursor, line, sizeof(line)) > 0 && sdr_cmd_has_digital(line));
    sys_close((int)journal);
    close_sparrow2_bulk10(fd);
    return 0;
}
