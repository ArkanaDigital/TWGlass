/* Offline fixture. Keep the gaps used by the grid and quick bar. */
#ifndef HDZ_CHANNELS_H
#define HDZ_CHANNELS_H
static const struct { const char *label; int freq_mhz; const char *band; } HDZ_CH[] = {
    { "R1", 5658, "Raceband" }, { "R4", 5769, "Raceband" },
    { "E1", 5705, "Extra" }, { "L4", 5473, "Lowband" }, { "L5", 5510, "Lowband" },
};
#define HDZ_NUM_CH ((int)(sizeof HDZ_CH / sizeof *HDZ_CH))
static inline int hdz_ch_index(int freq)
{
    for (int i = 0; i < HDZ_NUM_CH; i++) if (HDZ_CH[i].freq_mhz == freq) return i;
    return -1;
}
#endif
