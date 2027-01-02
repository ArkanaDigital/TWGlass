/* SPDX-License-Identifier: AGPL-3.0-or-later */
static void rate_order(int again) {
    char t[16];
    if ((C.quality == g_with.quality && !again) || M.mode_q || g_ctl < 0) return;     /* (a mode under way ends with its own) */
    snprintf(t, sizeof t, "rate %d", 2 + 2 * C.quality);
    if (do_order(t)) g_with.quality = C.quality;
}
static void do_config(const char *key, const char *value, int restart) {
    save_later(key, value);
    logf_("menu: %s=%s", key, value);
    config_load();
    if (restart) g_restart = 1; else rate_order(!strcmp(key, "quality") && C.quality == 3 && L.wide == 2);      /* chosen again after it did not work */
}
static void channel_keep(int i, int restart) { char v[12]; snprintf(v, sizeof v, "%d", ml_channels[i].mhz); do_config("channel", v, restart); }
/* Chosen in the menu: then it is not chosen by itself any more. A linked VTX is told and goes there with us; else the receiver starts again on the new one, where the VTX finds it */
static void do_channel(int i) {
    if (!mlc_allowed(i, C.fcc)) return;
    if (C.autoch) do_config("auto_channel", "false", 0);
    if (!strcmp(L.link, "video") && g_ctl >= 0) {
        char t[24];
        snprintf(t, sizeof t, "channel %d", ml_channels[i].mhz);
        if (do_order(t)) { g_with.channel = i; channel_keep(i, 0); return; }
    }
    channel_keep(i, 1);
}
/* "ml-channel mhz=5770 picked=1" (before the first call), "... moving=1", "... moved=1", "... gone=1" (read neither there nor where it was), "... refused=1" */
static void channel_said(int mhz, const char *line) {
    const int ch = mlc_at(mhz); char t[64];
    if (ch < 0 || !mlc_allowed(ch, C.fcc)) return;
    if (strstr(line, "refused=1")) { if (L.channel == ch) g_restart = 1; return; }        /* (the VTX was not linked: as without it) */
    snprintf(t, sizeof t, strstr(line, "picked=1") ? "Channel %s, %d MHz, is used" : strstr(line, "moving=1") ? "Moving to %s, %d MHz" : strstr(line, "gone=1") ? "VTX not found: calling on %s, %d MHz" : "The VTX is on %s, %d MHz", mlc_name(ch, C.fcc), mhz);
    event(t); logf_("%s", t);
    if (strstr(line, "moving=1")) g_moving = 1;
    if (ch != L.channel) { g_with.channel = ch; channel_keep(ch, 0); }
}
static void do_scan(int find) {
    logf_("menu: %s", find ? "scan: looking for the VTX" : "how busy the channels are");
    g_scan = find ? 2 : 1; g_restart = 1;
    if (find) { L.hunt = L.channel + 1; L.hunted = 0; } else L.scanning = 1;
}
/* "ml-hunt mhz=5738", then "... found=1", "... none=1" or "... stopped=1"; mhz: the channel's own */
static void hunt_said(int mhz, const char *line) {
    int ch = -1;
    for (int i = 0; i < AV_CHANNELS; i++) if (ml_channels[i].mhz == mhz) ch = i;
    if (ch < 0) return;
    if (!strstr(line, "=1")) { L.hunt = ch + 1; return; }
    const int found = strstr(line, "found=1") != NULL;
    if (found) {
        event("The VTX was found");
        if (ch != L.channel) { g_with.channel = ch; channel_keep(ch, 0); }     /* kept; the receiver is there already */
    }
    L.hunt = 0;
    L.hunted = found ? 1 : strstr(line, "none=1") ? 2 : 0;
    if (L.hunted == 2) event("The VTX did not answer on any channel");
}
