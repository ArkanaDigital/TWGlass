/* SPDX-License-Identifier: AGPL-3.0-or-later */
static int read_bool(const char *key, int dflt) {
    char v[24];
    read_config(key, v, sizeof v, dflt ? "1" : "0");
    return v[0] == '1' || v[0] == 't' || v[0] == 'T' || !strcmp(v, "on");
}
static void config_load(void) {
    char v[32];
    read_config("quality", v, sizeof v, "40 MHz");
    C.quality = !strncmp(v, "40", 2) ? 3 : !strncmp(v, "64", 2) ? 2 : !strncmp(v, "16", 2);
    C.overlay = read_bool("overlay_logs", 0);
    C.feed = read_bool("feed", 1);
    C.debug = read_bool("debug", 0);
    C.osd = read_bool("osd", 1);
    C.ranging = read_bool("ranging", 1);
    C.weak = read_bool("weak_signal", 1);
    read_config("low_battery", v, sizeof v, "3.5 V");
    C.lowbat = (int)(atof(v) * 100 + 0.5);
    read_config("antennas", v, sizeof v, "All four");
    C.antennas = !strcmp(v, "Antenna 0") ? 2 : !strcmp(v, "Antenna 1") ? 3 : !strcmp(v, "Two");
    C.fcc = L.fcc = read_bool("fcc", 0);
    C.autoch = read_bool("auto_channel", 1);
    read_config("rec_device", v, sizeof v, "Both");
    C.recdev = !strncmp(v, "VTX", 3) ? MLV_VTX : !strncmp(v, "Goggles", 7) ? MLV_GOGGLES : MLV_BOTH;
    C.takeoff = read_bool("takeoff_rec", 1);
    /* MHz; until 0.6.2 it was the name in the CE list. One that is not allowed now (FCC turned off) is not used, but kept for later */
    read_config("channel", v, sizeof v, "5839");
    int at = mlc_at(atoi(v));
    for (int i = 0; i < AV_CHANNELS; i++) if (ml_channels[i].ce[0] && !strcmp(v, ml_channels[i].ce)) at = i;
    if (mlc_allowed(at, C.fcc)) L.channel = at;
    else if (!mlc_allowed(L.channel, C.fcc)) L.channel = MLC_CHP;
}
/* The number these goggles answer to, eight hex digits: a VTX is bound to it, so every pair of goggles needs its own. Made up once and kept; 19 02 as in every
 * number seen so far. (With the number of a Walksnail VRX in the file, the VTXs bound to that one are recognised here) */
static const char *own_read(void) {
    static char s[12];
    if (s[0]) return s;
    char line[32] = "";
    FILE *f = fopen(DATA_DIR "/own", "re");
    if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
    if (strspn(line, "0123456789abcdef") == 8 && strncmp(line, "ffffffff", 8) && strncmp(line, "00000000", 8)) { snprintf(s, sizeof s, "%.8s", line); return s; }
    unsigned r = 0;
    while (!(r & 0xffffu) || (r & 0xffffu) == 0xffffu) if (getentropy(&r, sizeof r) != 0) r = (unsigned)mono_ms() ^ (unsigned)getpid() << 5 ^ (unsigned)time(NULL);
    snprintf(s, sizeof s, "1902%04x", r & 0xffffu);
    f = fopen(DATA_DIR "/own.new", "we");
    const int ok = f && fprintf(f, "%s\n", s) > 0;
    if (!f || fclose(f) != 0 || !ok || rename(DATA_DIR "/own.new", DATA_DIR "/own") != 0) logf_("the goggles' own number could not be stored, a VTX bound now will not know them later: %s", strerror(errno));

    return s;
}
/* the VTX this one is bound to: eight hex digits */
static int bound_read(char out[12]) {
    char s[32] = "";
    FILE *f = fopen(DATA_DIR "/bound", "re");
    if (f) { if (!fgets(s, sizeof s, f)) s[0] = 0; fclose(f); }
    if (strspn(s, "0123456789abcdef") != 8) return 0;
    memcpy(out, s, 8);
    out[8] = 0;
    return 1;
}
static void bound_write(const char *id) {
    char old[12];
    if (bound_read(old) && !strcmp(old, id)) return;
    FILE *f = fopen(DATA_DIR "/bound.new", "we");
    const int ok = f && fprintf(f, "%s\n", id) > 0;
    if (!f || fclose(f) != 0 || !ok || rename(DATA_DIR "/bound.new", DATA_DIR "/bound") != 0) logf_("the bound VTX could not be stored: %s", strerror(errno));
    else logf_("VTX bound");
}

/* Every VTX that was bound or gave a picture here, one number a line, the last used one first. Any of them is recognised by its own number when it answers (the receiver), so
 * none has to be bound twice; the first one's picture size is what the decoder opens for */
#define SAVED_MOST 32
static char g_saved[SAVED_MOST][12]; static int g_saved_n;
static int vtx_ok(const char *id) { return strlen(id) == 8 && strspn(id, "0123456789abcdef") == 8 && strcmp(id, "ffffffff") && strcmp(id, "00000000"); }
static int saved_front(const char *id, int front) {            /* 1: the list is another one now */
    if (!vtx_ok(id)) return 0;
    int i = 0;
    while (i < g_saved_n && strcmp(g_saved[i], id)) i++;
    if (i < g_saved_n && (!front || !i)) return 0;
    if (i == g_saved_n) { if (g_saved_n < SAVED_MOST) g_saved_n++; else i--; }
    if (!front) { snprintf(g_saved[i], sizeof g_saved[i], "%.8s", id); return 1; }
    memmove(g_saved[1], g_saved[0], (size_t)i * sizeof g_saved[0]);
    snprintf(g_saved[0], sizeof g_saved[0], "%.8s", id);
    return 1;
}
static void saved_show(void) {
    size_t n = 0;
    L.saved[0] = 0;
    for (int i = 0; i < g_saved_n && n + 11 < sizeof L.saved; i++) n += (size_t)snprintf(L.saved + n, sizeof L.saved - n, "%s%s", i ? ", " : "", g_saved[i]);
}
static void saved_write(void) {
    FILE *f = fopen(DATA_DIR "/saved.new", "we");
    int ok = f != NULL;
    for (int i = 0; ok && i < g_saved_n; i++) ok = fprintf(f, "%s\n", g_saved[i]) > 0;
    if (!f || fclose(f) != 0 || !ok || rename(DATA_DIR "/saved.new", DATA_DIR "/saved") != 0) logf_("the list of VTXs could not be stored: %s", strerror(errno));
}
static void saved_load(void) {
    char s[32]; int changed = 0;
    FILE *f = fopen(DATA_DIR "/saved", "re");
    while (f && fgets(s, sizeof s, f)) { s[strcspn(s, "\r\n")] = 0; (void)saved_front(s, 0); }
    if (f) fclose(f);
    /* those of before 0.7.9: the one bound last, and each that has values stored */
    if (bound_read(s)) changed |= saved_front(s, 1);
    DIR *d = opendir(DATA_DIR);
    for (struct dirent *e; d && (e = readdir(d));) if (!strncmp(e->d_name, "vtx-", 4) && strlen(e->d_name) == 17 && !strcmp(e->d_name + 12, ".conf")) { snprintf(s, sizeof s, "%.8s", e->d_name + 4); changed |= saved_front(s, 0); }
    if (d) closedir(d);
    if (changed) saved_write();
    saved_show();

}
/* this one is bound, or gives a picture and has told its number */
static void saved_use(const char *id) {
    static char now_used[12];               /* asked in every round while there is a picture: the files are read when it is another one */
    if (!vtx_ok(id) || !strcmp(now_used, id)) return;
    snprintf(now_used, sizeof now_used, "%.8s", id);
    if (saved_front(id, 1)) { saved_write(); saved_show(); }
    bound_write(id);
}
