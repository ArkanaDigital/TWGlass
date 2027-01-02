/*
 * mod_switch_aircraft: TWGlass receiver rows in the stock "Status > Switch Aircraft" menu
 * (Goggles N3, fw 01.00.0900), in RAM only.
 *
 * The menu is one radio group fed by DuStatusMenuUavSwitchItemMenuDataSource. It asks that class for its tiles
 * (vtable slots Size and At), and reads and sets the chosen row through two GOT slots of
 * DuStatusMenuUavSwitchDataSource. Those four pointers are replaced, after each one was compared with the exported
 * function that belongs there:
 *   Size  the stock rows, ANALOG, then HDZERO and OPEN AVATAR when installed
 *   At    the extra indices return a copy of a stock tile with its own title and picture
 *   get   the row of the receiver that runs
 *   set   an extra row starts its receiver and closes the menus; a stock aircraft ends the receiver that runs
 *
 * License: GPL-3.0-or-later. Original code for OpenDJI.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#ifdef __linux__
#include <elf.h>
#include <link.h>
#endif

#include "../../api.h"
#include "tg_contract.h"

#ifndef SA_DIR          /* the host test has its own */
#define SA_DIR          "/data/local/tmp/odji"
#define SA_CANVAS_FILE  "/tmp/odji-sdr-canvas.bin"
#define SA_SHM_FILE     "/tmp/odji-sdr-shm.bin"
#define SA_POPUP_FILE   "/tmp/odji-rf-popup.txt"        /* there while s2_rf_switch.sh runs */
#endif
#define SA_CMD_FILE     SA_DIR "/analog.cmd"
#define SA_STATUS_FILE  SA_DIR "/analog.status"
#define SA_MUSIC_FILE   SA_DIR "/music-on"
#define SA_LOG_FILE     SA_DIR "/switch-aircraft.log"

/* Of libew_gls.so in fw 01.00.0900. sa_worker() reads the slots, the GOT places and the field offsets from the loaded
 * library itself; these stand in for what it does not find, and the pointer checks refuse a wrong one. */
#define SA_VMT_SLOT_SIZE        11
#define SA_VMT_SLOT_AT          12
#define SA_VMT_ELF_VADDR        0x61f6500UL
#define SA_GOT_GET_DELTA        (0x6318b08UL - SA_VMT_ELF_VADDR)
#define SA_GOT_SET_DELTA        (0x6318b10UL - SA_VMT_ELF_VADDR)
#define SA_DS_OFF_CUR_IDX       0x230
#define SA_DS_OFF_LUT_COUNT     0x26c
#define SA_DS_OFF_SYNCING       0x271
#define SA_DT_ANDROID_RELA      0x60000011UL
#define SA_DT_ANDROID_RELASZ    0x60000012UL
#define SA_R_AARCH64_GLOB_DAT   1025u

static int g_off_cur_idx   = SA_DS_OFF_CUR_IDX;
static int g_off_lut_count = SA_DS_OFF_LUT_COUNT;
static int g_off_syncing   = SA_DS_OFF_SYNCING;

/* MxBindableMenuItemData */
#define SA_TILE_VALUE 32        /* MxBindableMenuItemIndexedImageValue: the picture */
#define SA_TILE_TITLE 128
#define SA_TILE_IDENT 136       /* accessibility id */
#define SA_TILE_TYPE  144
#define SA_TILE_TYPE_UAV_SWITCH 0x17
/* The picture of a tile. The files are the ones of Goggles 3: "NC01", width, height, then RGBA. */
#define SA_TILE_W 200
#define SA_TILE_H 120
#define SA_EMBED(name, file) \
    __asm__(".pushsection .rodata\n.balign 4\n.global " #name "\n.hidden " #name \
            "\n" #name ":\n.incbin \"" TG_ROOT "/" file "\"\n.popsection\n")
SA_EMBED(sa_analog_picture, "mods/analog/assets/tile.rgba");
SA_EMBED(sa_hdzero_picture, "mods/hdzero/assets/tile.rgba");
SA_EMBED(sa_avatar_picture, "mods/avatar/assets/tile.rgba");
extern const unsigned char sa_analog_picture[], sa_hdzero_picture[], sa_avatar_picture[];

typedef int   (*sa_size_fn)(void *ds);
typedef void *(*sa_at_fn)(void *ds, int idx);
typedef int   (*sa_get_uav_fn)(void *self);
typedef void  (*sa_set_uav_fn)(void *self, int idx);
typedef struct { void *obj; void *fn; } sa_slot_t;      /* Embedded Wizard's slot, passed by value */
typedef enum { SA_DJI, SA_ANALOG, SA_HDZERO, SA_AVATAR } sa_mode_t;
typedef struct { sa_mode_t mode; int hdzero, avatar, idle; } sa_status_t;

static volatile int g_run = 0;
static pthread_t g_thread;

static sa_size_fn      g_orig_size;
static sa_at_fn        g_orig_at;
static sa_get_uav_fn   g_orig_get_uav;
static sa_set_uav_fn   g_orig_set_uav;
static struct {
    void *dismiss;              /* closes the menus as a finished switch does */
    void *refuse;               /* the same as a failed one: the UI then says so */
    const void *value_class, *bitmap_class;
    void *(*new_str)(const char *);
    void *(*share_str)(void *);
    void *(*new_obj)(const void *cls, long arg);
    void *(*copy_tile)(void *tile);
    void  (*post)(sa_slot_t slot, void *sender);
    void  (*set_bitmap)(void *value, void *bitmap);
    void *(*create_bmp)(int, uint64_t, uint64_t, int);
    void *(*lock_bmp)(void *, int, uint64_t, uint64_t, int, int);
    void  (*unlock_bmp)(void *);
    /* Optional: DJI's own summary for the OSD, whether an aircraft is connected and has its motors on. */
    void *(*auto_object)(const void *obj, const void *cls);
    const void *osd, *osd_class;
    int   (*connected)(void *);
    int   (*motors)(void *);
    int   (*recording_s)(void);
} g_ew;

static uint64_t g_last_switch_ms = 0u;

static void sa_log(const char *fmt, ...)
{
    FILE *f = fopen(SA_LOG_FILE, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(f, "[switch-aircraft] ");
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

/* The receiver's status file, about one second old. */
static sa_status_t sa_status(void)
{
    char text[2048] = "\n";
    struct stat st;
    int fd = open(SA_STATUS_FILE, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? read(fd, text + 1, sizeof text - 2) : -1;
    const time_t now = time(NULL);
    int fresh = n > 0 && !fstat(fd, &st) && st.st_size == n && now >= st.st_mtime &&
                now - st.st_mtime < TG_TEMP_EXPIRE_MS / 1000;
    if (fd >= 0) close(fd);
    text[n > 0 ? n + 1 : 0] = 0;
    sa_status_t s = { .hdzero = strstr(text, "\nhdz_standalone=1\n") != NULL,
                      .avatar = strstr(text, "\navatar_available=1\n") != NULL };
    if (strstr(text, "\ndie=Sparrow2-Avatar\n")) s.mode = SA_AVATAR;
    else if (strstr(text, "\ndie=Sparrow2-HDZero-RX\n")) s.mode = SA_HDZERO;
    else if (strstr(text, "\ndie=Sparrow2-Analog-RX\n") || access(SA_CANVAS_FILE, F_OK) == 0) s.mode = SA_ANALOG;
    else s.idle = fresh && strstr(text, "\ndie=Stock-O4-Digital\n") && strstr(text, "\nlink=0\n") &&
                  strstr(text, "\narmed=0\n") && strstr(text, "\nrecording=0\n");
    return s;
}

static sa_mode_t sa_row(sa_status_t s, int offset)
{
    if (offset == 0) return SA_ANALOG;
    if (offset == 1 && s.hdzero) return SA_HDZERO;
    if (offset == 1 + s.hdzero && s.avatar) return SA_AVATAR;
    return SA_DJI;
}

static int sa_is_rf_switching(void)
{
    struct stat st;
    return stat(SA_POPUP_FILE, &st) == 0;
}

/* The daemon's armed field alone does not describe DJI's aircraft. Avatar
 * transmits, so require both live DJI readings before opening its prompt. */
static int sa_blocked(sa_mode_t want)
{
    void *s = g_ew.motors && g_ew.connected && g_ew.auto_object ? g_ew.auto_object(g_ew.osd, g_ew.osd_class) : NULL;
    if (want == SA_AVATAR)
        return !s || (g_ew.connected(s) & 0xff) || (g_ew.motors(s) & 0xff) ||
               (g_ew.recording_s && g_ew.recording_s() >= 0) ||
               !access(SA_SHM_FILE, F_OK) || !access(SA_MUSIC_FILE, F_OK);
    return s && (g_ew.connected(s) & 0xff) && (g_ew.motors(s) & 0xff);
}

static uint64_t sa_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void sa_send_cmd(const char *cmd)
{
    FILE *f = fopen(SA_CMD_FILE, "a");
    if (!f) return;
    fprintf(f, "%s\n", cmd);
    fclose(f);
    sa_log("sent cmd: %s", cmd);
}

static int sa_is_ui(void)
{
    char comm[32] = {0};
    FILE *f = fopen("/proc/self/comm", "r");
    if (!f) return 0;
    if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
    fclose(f);
    return strstr(comm, "dji_glasses") != NULL;
}

static int sa_patch_ptr(void **slot, void *expected, void *replacement, const char *name)
{
    if (!slot || *slot != expected) {
        sa_log("verify failed for %s: slot=%p got=%p expected=%p",
               name, (void *)slot, slot ? *slot : NULL, expected);
        return 0;
    }
    long ps = sysconf(_SC_PAGESIZE);
    if (ps <= 0) ps = 4096;
    uintptr_t page = (uintptr_t)slot & ~((uintptr_t)ps - 1u);
    if (mprotect((void *)page, (size_t)ps, PROT_READ | PROT_WRITE) != 0) {
        sa_log("mprotect RW failed for %s", name);
        return 0;
    }
    *slot = replacement;
    __builtin___clear_cache((char *)slot, (char *)slot + sizeof(void *));
    /* Left writable: read-only data on the N3, but on Goggles 3 the page holds the UI's variables too. */
    sa_log("patched %s (%p -> %p)", name, expected, replacement);
    return 1;
}

static int sa_find_vmt_slot(void *const *vmt, int min_slot, int max_slot, const void *target)
{
    if (!vmt || !target || min_slot < 0 || max_slot <= min_slot) return -1;
    for (int i = min_slot; i < max_slot; i++) {
        if (vmt[i] == target) return i;
    }
    return -1;
}

static int64_t sa_sleb128(const uint8_t *buf, size_t len, size_t *pos)
{
    uint64_t res = 0;
    unsigned shift = 0;
    while (*pos < len) {
        uint8_t b = buf[(*pos)++];
        if (shift < 64u) res |= (uint64_t)(b & 0x7fu) << shift;
        shift += 7u;
        if ((b & 0x80u) == 0u) {
            if ((b & 0x40u) && shift < 64u) res |= (~0ULL << shift);
            return (int64_t)res;
        }
    }
    return 0;
}

typedef const char *(*sa_sym_name_fn)(uint32_t sym_idx, void *ctx);

/* Decode Android APS2 packed .rela.dyn to locate R_AARCH64_GLOB_DAT GOT offsets
 * for two named symbols (firmware-independent across all libew_gls.so builds). */
static int sa_decode_aps2_got(const uint8_t *buf, size_t len,
                              sa_sym_name_fn sym_name, void *ctx,
                              const char *name_a, uintptr_t *out_a,
                              const char *name_b, uintptr_t *out_b)
{
    if (!buf || len < 6u || buf[0] != 'A' || buf[1] != 'P' || buf[2] != 'S' || buf[3] != '2')
        return 0;
    size_t pos = 4u;
    int64_t total = sa_sleb128(buf, len, &pos);
    int64_t offset = sa_sleb128(buf, len, &pos);
    int64_t addend = 0;
    int64_t done = 0;
    int found = 0;
    if (total <= 0 || total > 10000000LL) return 0;
    while (done < total && pos < len) {
        int64_t g_size = sa_sleb128(buf, len, &pos);
        int64_t g_flags = sa_sleb128(buf, len, &pos);
        if (g_size <= 0 || g_size > total - done) break;
        int64_t g_delta = (g_flags & 2) ? sa_sleb128(buf, len, &pos) : 0;
        int64_t g_info  = (g_flags & 1) ? sa_sleb128(buf, len, &pos) : 0;
        if ((g_flags & 8) && (g_flags & 4)) {
            addend += sa_sleb128(buf, len, &pos);
        } else if (!(g_flags & 8)) {
            addend = 0;
        }
        for (int64_t i = 0; i < g_size && pos <= len; i++) {
            offset += (g_flags & 2) ? g_delta : sa_sleb128(buf, len, &pos);
            uint64_t info = (uint64_t)((g_flags & 1) ? g_info : sa_sleb128(buf, len, &pos));
            if ((g_flags & 8) && !(g_flags & 4)) addend += sa_sleb128(buf, len, &pos);
            uint32_t rtype = (uint32_t)(info & 0xffffffffu);
            uint32_t sidx  = (uint32_t)(info >> 32);
            if (rtype == SA_R_AARCH64_GLOB_DAT && sidx > 0u) {
                const char *nm = sym_name(sidx, ctx);
                if (nm) {
                    if (out_a && name_a && !*out_a && strcmp(nm, name_a) == 0) {
                        *out_a = (uintptr_t)offset;
                        found++;
                    } else if (out_b && name_b && !*out_b && strcmp(nm, name_b) == 0) {
                        *out_b = (uintptr_t)offset;
                        found++;
                    }
                    if ((!out_a || *out_a) && (!out_b || *out_b)) return found;
                }
            }
            done++;
        }
    }
    (void)addend;
    return found;
}

/* Decode AArch64 field offsets from exported EW getter/setter/size prologues. */
static void sa_decode_field_offsets(const uint32_t *get_fn, const uint32_t *set_fn, const uint32_t *size_fn)
{
    if (get_fn) {
        for (int i = 0; i < 4; i++) {
            uint32_t w = get_fn[i];
            if ((w & 0xffc003ffu) == 0xb9400000u) { /* ldr w0, [x0, #imm*4] */
                int imm = (int)(((w >> 10) & 0xfffu) * 4u);
                if (imm >= 0x40 && imm <= 0x800) { g_off_cur_idx = imm; break; }
            }
        }
    }
    if (size_fn) {
        for (int i = 0; i < 12; i++) {
            uint32_t w = size_fn[i];
            if ((w & 0xffc00000u) == 0xb9400000u) { /* ldr wN, [xM, #imm*4] */
                int imm = (int)(((w >> 10) & 0xfffu) * 4u);
                if (imm >= 0x100 && imm <= 0x800) { g_off_lut_count = imm; break; }
            }
        }
    }
    if (set_fn) {
        for (int i = 0; i < 20; i++) {
            uint32_t w = set_fn[i];
            if ((w & 0xffc00000u) == 0x39400000u) { /* ldrb wN, [xM, #imm] */
                int imm = (int)((w >> 10) & 0xfffu);
                if (imm >= 0x100 && imm <= 0x800) { g_off_syncing = imm; break; }
            }
        }
    }
}

#ifdef __linux__
typedef struct {
    const Elf64_Sym *symtab;
    const char *strtab;
    size_t strsz;
} sa_elf_sym_ctx_t;

static const char *sa_elf_sym_name(uint32_t sidx, void *ctx)
{
    const sa_elf_sym_ctx_t *c = (const sa_elf_sym_ctx_t *)ctx;
    if (!c || !c->symtab || !c->strtab) return NULL;
    uint32_t off = c->symtab[sidx].st_name;
    if (c->strsz > 0u && off >= c->strsz) return NULL;
    return c->strtab + off;
}

typedef struct {
    const char *sym_get;
    const char *sym_set;
    void **got_get;
    void **got_set;
} sa_got_search_t;

static int sa_phdr_cb(struct dl_phdr_info *info, size_t sz, void *data)
{
    (void)sz;
    sa_got_search_t *q = (sa_got_search_t *)data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, "libew_gls.so")) return 0;
    const Elf64_Dyn *dyn = NULL;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = (const Elf64_Dyn *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;
    uintptr_t base = (uintptr_t)info->dlpi_addr;
    const Elf64_Sym *symtab = NULL;
    const char *strtab = NULL;
    size_t strsz = 0u;
    const uint8_t *aps2 = NULL;
    size_t aps2_sz = 0u;
    const Elf64_Rela *rela = NULL;
    size_t rela_sz = 0u;

    for (const Elf64_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        uintptr_t p = (uintptr_t)d->d_un.d_ptr;
        if (d->d_tag == DT_SYMTAB) symtab = (const Elf64_Sym *)(p < base ? base + p : p);
        else if (d->d_tag == DT_STRTAB) strtab = (const char *)(p < base ? base + p : p);
        else if (d->d_tag == DT_STRSZ) strsz = (size_t)d->d_un.d_val;
        else if ((uintptr_t)d->d_tag == SA_DT_ANDROID_RELA) aps2 = (const uint8_t *)(p < base ? base + p : p);
        else if ((uintptr_t)d->d_tag == SA_DT_ANDROID_RELASZ) aps2_sz = (size_t)d->d_un.d_val;
        else if (d->d_tag == DT_RELA) rela = (const Elf64_Rela *)(p < base ? base + p : p);
        else if (d->d_tag == DT_RELASZ) rela_sz = (size_t)d->d_un.d_val;
    }
    if (!symtab || !strtab) return 0;
    sa_elf_sym_ctx_t sctx = { symtab, strtab, strsz };
    uintptr_t off_get = 0u, off_set = 0u;
    if (aps2 && aps2_sz >= 6u) {
        sa_decode_aps2_got(aps2, aps2_sz, sa_elf_sym_name, &sctx,
                           q->sym_get, &off_get, q->sym_set, &off_set);
    }
    if ((!off_get || !off_set) && rela && rela_sz >= sizeof(Elf64_Rela)) {
        size_t cnt = rela_sz / sizeof(Elf64_Rela);
        for (size_t i = 0u; i < cnt; i++) {
            uint32_t rtype = (uint32_t)(rela[i].r_info & 0xffffffffu);
            uint32_t sidx  = (uint32_t)(rela[i].r_info >> 32);
            if (rtype != SA_R_AARCH64_GLOB_DAT || sidx == 0u) continue;
            const char *nm = sa_elf_sym_name(sidx, &sctx);
            if (!nm) continue;
            if (!off_get && strcmp(nm, q->sym_get) == 0) off_get = (uintptr_t)rela[i].r_offset;
            else if (!off_set && strcmp(nm, q->sym_set) == 0) off_set = (uintptr_t)rela[i].r_offset;
        }
    }
    if (off_get) q->got_get = (void **)(base + off_get);
    if (off_set) q->got_set = (void **)(base + off_set);
    return 1;
}
#endif

/* ---- Hooked Switch Aircraft DataSource methods ------------------------- */

/* A ResourcesBitmap with the picture, premultiplied BGRA as the UI has it */
static void *sa_picture(const unsigned char *file)
{
    if (!g_ew.set_bitmap || !g_ew.create_bmp || !g_ew.lock_bmp || !g_ew.unlock_bmp || !g_ew.bitmap_class) return NULL;
    const uint64_t size = SA_TILE_W | (uint64_t)SA_TILE_H << 32;
    unsigned char *raw = g_ew.create_bmp(0, size, 0, 1);
    unsigned char *lk = raw ? g_ew.lock_bmp(raw, 0, 0, size, 0, 1) : NULL;
    if (!lk) return NULL;
    unsigned char *px = *(unsigned char **)lk;
    const int dx = *(int *)(lk + 8), dy = *(int *)(lk + 12), ok = px && dx == 4 && dy >= SA_TILE_W * 4;
    const unsigned char *s = file + 12;
    for (int y = 0; ok && y < SA_TILE_H; y++) {
        unsigned char *d = px + (long)y * dy;
        for (int x = 0; x < SA_TILE_W; x++, s += 4, d += 4) {
            for (int c = 0; c < 3; c++) d[c] = (unsigned char)((s[2 - c] * s[3] + 127) / 255);
            d[3] = s[3];
        }
    }
    g_ew.unlock_bmp(lk);
    unsigned char *o = ok ? g_ew.new_obj(g_ew.bitmap_class, 0) : NULL;
    if (!o) return NULL;
    *(void **)(o + 40) = raw;           /* what ResourcesBitmap_Init() writes */
    memcpy(o + 48, raw + 12, 4);
    memcpy(o + 52, raw + 20, 4);
    memcpy(o + 56, raw + 4, 8);
    return o;
}

/* Built anew for every list: EW collects the strings and objects that no live object refers to. */
static void *sa_tile(void *ds, int n, const char *name, const unsigned char *file)
{
    char *stock = NULL;
    for (int i = 0; i < n && !stock; i++) {
        char *t = g_orig_at(ds, i);
        if (t && *(int32_t *)(t + SA_TILE_TYPE) == SA_TILE_TYPE_UAV_SWITCH) stock = t;
    }
    if (!stock) return NULL;
    void *title = g_ew.new_str(name);
    void *value = g_ew.new_obj(g_ew.value_class, 0);
    void *picture = value ? sa_picture(file) : NULL;
    if (picture) g_ew.set_bitmap(value, picture);
    char *tile = title && value ? g_ew.copy_tile(stock) : NULL;
    if (!tile) return NULL;
    title = g_ew.share_str(title);
    *(void **)(tile + SA_TILE_TITLE) = title;
    *(void **)(tile + SA_TILE_IDENT) = title;
    *(void **)(tile + SA_TILE_VALUE) = value;
    return tile;
}

static int hook_uav_size(void *ds)
{
    int n = g_orig_size(ds);
    const sa_status_t s = sa_status();
    return n > 0 ? n + 1 + s.hdzero + s.avatar : n;
}

static void *hook_uav_at(void *ds, int idx)
{
    int n = g_orig_size(ds);
    if (n <= 0 || idx < n) return g_orig_at(ds, idx);
    const sa_mode_t row = sa_row(sa_status(), idx - n);
    void *tile = row == SA_ANALOG ? sa_tile(ds, n, "ANALOG", sa_analog_picture)
               : row == SA_HDZERO ? sa_tile(ds, n, "HDZERO", sa_hdzero_picture)
               : row == SA_AVATAR ? sa_tile(ds, n, "OPEN AVATAR", sa_avatar_picture) : NULL;
    if (!tile) sa_log("row %d: tile not built", idx);
    return tile;                        /* the radio group skips NULL */
}

static int hook_get_uav(void *self)
{
    int n = *(int *)((char *)self + g_off_lut_count);
    const sa_status_t s = sa_status();
    if (n > 0 && s.mode != SA_DJI)
        for (int i = 0; i <= s.hdzero + s.avatar; i++)
            if (sa_row(s, i) == s.mode) return n + i;
    return g_orig_get_uav(self);
}

static void hook_set_uav(void *self, int idx)
{
    const int n = *(int *)((char *)self + g_off_lut_count);
    const sa_status_t s = sa_status();
    const sa_mode_t mode = s.mode;
    const int extra = n > 0 && idx >= n;
    /* The UI's own update of the row, or DJI's aircraft on DJI's radio */
    if (*((uint8_t *)self + g_off_syncing) || (!extra && mode == SA_DJI)) {
        g_orig_set_uav(self, idx);
        return;
    }
    const uint64_t now = sa_now_ms();
    const int ready = !sa_is_rf_switching() && now - g_last_switch_ms >= 600u;
    void *close = g_ew.dismiss;
    if (extra) {
        const sa_mode_t want = sa_row(s, idx - n);
        if (want == SA_DJI) {
            close = g_ew.refuse;
        } else if (mode == SA_DJI && ready && (want != SA_AVATAR || s.idle) && !sa_blocked(want)) {
            g_last_switch_ms = now;
            sa_send_cmd(want == SA_ANALOG ? "set-mode analog" : want == SA_AVATAR ? "avatar-start" : "hdzero-start");
        } else if (mode != want) {
            sa_log("row %d refused: %s", idx, mode != SA_DJI ? "the other receiver runs" : ready ? "radio not idle" : "the radio is switching");
            close = g_ew.refuse;
        }
    } else {
        if (ready) {
            g_last_switch_ms = now;
            sa_send_cmd("set-mode digital");
        }
        if (idx != *(int *)((char *)self + g_off_cur_idx)) {
            g_orig_set_uav(self, idx);
            return;
        }
    }
    /* Posted, not called: the pressed row is still on the stack. */
    g_ew.post((sa_slot_t){ self, close }, self);
}

/* ---- Late installer thread (waits until libew_gls.so is dlopen'd) ------ */

static void sa_resolve(void *ew)
{
#define SYM(field, name) (*(void **)(&g_ew.field) = dlsym(ew, name))
    SYM(dismiss, "DuStatusMenuUavSwitchDataSource_DismissCurrentMenu");
    SYM(refuse, "DuStatusMenuUavSwitchDataSource_DismissCurrentMenuWithFailure");
    SYM(value_class, "__vmt_MxBindableMenuItemIndexedImageValue");
    SYM(bitmap_class, "__vmt_ResourcesBitmap");
    SYM(new_str, "EwNewStringAnsi");
    SYM(share_str, "EwShareString");
    SYM(new_obj, "EwNewObjectIndirect");
    SYM(copy_tile, "MxBindableMenuItemData_CreateCopy");
    SYM(post, "EwPostSignal");
    SYM(set_bitmap, "MxBindableMenuItemIndexedImageValue_OnSetBitmap");
    SYM(create_bmp, "EwCreateBitmap");
    SYM(lock_bmp, "EwLockBitmap");
    SYM(unlock_bmp, "EwUnlockBitmap");
    SYM(auto_object, "EwGetAutoObject");
    SYM(osd, "DuOSDgCommonStatus");
    SYM(osd_class, "__vmt_DuOSDCommonStatus");
    SYM(connected, "DuOSDCommonStatus_OnGetIsUavConnectedProp");
    *(void **)(&g_ew.recording_s) = dlsym(RTLD_DEFAULT, "odji_ui_recording_s");
    if (g_ew.auto_object && g_ew.osd && g_ew.osd_class && g_ew.connected)
        SYM(motors, "DuOSDCommonStatus_OnGetIsMotorUpProp");
#undef SYM
    if (!g_ew.motors) sa_log("this UI does not tell whether an aircraft is armed");
}

static void *sa_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 160 && g_run; i++) {
        void *ew = dlopen("/system/lib64/libew_gls.so", RTLD_NOW | RTLD_NOLOAD);
        if (!ew) ew = dlopen("libew_gls.so", RTLD_NOW | RTLD_NOLOAD);
        if (!ew) {
            usleep(250 * 1000);
            continue;
        }

        void **vmt = (void **)dlsym(ew, "__vmt_DuStatusMenuUavSwitchItemMenuDataSource");
        g_orig_size    = (sa_size_fn)dlsym(ew, "DuStatusMenuUavSwitchItemMenuDataSource_Size");
        g_orig_at      = (sa_at_fn)dlsym(ew, "DuStatusMenuUavSwitchItemMenuDataSource_At");
        g_orig_get_uav = (sa_get_uav_fn)dlsym(ew, "DuStatusMenuUavSwitchDataSource_OnGetToSetUavType");
        g_orig_set_uav = (sa_set_uav_fn)dlsym(ew, "DuStatusMenuUavSwitchDataSource_OnSetToSetUavType");
        sa_resolve(ew);

        if (!vmt || !g_orig_size || !g_orig_at || !g_orig_get_uav || !g_orig_set_uav || !g_ew.dismiss || !g_ew.refuse ||
            !g_ew.value_class || !g_ew.new_str || !g_ew.share_str || !g_ew.new_obj || !g_ew.copy_tile || !g_ew.post) {
            sa_log("missing symbols in libew_gls.so (vmt=%p size=%p at=%p get=%p set=%p)",
                   (void *)vmt, (void *)g_orig_size, (void *)g_orig_at,
                   (void *)g_orig_get_uav, (void *)g_orig_set_uav);
            return NULL;
        }

        int slot_size = sa_find_vmt_slot(vmt, 4, 40, (void *)g_orig_size);
        int slot_at   = sa_find_vmt_slot(vmt, 4, 40, (void *)g_orig_at);
        if (slot_size < 0) slot_size = SA_VMT_SLOT_SIZE;
        if (slot_at   < 0) slot_at   = SA_VMT_SLOT_AT;

        sa_decode_field_offsets((const uint32_t *)g_orig_get_uav,
                                (const uint32_t *)g_orig_set_uav,
                                (const uint32_t *)g_orig_size);

        uint8_t *vmt_base = (uint8_t *)vmt;
        void **got_get = (void **)(vmt_base + SA_GOT_GET_DELTA);
        void **got_set = (void **)(vmt_base + SA_GOT_SET_DELTA);
#ifdef __linux__
        {
            sa_got_search_t q = {
                "DuStatusMenuUavSwitchDataSource_OnGetToSetUavType",
                "DuStatusMenuUavSwitchDataSource_OnSetToSetUavType",
                NULL, NULL
            };
            dl_iterate_phdr(sa_phdr_cb, &q);
            if (q.got_get) got_get = q.got_get;
            if (q.got_set) got_set = q.got_set;
        }
#endif

        /* Verify ALL 4 slots match exact expected pointers before patching any */
        if (vmt[slot_size] != (void *)g_orig_size ||
            vmt[slot_at]   != (void *)g_orig_at   ||
            *got_get       != (void *)g_orig_get_uav ||
            *got_set       != (void *)g_orig_set_uav) {
            sa_log("pointer mismatch (firmware differs?) — aborting safely without patching");
            sa_log("  vmt[%d]=%p exp=%p | vmt[%d]=%p exp=%p",
                   slot_size, vmt[slot_size], (void *)g_orig_size,
                   slot_at, vmt[slot_at], (void *)g_orig_at);
            sa_log("  got_get=%p(%p) exp=%p | got_set=%p(%p) exp=%p",
                   (void *)got_get, *got_get, (void *)g_orig_get_uav,
                   (void *)got_set, *got_set, (void *)g_orig_set_uav);
            return NULL;
        }

        /* Size last: the list must not grow before the others know the extra rows. */
        int ok = sa_patch_ptr(got_get, (void *)g_orig_get_uav, (void *)hook_get_uav, "UavSwitch.OnGetToSetUavType") &&
                 sa_patch_ptr(got_set, (void *)g_orig_set_uav, (void *)hook_set_uav, "UavSwitch.OnSetToSetUavType") &&
                 sa_patch_ptr(&vmt[slot_at],   (void *)g_orig_at,   (void *)hook_uav_at,   "UavSwitch.At") &&
                 sa_patch_ptr(&vmt[slot_size], (void *)g_orig_size, (void *)hook_uav_size, "UavSwitch.Size");
        sa_log("Switch Aircraft rows %s (vmt=%p slots=%d/%d off=0x%x/0x%x/0x%x)",
               ok ? "ACTIVE" : "PARTIAL", (void *)vmt, slot_size, slot_at,
               g_off_cur_idx, g_off_lut_count, g_off_syncing);
        return NULL;
    }
    sa_log("timed out waiting for libew_gls.so");
    return NULL;
}

static int sa_init(void)
{
    if (!sa_is_ui()) return 0;
    g_run = 1;
    if (pthread_create(&g_thread, NULL, sa_worker, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    return 0;
}

static void sa_exit(void)
{
    if (g_run) {
        g_run = 0;
        pthread_join(g_thread, NULL);
    }
}

static const odji_mod_t MOD = {
    .name          = "switch-aircraft",
    .version       = "0.3.0",
    .api_version   = ODJI_MOD_API_VERSION,
    .init          = sa_init,
    .exit          = sa_exit,
    .register_menu = NULL,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void)
{
    return &MOD;
}
