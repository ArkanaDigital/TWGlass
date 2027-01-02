/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* ---- the receiver ---- */

static int g_ctl = -1;                          /* the receiver's stdin */
static int g_orders;
static int g_restart, g_scan;                   /* asked for: the receiver ends and starts again; it looks how busy the channels are first (1), or calls the VTX on each (2) */
static struct { int channel, quality, antennas, fcc, autoch; } g_with;   /* what the running one was started with */
static int g_osd_said;                          /* what it was told last of the flight controller's OSD (osd_order()), + 2; 0: nothing yet */

static pid_t start(int *rfd, int seconds) {
    int p[2], q[2];
    if (pipe2(p, O_CLOEXEC) != 0) return -1;
    if (pipe2(q, O_CLOEXEC) != 0) { close(p[0]); close(p[1]); return -1; }
    char ant[16], secs[24], mhz[24], set[32], vtx[32], own[32], id[12] = "none", size[24], scan[96], tables[] = "--tables=" TABLES;
    const int quality = M.mode_q ? M.mode_q - 1 : C.quality;          /* a mode under way: with its bitrate at once (else first the old one's width, and then the change again) */
    read_config("antennas", ant, sizeof ant, "All four");
    snprintf(secs, sizeof secs, "--seconds=%d", seconds);
    const char *va = !strncmp(ant, "Antenna 0", 9) ? "--view-ant=0" : !strncmp(ant, "Antenna 1", 9) ? "--view-ant=1" : "--view-ant=2";
    /* the channel: we listen 3 MHz over it, and the beacon says it (MHz - 4900) */
    const int f = ml_channels[L.channel].mhz, a = f - 4900;
    snprintf(mhz, sizeof mhz, "--mhz=%d", f + 3);
    snprintf(set, sizeof set, "--settings=%02x%02x41", a & 255, 0xbc | a >> 8);
    const char *arg[56];
    int n = 0;
#define ARG(s) (arg[n++] = (s))
    ARG("fpvos_view"); ARG("ml-link"); ARG(tables); ARG(secs);
    /* bench, only with the transmitter off: more words for the receiver (a pretended VTX, recorded video), from the environment, and another build of it */
    static char bench[600];
    const char *const more = g_dry ? getenv("AVATAR_BENCH") : NULL, *const other = g_dry ? getenv("AVATAR_VIEW") : NULL;
    if (more) { ARG("--view"); ARG("--view-delay=2"); }
    else if (g_dry) ARG("--view-now");
    else { ARG("--live-tx"); ARG("--tx-gain=0x0a"); ARG("--view"); ARG("--view-delay=2"); ARG("--view-agc=up"); }   /* (not --view-agc: its first order ends the radio core's own, faster gain control) */
    ARG("--view-dsp=1"); ARG("--view-decode"); ARG(va);
    ARG(quality == 3 ? g_dry && !more ? "--view-mod=6" : "--view-mod=8" : quality == 2 ? "--view-mod=6" : quality ? "--view-mod=4" : "--view-mod=2");   /* the modulation asked for in the beacon; the VTX's video rate follows it (8, 16, 24 Mbit/s: AVATAR-SBC-VRX's docs/RESEARCH.md); 8: 64-QAM in the 40 MHz channel, 50 Mbit/s, where the VTX has one */
    if (!g_dry || more) ARG("--wide");
    /* tests from the shell, also live: banks counted as lost for 0.4 s again and again, and changes of channel that the VTX is not told of (numbers only) */
    static char lose[64], stay[24]; int w5[5]; const char *const test = getenv("AVATAR_TEST");
    if (test && sscanf(test, "%d,%d,%d,%d,%d", &w5[0], &w5[1], &w5[2], &w5[3], &w5[4]) == 5) {
        snprintf(lose, sizeof lose, "--view-wide-spoil=%d,%d,%d,%d", w5[0], w5[1], w5[2], w5[3]); ARG(lose);
        if (w5[4] > 0) { snprintf(stay, sizeof stay, "--view-stay=%d", w5[4]); ARG(stay); }
    }
    /* AVATAR_AWAY=FROM,FOR[,FROM,FOR...]: something in the way for so long; with a real VTX we are silent and deaf then. AVATAR_QUICK: the steps on the way back */
    static char gaps[160], quick[20]; const char *const away = getenv("AVATAR_AWAY"), *const steps = getenv("AVATAR_QUICK");
    if (away && *away && strlen(away) < sizeof gaps - 13 && strspn(away, "0123456789.,") == strlen(away)) { snprintf(gaps, sizeof gaps, "--view-away=%s", away); ARG(gaps); }
    static char ears[32]; const char *const kinds = getenv("AVATAR_EAR");                         /* AVATAR_EAR=LETTERS: what we do about each of them if the VTX is deaf then (--view-ear) */
    if (kinds && *kinds && strlen(kinds) < 13 && strspn(kinds, "0ns") == strlen(kinds)) { snprintf(ears, sizeof ears, "--view-ear=%s", kinds); ARG(ears); }
    if (steps && steps[0] >= '0' && steps[0] <= '2' && !steps[1]) { snprintf(quick, sizeof quick, "--view-quick=%s", steps); ARG(quick); }
    if (C.fcc) ARG("--fcc");                    /* the receiver itself allows no other channel and power without it */
    if (C.autoch) ARG("--auto-channel");
    ARG("--view-weigh=3"); ARG("--view-part=1");
#ifndef TG_AVATAR_N3
    ARG("--view-pace");
#endif
    ARG(mhz); ARG(set); ARG("--ctl");
    if (!C.antennas) ARG("--view-four");
    if (g_lease >= 0) ARG("--no-lease");
    snprintf(own, sizeof own, "--own=800602%s", own_read()); ARG(own);
    if (bound_read(id)) { snprintf(vtx, sizeof vtx, "--vtx=%s", id); ARG(vtx); }
    if (!L.size) {                              /* the picture's size when it was last seen: the decoder opens for it */
        char name[96], line[80];
        _Static_assert(sizeof name >= sizeof DATA_DIR "/vtx-01234567.conf", "the path is cut off");
        snprintf(name, sizeof name, DATA_DIR "/vtx-%.8s.conf", id);
        FILE *f = fopen(name, "re");
        while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "size=", 5)) L.size = atoi(line + 5);
        if (f) fclose(f);
    }
    if (L.size == 720) { snprintf(size, sizeof size, "--view-size=720"); ARG(size); }
    static int begun;                           /* before the first call the air is listened to, and the quietest channel taken. (Later the VTX's own signal would be in it) */
    const int pick = !begun && !g_scan && C.autoch;
    begun = 1;
    if (g_scan || pick) {                       /* to find the VTX: the channel in use first */
        snprintf(scan, sizeof scan, g_scan == 2 ? "--hunt=" : "--scan=");
        for (int i = 0, n_ = 0; i < AV_CHANNELS; i++) {
            const int k = g_scan == 2 ? (L.channel + i) % AV_CHANNELS : i;
            if (mlc_allowed(k, C.fcc)) snprintf(scan + strlen(scan), sizeof scan - strlen(scan), "%s%d", n_++ ? "," : "", ml_channels[k].mhz + 3);
        }
        ARG(scan);
        if (pick) ARG("--pick-channel");
    }
    static char warm[24]; const char *const add = g_dry ? getenv("AVATAR_HEAT") : NULL;          /* AVATAR_HEAT=N, transmitter off: the warnings, as if the radio were N C hotter */
    if (add && strlen(add) < 4 && strspn(add, "0123456789") == strlen(add) && *add) { snprintf(warm, sizeof warm, "--heat-add=%s", add); ARG(warm); }
    if (more) {
        snprintf(bench, sizeof bench, "%s", more);
        for (char *k = strtok(bench, " "); k && n < 54; k = strtok(NULL, " ")) ARG(k);
    }
#undef ARG
    arg[n] = NULL;
    const pid_t parent = getpid(), pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); close(q[0]); close(q[1]); return -1; }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGINT);        /* it must not go on without us */
        if (getppid() != parent) _exit(0);
        dup2(q[0], 0);
        dup2(p[1], 1);
        dup2(p[1], 2);
#ifdef TG_AVATAR_N3
        close(q[0]); close(q[1]); close(p[0]); close(p[1]);
        (void)other;
        _exit(n3_receive(n, (char **)(uintptr_t)arg));
#else
        if (avatar_pass_radio(g_radio) < 0) _exit(127);
        setpgid(0, 0);
        execv(other ? other : VIEW, (char *const *)(uintptr_t)arg);
        _exit(127);
#endif
    }
    close(p[1]);
    close(q[0]);
    *rfd = p[0];
    if (g_ctl >= 0) close(g_ctl);
    g_ctl = q[1];
    (void)fcntl(g_ctl, F_SETFL, O_NONBLOCK);
    logf_("started: %s, %d MHz%s%s (pid %d)", mlc_name(L.channel, C.fcc), f, C.fcc ? ", FCC mode" : "", g_dry ? ", DRY RUN (transmitter off)" : "", (int)pid);
    g_with.channel = L.channel; g_with.quality = quality; g_with.antennas = C.antennas; g_with.fcc = C.fcc; g_with.autoch = C.autoch; g_osd_said = 0;
    L.scanning = g_scan == 1 || pick; L.hunt = g_scan == 2 ? L.channel + 1 : 0;
    g_scan = g_restart = g_other_size = 0;
    return pid;
}

/* ---- what the menu asks for ---- */

static int do_order(const char *text) {
    char line[80];
    if (g_ctl < 0) return 0;
    const int id = ++g_orders, n = snprintf(line, sizeof line, "%d %s\n", id, text);
    if (n >= (int)sizeof line || write(g_ctl, line, (size_t)n) != n) return 0;
    logf_("menu: order %d: %s", id, text);
    return id;
}
