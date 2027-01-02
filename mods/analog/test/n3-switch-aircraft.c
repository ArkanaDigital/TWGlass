// SPDX-License-Identifier: AGPL-3.0-or-later
// The N3 receiver rows with a pretended menu library: a stock list of three aircraft. Run in an empty
// directory: the receiver's files are relative here.
#define SA_DIR         "."
#define SA_CANVAS_FILE "./canvas"
#define SA_SHM_FILE    "./shm"
#define SA_POPUP_FILE  "./popup"
#include "../n3/analog-n3/mods/mods/switch-aircraft/switch_aircraft.c"
#include <assert.h>

#define STOCK 3
static char ds[0x280], stock_tile[STOCK][256];
static int set_called, set_index, flying, connected = 1, recording = -1;
static void *posted;
static char DISMISS, REFUSE;

static int s_size(void *d) { (void)d; return STOCK; }
static void *s_at(void *d, int i) { (void)d; assert(i >= 0 && i < STOCK); return stock_tile[i]; }
static int s_get(void *d) { return *(int *)((char *)d + SA_DS_OFF_CUR_IDX); }
static void s_set(void *d, int i) { (void)d; set_called++; set_index = i; }
static void *f_str(const char *s) { return strdup(s); }
static void *f_share(void *s) { return s; }
static void *f_obj(const void *c, long a) { (void)c; (void)a; return calloc(1, 96); }
static void *f_copy(void *t) { return memcpy(malloc(256), t, 256); }
static void f_post(sa_slot_t slot, void *sender) { assert(slot.obj == ds && sender == ds); posted = slot.fn; }
static void *f_auto(const void *o, const void *c) { (void)o; (void)c; return ds; }
static int f_connected(void *s) { (void)s; return connected; }
static int f_recording(void) { return recording; }
static int f_flying(void *s) { (void)s; return flying; }

static unsigned char raw[32], px[SA_TILE_H][SA_TILE_W][4];
static void *b_new(int f, uint64_t size, uint64_t delay, int n) {
    assert(!f && size == (SA_TILE_W | (uint64_t)SA_TILE_H << 32) && !delay && n == 1);
    return raw;
}
static void *b_lock(void *b, int frame, uint64_t at, uint64_t size, int rd, int wr) {
    static struct { void *p; int dx, dy; } lock = { px, 4, sizeof px[0] };
    assert(b == raw && !frame && !at && size && !rd && wr);
    return &lock;
}
static void b_unlock(void *l) { assert(l); }
static void b_set(void *value, void *bitmap) { *(void **)((char *)value + 32) = bitmap; }

static void snapshot(const char *die, int hdzero, int avatar, const char *fields) {
    FILE *f = fopen(SA_STATUS_FILE, "w");
    assert(f);
    fprintf(f, "%s%sdie=%s\nversion=x\navatar_available=%d\n", fields, hdzero ? "hdz_standalone=1\n" : "", die, avatar);
    fclose(f);
}
static void status(const char *die, int hdzero) {
    snapshot(die, hdzero, 0, "link=0\narmed=0\nrecording=0\n");
}
/* The commands written since the last call */
static const char *sent(void) {
    static char text[128];
    FILE *f = fopen(SA_CMD_FILE, "r");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) { fclose(f); unlink(SA_CMD_FILE); }
    text[n] = 0;
    return text;
}
static void press(int row) {
    g_last_switch_ms = 0;
    set_called = 0; set_index = -1; posted = NULL;
    hook_set_uav(ds, row);
}

static void rows(void) {
    status("Stock-O4-Digital", 0);
    assert(hook_uav_size(NULL) == STOCK + 1);                   /* a build without HDZero */
    status("Stock-O4-Digital", 1);
    assert(hook_uav_size(NULL) == STOCK + 2);
    assert(hook_uav_at(NULL, 1) == stock_tile[1]);
    assert(!hook_uav_at(NULL, STOCK + 2));
    snapshot("Stock-O4-Digital", 1, 1, "link=0\narmed=0\nrecording=0\n");
    assert(hook_uav_size(NULL) == STOCK + 3);
    const char *names[] = { "ANALOG", "HDZERO", "OPEN AVATAR" };
    const unsigned char *files[] = { sa_analog_picture, sa_hdzero_picture, sa_avatar_picture };
    for (int k = 0; k < 3; k++) {
        assert(!memcmp(files[k], "NC01\310\0\0\0\170\0\0", 12));  /* 200 x 120: what sa_picture() takes for granted */
        memset(px, 0, sizeof px);
        char *t = hook_uav_at(NULL, STOCK + k);
        assert(t && t != stock_tile[0] && !strcmp(*(char **)(t + SA_TILE_TITLE), names[k]));
        assert(*(int32_t *)(t + SA_TILE_TYPE) == SA_TILE_TYPE_UAV_SWITCH);
        char *value = *(char **)(t + SA_TILE_VALUE), *picture = *(char **)(value + 32);
        assert(*(void **)(picture + 40) == raw);
        unsigned seen = 0;
        for (int i = 0; i < SA_TILE_W * SA_TILE_H; i++) {
            const unsigned char *s = files[k] + 12 + 4 * i, *d = (unsigned char *)px + 4 * i;
            assert(d[3] == s[3] && d[0] == (s[2] * s[3] + 127) / 255 && d[2] == (s[0] * s[3] + 127) / 255);
            seen += d[3] > 200;
        }
        assert(seen > 1000);
    }
    assert(!hook_uav_at(NULL, STOCK + 3));
}

static void avatar(void) {
    const char *idle = "link=0\narmed=0\nrecording=0\n";
    const char *blocked[] = {
        "link=1\narmed=0\nrecording=0\n", "link=0\narmed=1\nrecording=0\n", "link=0\narmed=0\nrecording=1\n",
        "link=0\narmed=0\n", "armed=0\nrecording=0\n", "link=0\nrecording=0\n", ""
    };
    const int row = STOCK + 2;
    snapshot("Stock-O4-Digital", 1, 1, idle);
    press(row); assert(posted == &REFUSE && !*sent());          /* connected, motors off */
    connected = 0;
    flying = 1;
    press(row); assert(posted == &REFUSE && !*sent());          /* motors on despite missing link */
    flying = 0;
    g_ew.motors = NULL;
    press(row); assert(posted == &REFUSE && !*sent());
    g_ew.motors = f_flying;
    g_ew.connected = NULL;
    press(row); assert(posted == &REFUSE && !*sent());
    g_ew.connected = f_connected;
    recording = 0;
    press(row); assert(posted == &REFUSE && !*sent());
    recording = -1;
    const char *files[] = { SA_CANVAS_FILE, SA_SHM_FILE, SA_MUSIC_FILE, SA_POPUP_FILE };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        fclose(fopen(files[i], "w"));
        press(row); assert(posted == &REFUSE && !*sent());
        unlink(files[i]);
    }
    const struct timespec old[2] = {{1, 0}, {1, 0}};
    assert(!utimensat(AT_FDCWD, SA_STATUS_FILE, old, 0));
    press(row); assert(posted == &REFUSE && !*sent());
    for (size_t i = 0; i < sizeof blocked / sizeof *blocked; i++) {
        snapshot("Stock-O4-Digital", 1, 1, blocked[i]);
        press(row); assert(posted == &REFUSE && !*sent());
    }
    snapshot("Stock-O4-Digital", 1, 10, idle);
    press(row); assert(posted == &REFUSE && !*sent());
    snapshot("Sparrow2-HDZero-RX", 1, 1, idle);
    press(row); assert(posted == &REFUSE && !*sent());
    for (int hdzero = 0; hdzero <= 1; hdzero++) {
        const int at = STOCK + 1 + hdzero;
        snapshot("Stock-O4-Digital", hdzero, 1, idle);
        assert(hook_uav_size(NULL) == at + 1);
        const char *t = hook_uav_at(NULL, at);
        assert(t && !strcmp(*(char **)(t + SA_TILE_TITLE), "OPEN AVATAR"));
        press(at); assert(!set_called && posted == &DISMISS && !strcmp(sent(), "avatar-start\n"));
        snapshot("Sparrow2-Avatar", hdzero, 1, idle);
        assert(hook_get_uav(ds) == at);
        press(at); assert(posted == &DISMISS && !*sent());
        press(STOCK); assert(posted == &REFUSE && !*sent());
        press(1); assert(!set_called && posted == &DISMISS && !strcmp(sent(), "set-mode digital\n"));
    }
}

static void selected(void) {
    status("Stock-O4-Digital", 1);     assert(hook_get_uav(ds) == 1);
    status("Sparrow2-Analog-RX", 1);   assert(hook_get_uav(ds) == STOCK);
    status("Sparrow2-HDZero-RX", 1);   assert(hook_get_uav(ds) == STOCK + 1);
}

static void presses(void) {
    status("Stock-O4-Digital", 1);
    press(2);         assert(set_called == 1 && set_index == 2 && !posted && !*sent());         /* DJI's own */
    press(STOCK);     assert(!set_called && posted == &DISMISS && !strcmp(sent(), "set-mode analog\n"));
    press(STOCK + 1); assert(!set_called && posted == &DISMISS && !strcmp(sent(), "hdzero-start\n"));
    hook_set_uav(ds, STOCK);           /* a second press at once */
    assert(posted == &REFUSE && !*sent());
    flying = 1;
    press(STOCK);     assert(!set_called && posted == &REFUSE && !*sent());
    press(STOCK + 1); assert(!set_called && posted == &REFUSE && !*sent());
    flying = 0;
    fclose(fopen(SA_POPUP_FILE, "w"));                          /* the radio is switching */
    press(STOCK);     assert(posted == &REFUSE && !*sent());
    unlink(SA_POPUP_FILE);

    status("Sparrow2-Analog-RX", 1);
    press(STOCK);     assert(posted == &DISMISS && !*sent());   /* it runs already */
    press(STOCK + 1); assert(posted == &REFUSE && !*sent());
    press(1);         assert(!set_called && posted == &DISMISS && !strcmp(sent(), "set-mode digital\n"));
    press(2);         assert(set_called == 1 && set_index == 2 && !posted && !strcmp(sent(), "set-mode digital\n"));
    ds[SA_DS_OFF_SYNCING] = 1;
    press(2);         assert(set_called == 1 && set_index == 2 && !*sent());                    /* the UI's own update */
    ds[SA_DS_OFF_SYNCING] = 0;
}

/* The packed table Android's linker writes, under the tags of bionic's elf.h. The REL tags beside them are not it. */
static uint8_t *leb(uint8_t *p, int64_t v) {
    for (;;) {
        const uint8_t b = v & 0x7f;
        v >>= 7;
        if ((v == 0 && !(b & 0x40)) || (v == -1 && (b & 0x40))) { *p++ = b; return p; }
        *p++ = b | 0x80;
    }
}
static void places(void) {
    static struct { Elf64_Dyn dyn[8]; Elf64_Sym sym[4]; char str[64]; uint8_t rel[4], rela[128]; void *got[8]; } lib;
    memcpy(lib.str, "\0get\0set\0other", 15);
    lib.sym[1].st_name = 1; lib.sym[2].st_name = 5; lib.sym[3].st_name = 9;
    const uintptr_t base = (uintptr_t)&lib, got = (uintptr_t)lib.got - base;
    uint8_t *p = lib.rela;
    memcpy(p, "APS2", 4);
    p = leb(leb(p + 4, 5), (int64_t)got - 8);                   /* five entries */
    p = leb(leb(leb(leb(p, 2), 2 | 1), 8), 1027);               /* two of another type, each 8 bytes on */
    p = leb(leb(leb(p, 3), 2), 8);                              /* three with their own symbol */
    p = leb(leb(leb(p, 3LL << 32 | 1025), 1LL << 32 | 1025), 2LL << 32 | 1025);
    const Elf64_Dyn dyn[] = {
        { DT_SYMTAB, { offsetof(__typeof__(lib), sym) } }, { DT_STRTAB, { offsetof(__typeof__(lib), str) } },
        { DT_STRSZ, { sizeof lib.str } },
        { 0x6000000f, { offsetof(__typeof__(lib), rel) } }, { 0x60000010, { sizeof lib.rel } },
        { 0x60000011, { offsetof(__typeof__(lib), rela) } }, { 0x60000012, { (uintptr_t)(p - lib.rela) } }, { DT_NULL, { 0 } },
    };
    memcpy(lib.dyn, dyn, sizeof dyn);
    const Elf64_Phdr ph = { .p_type = PT_DYNAMIC, .p_vaddr = offsetof(__typeof__(lib), dyn) };
    struct dl_phdr_info info = { .dlpi_addr = base, .dlpi_name = "/system/lib64/libew_gls.so", .dlpi_phdr = &ph, .dlpi_phnum = 1 };
    sa_got_search_t q = { "get", "set", NULL, NULL };
    assert(sa_phdr_cb(&info, sizeof info, &q) == 1);
    assert(q.got_get == &lib.got[3] && q.got_set == &lib.got[4]);
}

int main(void) {
    g_orig_size = s_size; g_orig_at = s_at; g_orig_get_uav = s_get; g_orig_set_uav = s_set;
    g_ew = (__typeof__(g_ew)){
        .dismiss = &DISMISS, .refuse = &REFUSE, .value_class = ds, .bitmap_class = ds, .new_str = f_str, .share_str = f_share,
        .new_obj = f_obj, .copy_tile = f_copy, .post = f_post, .set_bitmap = b_set, .create_bmp = b_new, .lock_bmp = b_lock,
        .unlock_bmp = b_unlock, .auto_object = f_auto, .osd = ds, .osd_class = ds, .connected = f_connected,
        .motors = f_flying, .recording_s = f_recording,
    };
    *(int *)(ds + SA_DS_OFF_CUR_IDX) = 1;
    *(int *)(ds + SA_DS_OFF_LUT_COUNT) = STOCK;
    for (int i = 0; i < STOCK; i++) *(int32_t *)(stock_tile[i] + SA_TILE_TYPE) = i ? SA_TILE_TYPE_UAV_SWITCH : 0;
    rows();
    selected();
    presses();
    avatar();
    places();
    return 0;
}
