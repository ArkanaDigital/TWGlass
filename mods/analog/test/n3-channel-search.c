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
    close_sparrow2_bulk10(fd);
    return 0;
}
