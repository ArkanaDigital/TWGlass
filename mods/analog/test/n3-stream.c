// SPDX-License-Identifier: GPL-3.0-or-later
// Behind the N3 daemon (n3-radio.ts): its Analog stream while it is kept waiting at any moment, while its queued requests
// are refused, and while the gain has to follow the signal.
#define CHECK(x) do { if (!(x)) { err_str("failed: " #x "\n"); return 1; } } while (0)

int main(int argc, char **argv)
{
    struct odji_rsp rsp;
    int fd = -1, steps = 1;   /* the first word is the tune's own gain */
    (void)argc;
    radio.dir = argv[1];
    for (int i = 0; i < 45; i++) radio.step[i] = i % 5 ? 1.5 : 5;
    CHECK(!ensure_analog_rf(&fd));
    n3_ch0_gain_apply(fd);
    int idx = g_ch0_idx;
    CHECK(idx == 4);
    for (u32 i = 0; i < 600u; i++) {
        radio.stall = i < 200u ? 15e3 : 0;      /* a page read back from flash, at any moment */
        radio.every = 97e3;
        radio.refuse = i < 400u ? 0 : 3;
        radio.camera[0].mhz = radio.mhz;
        radio.camera[0].db = i / 50u % 2u ? 80 : 45;   /* near, far */
        CHECK(!s2_cmd_stream_to_ring(fd, CMD_IQ_FIELD_FM, 1u << 20, i < 300u ? 4u : 5u, 64u, &rsp, 3000));
        steps += g_ch0_idx != idx;
        idx = g_ch0_idx;
        if (i % 50u > 20u) CHECK(rsp.status >> 16 >= 100u && rsp.status >> 16 <= 620u);
    }
    char line[160], *p = buf_str(line, "blocks ");
    p = buf_u64(p, (u64)radio.epochs); p = buf_str(p, ", lost "); p = buf_u64(p, (u64)radio.lost);
    p = buf_str(p, ", gain steps ");   p = buf_u64(p, (u64)steps); p = buf_str(p, ", words ");
    p = buf_u64(p, (u64)radio.words);  buf_str(p, "\n");
    out_str(line);
    CHECK(!radio.lost && !radio.gaps);
    close_sparrow2_bulk10(fd);
    CHECK(steps > 20 && radio.words == steps && radio.gain == g_ch0_idx);
    return 0;
}
