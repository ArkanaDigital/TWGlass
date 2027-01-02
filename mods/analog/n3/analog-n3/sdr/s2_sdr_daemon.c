/*
 * s2_sdr_daemon.c — Freestanding aarch64 Sparrow2 Internal SDR Engine for DJI Goggles N3.
 * N3 port & dual-antenna CP engine: Copyright (C) 2026 TamairNV (https://github.com/TamairNV/analog-n3, GPL-3.0-or-later).
 *
 * Runs natively on N3 E3T Linux (ARM64 Cortex-A53, zero libc/libusb dependencies).
 * Bridges Sparrow2 USB 3.0 SuperSpeed (2ca3:1020 iface 10 / usb0bulk10, ep 0x0b/0x8b)
 * to the ODJI UI ecosystem:
 *   - /data/local/tmp/odji/menu.cmd       (native "ODJI" sidebar entry via mod_menu_inject)
 *   - /data/local/tmp/odji/analog.cmd     (mode/channel/scan/antenna/gain/capture from analog-menu)
 *   - /data/local/tmp/odji/analog.status  (atomic status: signal_db, scan_mask[88b], temp_c, frames, die)
 *   - /data/local/tmp/odji/scan-results.txt (per-channel live RF RSSI/peak table)
 *   - /data/local/tmp/odji/sdr-canvas.bin (640x360 ARGB live RF spectrum + waterfall + scanner + FM scope)
 *
 * Analog and HDZero are receive-only. Open Avatar runs separately and transmits after confirmation. Instant <100 ms DIGITAL <-> ANALOG switching
 * without rebooting Sparrow2 (toggles L1C BW 20/10 MHz + scan slots).
 *
 * Build:
 *   clang --target=aarch64-linux-gnu -mcpu=cortex-a55 -O2 -Wall -Wextra \
 *     -fno-stack-protector -nostdlib -nostdinc -fno-builtin -static \
 *     -Wl,--build-id=none -Wl,-z,noseparate-code -Wl,-z,max-page-size=4096 \
 *     -o s2_sdr_daemon s2_sdr_daemon.c
 */

typedef unsigned char      u8;
typedef signed char        s8;
typedef unsigned short     u16;
typedef short              s16;
typedef unsigned int       u32;
typedef int                s32;
typedef unsigned long long u64;
typedef long long          s64;
typedef unsigned long      size_t;
#define NULL ((void *)0)

#ifdef N3_AVATAR
#include "tg_avatar_contract.h"
static int g_avatar; /* 1 while the session owns the radio, -1 if DJI recovery failed */
#endif
#ifdef N3_FOUR
#include "n3_four.h"
#endif
#include "cvbs/cvbs.h"
#include "cvbs/picture.h"
#include "dvr_mjpeg.h"
#include "dvr_mp4.h"
#include "sdr_gain.h"
#include "../mods/mods/sdr-view/sdr_shm3.h"
#include "../mods/analg3n_version.h"
#include "../mods/analog_palette.h"
#include "s2_dsp_offload.h"
#ifdef N3_HDZERO_IQP
#include "radio_iqp.h"
#include "search.h"
#include "hdz_channels.h"
#define SYS_fcntl      25
#define F_SETPIPE_SZ   1031
#define F_GETPIPE_SZ   1032
#define FIONREAD       0x541bu
#define SYS_newfstatat 79
#define SYS_fstat      80
#define SYS_geteuid    175
#define SYS_sched_setaffinity 122
#define O_NOFOLLOW     0100000
#define O_CLOEXEC      02000000
#define AT_SYMLINK_NOFOLLOW 0x100
static int g_hdz_fifo = -1;
static int g_hdz_drop;
static u32 g_hdz_capacity, g_hdz_offset;
static int g_hdz_onboard, g_hdz_tuning, g_hdz_searching;
static u32 g_hdz_why[4], g_hdz_skipped; /* gap causes the radio reports per epoch; packets a full pipe cost */
static u32 g_hdz_slept, g_hdz_fast;     /* the radio task's 1 ms sleeps; it copies through its fast RAM */
static s64 g_hdz_wrote;                 /* what the pipe write that ended the stream returned */
static u32 g_hdz_used;                  /* bytes waiting in the pipe at that write */
static u32 g_hdz_level, g_hdz_count;    /* the loudest of an epoch's last packets, in the radio's counts; its packets */
static u32 g_hdz_mhz;                   /* the session's channel, which every packet tells the decoder */
static u32 g_hdz_want;                  /* what the menu asked for: a channel in MHz, 1 = a search */
static s32 g_hdz_dbm;
static u32 g_hdz_card;      /* for the decoder: the HUD's settings, and the level in the top 8 bits */
static hdz_probe_t *g_hdz_probe;        /* a search listens here, and the decoder gets nothing */
static void hdz_push(u8 *src, u32 n);
#endif

/* Provenance: standard ELF note (survives strip; visible in readelf -n / strings) + SCCS ident */
static const struct {
    u32 namesz, descsz, type;
    char name[12];
    char desc[32];
} s_n3_elf_note __attribute__((used, section(".note.analog_n3"), aligned(4))) = {
    9u, 31u, 0x544e5633u,
    "TamairNV\0\0\0",
    "analog-n3:e3t_zv300:01.00.0900\0"
};
static const char __attribute__((used)) s_n3_ident[] =
    "@(#)TamairNV/analog-n3 (e3t_zv300 01.00.0900) GPL-3.0-or-later";
static const u32 __attribute__((used)) s_n3_tag[2] = { 0x544e5633u, 0x090037a1u };

/* ---- Linux aarch64 syscall numbers ---- */
#define SYS_dup3          24
#define SYS_mknodat       33
#define SYS_mkdirat       34
#define SYS_unlinkat      35
#define SYS_renameat      38
#define SYS_ftruncate     46
#define SYS_openat        56
#define SYS_close         57
#define SYS_getdents64    61
#define SYS_lseek         62
#define SYS_read          63
#define SYS_write         64
#define SYS_ppoll         73
#define SYS_ioctl         29
#define SYS_futex         98
#define SYS_nanosleep     101
#define SYS_clock_gettime 113
#define SYS_kill          129
#define SYS_rt_sigaction  134
#define SYS_mlockall      230
#define SYS_setpriority   140
#define SYS_sched_setscheduler 119
#define FUTEX_WAKE         1u
#define FUTEX_WAIT_PRIVATE 128u
#define FUTEX_WAKE_PRIVATE 129u
#define SYS_exit_group    94
#define SYS_munmap        215
#define SYS_clone         220
#define SYS_execve        221
#define SYS_mmap          222
#define CLONE_THREAD_FLAGS (0x00000100u | 0x00000200u | 0x00000400u | 0x00000800u | 0x00010000u)
#define SYS_wait4         260
#define SIGKILL           9
#define SIGPIPE           13
#define SIGTERM           15
#define SIGCHLD           17
#define WNOHANG           1
#define O_NONBLOCK        04000
#define S_IFIFO           0010000

#define PROT_READ         1
#define PROT_WRITE        2
#define MAP_SHARED        1

#define AT_FDCWD          (-100)
#define O_RDONLY          0
#define O_WRONLY          1
#define O_RDWR            2
#define O_CREAT           0100
#define O_EXCL            0200
#define O_TRUNC           01000
#define O_DIRECTORY       040000
#define SEEK_SET          0
#define SEEK_END          2
#define CLOCK_MONOTONIC   1

/* usbfs ioctls (verified ARM64 LP64 sizes: usbdevfs_urb = 56 B = 0x38) */
#define USBDEVFS_BULK             0xc0185502UL
#define USBDEVFS_SUBMITURB        0x8038550aUL
#define USBDEVFS_DISCARDURB       0x0000550bUL
#define USBDEVFS_REAPURB          0x4008550cUL
#define USBDEVFS_REAPURBNDELAY    0x4008550dUL
#define USBDEVFS_CLAIMINTERFACE   0x8004550fUL
#define USBDEVFS_RELEASEINTERFACE 0x80045510UL
#define USBDEVFS_URB_TYPE_BULK    3u

struct usbdevfs_bulktransfer {
    u32 ep;
    u32 len;
    u32 timeout;
    u32 _pad;
    void *data;
};

struct usbdevfs_urb {
    u8   type;
    u8   endpoint;
    s32  status;
    u32  flags;
    void *buffer;
    s32  buffer_length;
    s32  actual_length;
    s32  start_frame;
    u32  number_of_packets;
    s32  error_count;
    u32  signr;
    void *usercontext;
};
_Static_assert(sizeof(struct usbdevfs_urb) == 56, "usbdevfs_urb size mismatch");

struct timespec {
    s64 tv_sec;
    s64 tv_nsec;
};

struct pollfd {
    s32 fd;
    s16 events;
    s16 revents;
};
#define POLLOUT 0x0004
#define POLLERR 0x0008
#define POLLHUP 0x0010

struct linux_dirent64 {
    u64 d_ino;
    s64 d_off;
    u16 d_reclen;
    u8  d_type;
    char d_name[];
};

/* ---- ODJI Sparrow2 USB 3.0 protocol ---- */
#define VID_DJI          0x2ca3u
#define PID_SPARROW2     0x1020u
#define IFACE_BULK10     10u
#define EP_OUT           0x0bu
#define EP_IN            0x8bu

#define ODJI_MAGIC       0x494a444fu
#define CMD_PING         1u
#define CMD_R32          2u
#define CMD_W32          3u
#define CMD_READ_MEM     4u
#define CMD_IQ_CAPTURE   5u
#define CMD_W32_BATCH    8u
#define CMD_TUNE_5G      9u
#define CMD_SET_BW       10u
#define CMD_SCAN_CH      11u
/* The samples it measures a channel's level on: 1.3 ms. DJI's radio program writes behind them, from 0x73200000 on,
 * and in twice as many bytes that passed for a signal on up to half of all channels (N3, 2026-12-25). */
#define SCAN_BYTES       0x00028000u
#define CMD_IQ_STREAM_I8     12u
#define CMD_IQ_FIELD_FM      15u
#define CMD_SET_RX_GAIN      16u
#define CP_CTRL_ADDR         0x611ff000u  /* Sparrow2 AP<->CP control block (s2_cp_offload.h) */
#define CP_READY_MAGIC       0x59445243u  /* 'CRDY' — Sparrow2 CP 624 MHz Cortex-M7 DSP active */
#define SEIZE_ADDR           0x73052e1cu  /* N3 0900 L1C2 DSP decode-request send site */
#define SEIZE_STOCK          0xf0084620u
#define SEIZE_PATCH          0xf008e001u
#define SEIZE_STUB           0xf0154620u  /* zero-seize stub hook word (s2_rf_switch.sh, OpenN3Display) */

struct __attribute__((packed)) odji_req {
    u32 magic, cmd, a0, a1, a2, a3;
};
struct __attribute__((packed)) odji_rsp {
    u32 magic, cmd, status, len;
};

/* ---- IPC file paths (100% compatible with analog-menu v0.3.0 & menu-inject) ---- */
#define ODJI_DIR         "/data/local/tmp/odji"
#define PATH_ANALOG_ON   ODJI_DIR "/analog-on"
#define PATH_ANALOG_CMD  ODJI_DIR "/analog.cmd"
#define PATH_ANALOG_ST   ODJI_DIR "/analog.status"
#define PATH_ANALOG_TMP  ODJI_DIR "/analog.status.tmp"
#define PATH_MENU_CMD    ODJI_DIR "/menu.cmd"
#define PATH_SCAN_TXT    ODJI_DIR "/scan-results.txt"
#define PATH_ANALOG_CONF ODJI_DIR "/analog.conf"
#define PATH_RF_SWITCH   ODJI_DIR "/s2_rf_switch.sh"
#define PATH_RF_SWITCH_V "/vendor/odji/s2_rf_switch.sh"
#define PATH_DSP_STAGE0  ODJI_DIR "/s2_dsp_stage0.bin"
#define PATH_DSP_KERNEL  ODJI_DIR "/s2_dsp_fm.bin"
#define PATH_CANVAS_BIN  "/tmp/odji-sdr-canvas.bin"
#define PATH_CANVAS_TMP  "/tmp/odji-sdr-canvas.bin.tmp"
#define PATH_SHM_BIN     "/tmp/odji-sdr-shm.bin"

/* Shared live canvas header (legacy fallback + analog_menu sentinel) */
#define SDR_CANVAS_MAGIC 0x5244534fu /* "OSDR" */
#define CANVAS_W         640u
#define CANVAS_H         360u

struct sdr_canvas_hdr {
    u32 magic;
    u32 w;
    u32 h;
    u32 seq;
    u32 mode;        /* 0=digital, 1=analog, 2=scanning */
    u32 freq_mhz;
    s32 signal_db;
    u32 ant_sel;     /* 0=AUTO, 1=ANT2, 2=ANT3, 3=RX0, 4=RX1 */
    u32 hsync_score; /* 0..100 analog video sync confidence */
    u32 reserved[7];
};

/* SHM v3 layout: ../mods/mods/sdr-view/sdr_shm3.h (native-resolution 3-slot ring + overlay band) */

/* ---- Syscall wrappers ---- */
static inline s64 sc6(u64 nr, u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5)
{
    register u64 x8 __asm__("x8") = nr;
    register u64 x0 __asm__("x0") = a0;
    register u64 x1 __asm__("x1") = a1;
    register u64 x2 __asm__("x2") = a2;
    register u64 x3 __asm__("x3") = a3;
    register u64 x4 __asm__("x4") = a4;
    register u64 x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory");
    return (s64)x0;
}

static s64 sys_open(const char *p, int f, int m) { return sc6(SYS_openat, (u64)AT_FDCWD, (u64)p, (u64)f, (u64)m, 0, 0); }
static s64 sys_close(int fd) { return sc6(SYS_close, (u64)fd, 0, 0, 0, 0, 0); }
static s64 sys_lseek(int fd, s64 off, int whence) { return sc6(SYS_lseek, (u64)fd, (u64)off, (u64)whence, 0, 0, 0); }
static s64 sys_read(int fd, void *b, size_t n) { return sc6(SYS_read, (u64)fd, (u64)b, (u64)n, 0, 0, 0); }
#include "sdr_command_reader.h"
static s64 sys_write(int fd, const void *b, size_t n) { return sc6(SYS_write, (u64)fd, (u64)b, (u64)n, 0, 0, 0); }
static s64 sys_ioctl(int fd, u64 req, void *a) { return sc6(SYS_ioctl, (u64)fd, req, (u64)a, 0, 0, 0); }
static s64 sys_getdents64(int fd, void *b, size_t n) { return sc6(SYS_getdents64, (u64)fd, (u64)b, (u64)n, 0, 0, 0); }
static s64 sys_rename(const char *o, const char *n) { return sc6(SYS_renameat, (u64)AT_FDCWD, (u64)o, (u64)AT_FDCWD, (u64)n, 0, 0); }
static s64 sys_unlink(const char *p) { return sc6(SYS_unlinkat, (u64)AT_FDCWD, (u64)p, 0, 0, 0, 0); }
static s64 sys_mkdir(const char *p, int m) { return sc6(SYS_mkdirat, (u64)AT_FDCWD, (u64)p, (u64)m, 0, 0, 0); }
static s64 sys_ftruncate(int fd, u64 len) { return sc6(SYS_ftruncate, (u64)fd, len, 0, 0, 0, 0); }
static void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, u64 off)
{
    s64 r = sc6(SYS_mmap, (u64)addr, (u64)len, (u64)prot, (u64)flags, (u64)fd, off);
    return (r < 0 && r > -4096) ? (void *)-1 : (void *)r;
}
static s64 sys_munmap(void *addr, size_t len) { return sc6(SYS_munmap, (u64)addr, (u64)len, 0, 0, 0, 0); }

static void sleep_ms(u32 ms)
{
    struct timespec ts;
    ts.tv_sec  = (s64)(ms / 1000u);
    ts.tv_nsec = (s64)((ms % 1000u) * 1000000u);
    sc6(SYS_nanosleep, (u64)&ts, 0, 0, 0, 0, 0);
}

static u64 now_us(void)
{
    struct timespec ts = {0, 0};
    sc6(SYS_clock_gettime, CLOCK_MONOTONIC, (u64)&ts, 0, 0, 0, 0);
    return (u64)ts.tv_sec * 1000000ULL + (u64)ts.tv_nsec / 1000ULL;
}

/* ---- Minimal freestanding string/format helpers ---- */
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == 0 && *b == 0; }
static int starts_with(const char *s, const char *p) { while (*p) { if (*s++ != *p++) return 0; } return 1; }
static int has_char(const char *s, char c) { while (*s) { if (*s++ == c) return 1; } return 0; }
static void scpy(char *d, const char *s) { while ((*d++ = *s++) != 0); }
static void scat(char *d, const char *s) { while (*d) d++; scpy(d, s); }
static void mset(void *d, u8 v, size_t n) { u8 *p = (u8 *)d; while (n--) *p++ = v; }

static void out_str(const char *s) { sys_write(1, s, slen(s)); }
static void err_str(const char *s) { sys_write(2, s, slen(s)); }

/* SCHED_FIFO for the deadline-bound threads (calling thread only). A nice value only biases
 * the CFS share, so a busy UI or kernel thread can still push a strip past its deadline
 * (skip -> dropped field -> one extra field of latency). These priorities stay below kernel
 * IRQ threads (50), and RT throttling still leaves CPU for everything else. If the call
 * fails, the nice value set before it still applies. */
static void set_rt_fifo(int prio)
{
    int p = prio;
    /* SCHED_RESET_ON_FORK: threads and the rf-switch shell spawned later start as normal
     * tasks; the demod threads raise themselves, the DVR encoder stays background. */
    sc6(SYS_sched_setscheduler, 0, 1u /* SCHED_FIFO */ | 0x40000000u /* SCHED_RESET_ON_FORK */,
        (u64)&p, 0, 0, 0);
}

/* SCHED_FIFO with a CPU budget, for the demod and its row helpers. On the N3 (load average 12-18 from DJI
 * services) CFS left the decode waiting for a CPU: dec_us 6.6 -> 14 ms and render 15x slower (t37 vs t38,
 * 2026-12-15). But the kernel stops all RT threads of a core until the next second once they ran 950 ms together, as
 * the demod did alone on unlocked snow (docs/safety.md, 2026-12-25). So each thread checks its own CPU time (at most
 * every 50 ms) and runs CFS nice -15 for the rest of a 1 s window once it has used 700 ms of it; a normal 60 fps
 * decode uses ~400 ms/s. */
static volatile u32 g_rt_budget_drops = 0u;
struct rt_budget { u64 win_t0, win_cpu0, last_chk; int rt, prio; };
static u64 thread_cpu_us(void)
{
    struct timespec ts = {0, 0};
    sc6(SYS_clock_gettime, 3 /* CLOCK_THREAD_CPUTIME_ID */, (u64)&ts, 0, 0, 0, 0);
    return (u64)ts.tv_sec * 1000000ULL + (u64)ts.tv_nsec / 1000ULL;
}
static void rt_budget_init(struct rt_budget *b, int prio)
{
    b->prio = prio;
    b->win_t0 = b->last_chk = now_us();
    b->win_cpu0 = thread_cpu_us();
    sc6(SYS_setpriority, 0, 0, (u64)(s64)-15, 0, 0, 0);   /* the CFS level while over budget */
    set_rt_fifo(prio);
    b->rt = 1;
}
static void rt_budget_tick(struct rt_budget *b)
{
    const u64 t = now_us();
    if (t - b->last_chk < 50000ULL) return;
    b->last_chk = t;
    const u64 c = thread_cpu_us();
    if (t - b->win_t0 >= 1000000ULL) {
        b->win_t0 = t;
        b->win_cpu0 = c;
        if (!b->rt) { set_rt_fifo(b->prio); b->rt = 1; }
    } else if (b->rt && c - b->win_cpu0 > 700000ULL) {
        int p0 = 0;
        sc6(SYS_sched_setscheduler, 0, 0u /* SCHED_OTHER */ | 0x40000000u, (u64)&p0, 0, 0, 0);
        b->rt = 0;
        __atomic_add_fetch(&g_rt_budget_drops, 1u, __ATOMIC_RELAXED);
    }
}

static char *buf_str(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *buf_u64(char *p, u64 v)
{
    char t[24]; int i = 0;
    if (v == 0) { *p++ = '0'; *p = 0; return p; }
    while (v) { t[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i--) *p++ = t[i];
    *p = 0;
    return p;
}
static char *buf_s64(char *p, s64 v) { if (v < 0) { *p++ = '-'; v = -v; } return buf_u64(p, (u64)v); }
static char *buf_hex16(char *p, u32 v)
{
    static const char H[] = "0123456789abcdef";
    for (int i = 3; i >= 0; i--) *p++ = H[(v >> (i * 4)) & 0xf];
    *p = 0;
    return p;
}

static u32 parse_hex(const char *s)
{
    u32 v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    while (*s) {
        char c = *s++; u32 d;
        if (c >= '0' && c <= '9') d = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
    }
    return v;
}

static s32 parse_dec(const char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return (s32)parse_hex(s);
    s32 v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static u32 isqrt32(u32 x)
{
    u32 r = 0u, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0u) {
        if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* Approximate 20*log10(x) in dB for x >= 1 using 6.02 dB/bit + linear mantissa interpolation */
static s32 approx_20log10(u32 x)
{
    if (x <= 1u) return 0;
    u32 bit = 0;
    u32 t = x;
    while (t > 1u) { t >>= 1; bit++; }
    /* frac in [0, 1024): (x - (1<<bit)) / (1<<bit) */
    u32 base = 1u << bit;
    u32 frac = (bit >= 10u) ? ((x - base) >> (bit - 10u)) : ((x - base) << (10u - bit));
    /* 20*log10(2) = 6.0206 dB; scaled x10 -> 60.2 */
    u32 db_x10 = bit * 60u + (frac * 60u) / 1024u;
    return (s32)(db_x10 / 10u);
}

/* ---- Standard 11x8 FPV Band Table (exact match with mods/mods/analog-menu/analog_menu.c) ---- */
static const char *const BAND_NAMES[11] = {
    "A", "B", "E", "F", "R", "L", "D", "U", "O", "H", "X"
};

static const u16 BAND_FREQ[11][8] = {
    {5865,5845,5825,5805,5785,5765,5745,5725}, /* 0: A (Boscam A) */
    {5733,5752,5771,5790,5809,5828,5847,5866}, /* 1: B (Boscam B) */
    {5705,5685,5665,5645,5885,5905,5925,5945}, /* 2: E (Boscam E) */
    {5740,5760,5780,5800,5820,5840,5860,5880}, /* 3: F (Fatshark) */
    {5658,5695,5732,5769,5806,5843,5880,5917}, /* 4: R (Raceband) */
    {5333,5373,5413,5453,5493,5533,5573,5613}, /* 5: L (Lowband)  */
    {5362,5399,5436,5473,5510,5547,5584,5621}, /* 6: D */
    {5325,5348,5371,5394,5417,5440,5463,5486}, /* 7: U */
    {5474,5492,5510,5528,5546,5564,5582,5600}, /* 8: O */
    {5653,5703,5753,5803,5853,5903,5953,6003}, /* 9: H */
    {4990,5020,5050,5080,5110,5140,5170,5200}  /* 10: X */
};

/* Map frequency MHz -> Sparrow2 NF channel (returns 0 if outside calibrated N3 5 GHz ranges) */
static u32 mhz_to_nf(u32 mhz)
{
    if (mhz >= 5130u && mhz <= 5249u) return 2064u + (mhz - 5130u); /* Band 1: 0x0810..0x0887 */
    if (mhz >= 5470u && mhz <= 5969u) return 2284u + (mhz - 5470u); /* Expanded Band 4: 0x08ec..0x0adf */
    return 0u;
}

/* ---- USB 3.0 usbfs transport to 2ca3:1020 iface 10 ---- */
static int read_sys_str(const char *path, char *buf, size_t max)
{
    s64 fd = sys_open(path, O_RDONLY, 0);
    if (fd < 0) return -1;
    s64 n = sys_read((int)fd, buf, max - 1);
    sys_close((int)fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    return 0;
}

static void fmt_3dec(char *dst, u32 v)
{
    dst[0] = (char)('0' + (v / 100u) % 10u);
    dst[1] = (char)('0' + (v / 10u) % 10u);
    dst[2] = (char)('0' + v % 10u);
    dst[3] = 0;
}

static int open_sparrow2_bulk10(void)
{
    s64 dfd = sys_open("/sys/bus/usb/devices", O_RDONLY | O_DIRECTORY, 0);
    if (dfd < 0) return -1;
    static u8 dbuf[8192];
    char devpath[64]; devpath[0] = 0;
    for (;;) {
        s64 n = sys_getdents64((int)dfd, dbuf, sizeof(dbuf));
        if (n <= 0) break;
        s64 pos = 0;
        while (pos < n) {
            struct linux_dirent64 *de = (struct linux_dirent64 *)(dbuf + pos);
            pos += de->d_reclen;
            const char *name = de->d_name;
            if (name[0] == '.' || has_char(name, ':')) continue;
            char p[160], tmp[32];
            scpy(p, "/sys/bus/usb/devices/"); scat(p, name); scat(p, "/idVendor");
            if (read_sys_str(p, tmp, sizeof(tmp)) != 0 || parse_hex(tmp) != VID_DJI) continue;
            scpy(p, "/sys/bus/usb/devices/"); scat(p, name); scat(p, "/idProduct");
            if (read_sys_str(p, tmp, sizeof(tmp)) != 0 || parse_hex(tmp) != PID_SPARROW2) continue;
            scpy(p, "/sys/bus/usb/devices/"); scat(p, name); scat(p, "/busnum");
            if (read_sys_str(p, tmp, sizeof(tmp)) != 0) continue;
            u32 bus = (u32)parse_dec(tmp);
            scpy(p, "/sys/bus/usb/devices/"); scat(p, name); scat(p, "/devnum");
            if (read_sys_str(p, tmp, sizeof(tmp)) != 0) continue;
            u32 dev = (u32)parse_dec(tmp);
            char b3[4], d3[4]; fmt_3dec(b3, bus); fmt_3dec(d3, dev);
            scpy(devpath, "/dev/bus/usb/"); scat(devpath, b3); scat(devpath, "/"); scat(devpath, d3);
            break;
        }
        if (devpath[0]) break;
    }
    sys_close((int)dfd);
    if (!devpath[0]) return -1;
    s64 fd = sys_open(devpath, O_RDWR, 0);
    if (fd < 0) return -1;
    u32 iface = IFACE_BULK10;
    if (sys_ioctl((int)fd, USBDEVFS_CLAIMINTERFACE, &iface) < 0) {
        sys_close((int)fd);
        return -1;
    }
    return (int)fd;
}

/* Epoch pipelining (latency): the next CMD_IQ_FIELD_FM request is queued as an async OUT URB
 * while the tail of the current epoch is still arriving, so the M7 starts the next epoch as
 * soon as it finishes this one instead of waiting for the host's turnaround (command files,
 * AGC, request/response). With warm DMA every host-side gap turned into M7 backlog: latency
 * that only drained as fast as the M7 out-ran real time, else ended in a 6 ms snap.
 * Rule: anything else that talks to the M7 first consumes the queued epoch (s2_cmd does). */
static struct usbdevfs_urb g_spec_urb;
static struct odji_req     g_spec_req;
static int g_spec_pending  = 0; /* request queued at the M7; its header + data not read yet */
static int g_spec_urb_live = 0; /* OUT URB submitted, not reaped yet */
static int g_spec_disabled = 0; /* set if a queued request never reached the M7 */
static int g_spec_sent_ok  = 0; /* the queued request's OUT transfer completed in full */
#define SPEC_HDR_TMO_MS 500u     /* a queued epoch's header normally follows within a few ms */

/* Returns 1 if `u` is the pipelined OUT URB (accounted for here, not an IN packet). */
static int spec_urb_reaped(struct usbdevfs_urb *u)
{
    if (u != &g_spec_urb) return 0;
    g_spec_urb_live = 0;
    g_spec_sent_ok  = (u->status == 0 && u->actual_length == (s32)sizeof(g_spec_req));
    if (!g_spec_sent_ok) g_spec_pending = 0; /* never reached the M7 */
    return 1;
}

/* The same stream? a2 is only the gain word that went out with a queued request. */
static int req_eq(const struct odji_req *a, const struct odji_req *b)
{
    return a->magic == b->magic && a->cmd == b->cmd && a->a0 == b->a0 && a->a1 == b->a1 && a->a3 == b->a3;
}

static int spec_consume(int fd, u32 tmo);
static void spec_discard(int fd);
static void spec_reap_out(int fd);

static volatile u32 g_cp_ready = 0u;  /* 1 = Sparrow2 CP 624 MHz hook booted & ready (CP_READY_MAGIC) */
static volatile u32 g_cp_want  = 1u;  /* N3 CP offload (set-cp 0|1, default 1): request flag 64 on stream */
static volatile u32 g_cp_dup_ok = 1u;  /* set-cpdup / conf cp_dup=: CP DUAL accepts dup=1 beats (Mode 2 = 68.5% load) */
static volatile u32 g_bb_cp    = 0u;  /* active CP offload state for the epoch currently in g_bb_ring */
static volatile u32 g_bb_wide  = 0u;  /* that epoch was received at 20 MHz */
static volatile u32 g_dsp_ready = 0u; /* 1 = Sparrow2 CEVA-X PHY DSP 850 MHz kernel alive (DSP_READY_MAGIC) */
static volatile u32 g_dsp_want  = 0u; /* N3 opt-in (set-dsp 0|1|reload): request flag 262144 on stream */
static volatile u32 g_bb_dsp    = 0u; /* active CEVA-X DSP offload state for the epoch in g_bb_ring */

static void close_sparrow2_bulk10(int fd)
{
    /* A queued request the M7 already accepted would run a full epoch nobody reads and
     * leave its header/data in the IN FIFO for whoever opens the device next: read it. */
    if (fd >= 0 && g_spec_pending) {
        spec_reap_out(fd);                        /* cancel it if the M7 has not taken it */
        if (g_spec_sent_ok) spec_discard(fd);
    }
    g_spec_pending  = 0;
    g_spec_urb_live = 0; /* closing the fd kills any in-flight URB */
    __atomic_store_n(&g_cp_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_cp, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dsp_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_dsp, 0u, __ATOMIC_RELEASE);
    if (fd < 0) return;
    u32 iface = IFACE_BULK10;
    sys_ioctl(fd, USBDEVFS_RELEASEINTERFACE, &iface);
    sys_close(fd);
}

static s64 bulk_xfer(int fd, u32 ep, void *buf, u32 len, u32 timeout_ms)
{
    struct usbdevfs_bulktransfer bt = { ep, len, timeout_ms, 0, buf };
    return sys_ioctl(fd, USBDEVFS_BULK, &bt);
}

#define ASYNC_URB_N   32u
#define ASYNC_URB_LEN 3072u /* >2048 B to absorb Sparrow2's 2 KiB+ZLP bulk IN packets, exact 3x1024 B SS MPS */
static struct usbdevfs_urb g_async_urbs[ASYNC_URB_N];
static u8                  g_async_buf[ASYNC_URB_N][ASYNC_URB_LEN];

static int bulk_read_exact(int fd, u8 *dst, u32 total, u32 timeout_ms)
{
    u32 got = 0u;

    /* Pipelined async URB bulk IN for full-field payloads (>= 32 KiB, 2 KiB-aligned):
     * Sparrow2 G3's usbd_bulk sends 2048 B + ZLP transfers; probing the first packet
     * detects 2048 B framing and queues 16 x 3 KiB async URBs (~28 MB/s vs ~16 MB/s sync!). */
    if (total >= 32768u && (total & 2047u) == 0u) {
        s64 n0 = bulk_xfer(fd, EP_IN, dst, 65536u, timeout_ms);
        if (n0 < 0) return -1;
        got = (u32)n0;
        if (got >= total) return 0;

        if (n0 == 2048) {
            u32 rem_pkts = (total - got) >> 11;
            u32 pkts_sub = 0u, queued = 0u;
            int ok = 1;
            for (u32 i = 0u; i < ASYNC_URB_N && pkts_sub < rem_pkts; i++) {
                mset(&g_async_urbs[i], 0, sizeof(g_async_urbs[i]));
                g_async_urbs[i].type          = USBDEVFS_URB_TYPE_BULK;
                g_async_urbs[i].endpoint      = EP_IN;
                g_async_urbs[i].buffer        = g_async_buf[i];
                g_async_urbs[i].buffer_length = (s32)ASYNC_URB_LEN;
                if (sys_ioctl(fd, USBDEVFS_SUBMITURB, &g_async_urbs[i]) < 0) {
                    ok = 0;
                    break;
                }
                pkts_sub++;
                queued++;
            }
            int stop_sub = !ok;
            while (queued > 0u) {
                struct usbdevfs_urb *reaped = NULL;
                s64 rr = sys_ioctl(fd, USBDEVFS_REAPURBNDELAY, &reaped);
                if (rr == -11) { /* EAGAIN: wait for next URB completion with timeout */
                    struct pollfd pfd = { fd, POLLOUT, 0 };
                    struct timespec ts = { (s64)(timeout_ms / 1000u), (s64)((timeout_ms % 1000u) * 1000000u) };
                    s64 pr = sc6(SYS_ppoll, (u64)&pfd, 1u, (u64)&ts, 0u, 8u, 0u);
                    if (pr == -4) continue; /* EINTR */
                    if (pr <= 0 || (pfd.revents & (POLLERR | POLLHUP))) { ok = 0; break; }
                    continue;
                }
                if (rr < 0 || !reaped) { ok = 0; break; }
                if (spec_urb_reaped(reaped)) continue;
                queued--;
                if (reaped->status < 0) { ok = 0; break; }
                u32 alen = (u32)reaped->actual_length;
                if (alen > total - got) alen = total - got;
                if (alen > 0u) {
                    const u8 *s = (const u8 *)reaped->buffer;
                    u8 *d = dst + got;
                    /* 64-bit word copy (dst+got & g_async_buf are 8-byte aligned for 2048 B packets) */
                    u32 k = 0u;
                    for (; k + 8u <= alen; k += 8u) *(u64 *)(d + k) = *(const u64 *)(s + k);
                    for (; k < alen; k++) d[k] = s[k];
                    got += alen;
                }
                if (alen != 2048u) stop_sub = 1;
                if (!stop_sub && pkts_sub < rem_pkts) {
                    reaped->status        = 0;
                    reaped->actual_length = 0;
                    reaped->buffer_length = (s32)ASYNC_URB_LEN;
                    if (sys_ioctl(fd, USBDEVFS_SUBMITURB, reaped) < 0) {
                        stop_sub = 1;
                    } else {
                        pkts_sub++;
                        queued++;
                    }
                }
            }
            if (queued > 0u) {
                for (u32 i = 0u; i < ASYNC_URB_N; i++) sys_ioctl(fd, USBDEVFS_DISCARDURB, &g_async_urbs[i]);
                while (queued > 0u) {
                    struct usbdevfs_urb *reaped = NULL;
                    if (sys_ioctl(fd, USBDEVFS_REAPURB, &reaped) < 0) break;
                    if (spec_urb_reaped(reaped)) continue;
                    queued--;
                }
            }
            if (!ok) return -1;
            if (got == total) return 0;
        }
    }

    while (got < total) {
        u32 rem = total - got;
        u32 chunk = rem > 65536u ? 65536u : rem;
        s64 n = bulk_xfer(fd, EP_IN, dst + got, chunk, timeout_ms);
        if (n < 0) return -1;
        if (n == 0) continue;
        got += (u32)n;
    }
    return 0;
}

static int s2_cmd(int fd, u32 cmd, u32 a0, u32 a1, u32 a2, u32 a3,
                  struct odji_rsp *rsp, void *payload, u32 max_len, u32 tmo)
{
    if (g_spec_pending && spec_consume(fd, tmo) != 0) return -1;
    struct odji_req req = { ODJI_MAGIC, cmd, a0, a1, a2, a3 };
    if (bulk_xfer(fd, EP_OUT, &req, sizeof(req), tmo < 2000u ? tmo : 2000u) != (s64)sizeof(req)) return -1;
    if (bulk_read_exact(fd, (u8 *)rsp, sizeof(*rsp), tmo) != 0) return -1;
    if (rsp->magic != ODJI_MAGIC || rsp->cmd != cmd) return -1;
    if (rsp->len > 0) {
        if (!payload || rsp->len > max_len) return -1;
        if (bulk_read_exact(fd, (u8 *)payload, rsp->len, tmo) != 0) return -1;
    }
    return 0;
}

/* Bandwidth code of the radio's second scan slot, for the next tune: 5 = 20 MHz. The first slot passes 10 MHz
 * whatever is asked for here (docs/safety.md). Also stops the warm DMA, which every tune needs. */
static void rx_bw_apply(int fd)
{
    struct odji_rsp rsp;
    u32 rb = 0;
    s2_cmd(fd, CMD_SET_BW, 5u, 0, 0, 0, &rsp, &rb, 4u, 3000);
}

/* ---- Read E3T CPU/SoC temperature in Celsius ---- */
static s32 read_soc_temp_c(void)
{
    char tmp[32];
    if (read_sys_str("/sys/class/thermal/thermal_zone0/temp", tmp, sizeof(tmp)) == 0) {
        s32 v = parse_dec(tmp);
        if (v > 1000) v /= 1000;
        if (v >= 0 && v <= 125) return v;
    }
    return -1;  /* Missing telemetry must not look like a valid 42 C reading. */
}

/* CPU clock in MHz, -1 unknown. N3 01.00.0900 has no thermal zone; its governor is "userspace" (DJI's own
 * service sets 200-1200 MHz for all four cores) and the decode time scales with the clock, so a lowered
 * clock is the one sign of a slowed-down system the receiver can read. Status worker only (a sysfs read). */
static volatile s32 g_cpu_mhz = -1;
static s32 read_cpu_mhz(const char *name)
{
    char path[80], tmp[32], *p = path;
    p = buf_str(p, "/sys/devices/system/cpu/cpu0/cpufreq/"); p = buf_str(p, name); *p = 0;
    if (read_sys_str(path, tmp, sizeof(tmp)) != 0) return -1;
    const s32 v = parse_dec(tmp);
    return (v >= 100000 && v <= 4000000) ? v / 1000 : -1;
}

/* ---- Atomic file writer ---- */
static int write_file_atomic(const char *tmp_path, const char *final_path, const void *buf, size_t len)
{
    s64 fd = sys_open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t off = 0;
    const u8 *p = (const u8 *)buf;
    while (off < len) {
        s64 n = sys_write((int)fd, p + off, len - off);
        if (n <= 0) { sys_close((int)fd); return -1; }
        off += (size_t)n;
    }
    sys_close((int)fd);
    sys_rename(tmp_path, final_path);
    return 0;
}

/* ---- Fixed-point 256-point Radix-2 FFT + FM Discriminator ---- */
/* Q15 sin table for angles 0..64 (0..pi/2), generated with round(32767*sin(k*pi/128)) */
static const s16 SIN_Q15[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

static s16 lut_sin(u32 idx256)
{
    idx256 &= 255u;
    if (idx256 <= 64u)  return SIN_Q15[idx256];
    if (idx256 <= 128u) return SIN_Q15[128u - idx256];
    if (idx256 <= 192u) return (s16)(-SIN_Q15[idx256 - 128u]);
    return (s16)(-SIN_Q15[256u - idx256]);
}
static s16 lut_cos(u32 idx256) { return lut_sin(idx256 + 64u); }

static void fft256(s32 *re, s32 *im)
{
    /* Bit-reversal permutation */
    for (u32 i = 1u, j = 0u; i < 256u; i++) {
        u32 bit = 128u;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            s32 tr = re[i]; re[i] = re[j]; re[j] = tr;
            s32 ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    /* Radix-2 DIT stages */
    for (u32 len = 2u; len <= 256u; len <<= 1) {
        u32 half = len >> 1;
        u32 step = 256u / len;
        for (u32 i = 0u; i < 256u; i += len) {
            u32 ang = 0u;
            for (u32 j = 0u; j < half; j++) {
                s32 wr = lut_cos(ang);
                s32 wi = -lut_sin(ang);
                u32 u = i + j, v = u + half;
                s32 tr = (s32)(((s64)re[v] * wr - (s64)im[v] * wi) >> 15);
                s32 ti = (s32)(((s64)re[v] * wi + (s64)im[v] * wr) >> 15);
                re[v] = (re[u] - tr) >> 1;
                im[v] = (im[u] - ti) >> 1;
                re[u] = (re[u] + tr) >> 1;
                im[u] = (im[u] + ti) >> 1;
                ang += step;
            }
        }
    }
}

/* Fast integer FM phase discriminator: returns instantaneous freq in [-127, +127] */
static inline s32 fast_fm_discrim(s32 i0, s32 q0, s32 i1, s32 q1)
{
    /* z1 * conj(z0) = (i1*i0 + q1*q0) + j*(q1*i0 - i1*q0) */
    s32 dot   = i1 * i0 + q1 * q0;
    s32 cross = q1 * i0 - i1 * q0;
    s32 ad = dot < 0 ? -dot : dot;
    s32 ac = cross < 0 ? -cross : cross;
    s32 denom = ad + ac + 1;
    /* Octant-approximate atan2 scaled to [-127, +127] */
    s32 r;
    if (dot >= 0) {
        r = (cross * 64) / denom;
    } else {
        s32 sgn = (cross >= 0) ? 1 : -1;
        r = sgn * (127 - (ad * 64) / denom);
    }
    return r;
}

/* ---- Global daemon & DSP state (static BSS) ---- */
#define ANALOG_IQ_BYTES  0x00140000u  /* 1,310,720 B (uncontested G3 SHARERAM max) */
static u8  g_iq_buf[ANALOG_IQ_BYTES]; /* I/Q or int8 FM baseband receive buffer */
/* the composite decoder (sdr/cvbs), static storage: the daemon has no allocator */
static u8  g_cvbs_mem[CVBS_STATE_BYTES] __attribute__((aligned(64)));
#define g_cv ((cvbs_t *)g_cvbs_mem)
static int g_cv_inited;
static u32 g_cv_fs;
/* RX bandwidth wish: 1 = 20 MHz, 0 = 10 MHz (analog.conf rx_bw=10|20, analog.cmd set-rxbw 10|20). Both antennas on
 * the CP stream at it, see want_wide; everything else runs at 10 MHz. */
static volatile int g_rx_bw20 = 1;
static int g_sharp_pct = 100;        /* analog.cmd set-sharp / analog.conf luma_sharp=: luma detail, see cvbs.h */
static int g_nzhide = 1;   /* hide FM-snow bands from short deep fades (held / interpolated); "set-nzhide 0|1" */
static int g_sat_pct = 100;           /* analog.cmd set-sat: colour saturation, % of the standard level */
/* analog.cmd "set-clickmed off|3|5|auto [t3 t5]": decoder FM click filter (cvbs_cfg_t.click_med). Auto switches to
 * a median of 3 / 5 samples above t3 / t5 clicks per 10000 samples (weak signal: ~+2.5-3 dB offline). */
static int g_click_med = -1, g_cm_t3 = 30, g_cm_t5 = 100;
static int g_picture_preset = N3_CUSTOM, g_temporal = 1;
static int g_calm = 1;                /* what the decoder does of g_temporal under that preset; the viewer does the same */
static int g_fp16_on = 1;             /* analog.cmd set-fp16 0|1: half-precision decode where the CPU has it (A/B) */
static int g_ntsc_vflip = 1;          /* analog.cmd set-ntsc-vflip: NTSC V axis sign, 1 = SMPTE 170M */
static int g_aspect_16_9  = 0;        /* 0 = 4:3 native FPV (480x360), 1 = 16:9 widescreen (640x360) */
static volatile int g_show_banner = 0; /* 0 = hide top debug bar (default), 1 = show top 16 px OSD bar */
static volatile int g_hud_side    = 1; /* 0 = OFF, 1 = RIGHT (default), 2 = LEFT */
static volatile int g_hud_layout  = 0; /* 0 = ORIGINAL G3 BAR (default), 1 = SIDE MIDDLE (4:3) */
static volatile int g_hud_font    = 0; /* 0 = DJI ITALIC, 1 = CLEAN SANS, 2 = TACTICAL, 3 = RETRO PIXEL */
static volatile int g_hud_size    = 1; /* 0 = SMALL, 1 = MEDIUM (default), 2 = LARGE, 3 = XLARGE */
static volatile int g_hud_color   = 0; /* 0 = AUTO SIGNAL, 1..7 = fixed color palette */
static int g_invert_fm    = 0;        /* 0 = standard FPV FM polarity, 1 = inverted */
static int g_std_override = 0;        /* 0 = AUTO, 1 = NTSC, 2 = PAL */
static volatile int g_video_mode  = 0; /* 0 = COLOR, 1 = B/W long range (7.68 MSPS); v9 RAW CLR (2) maps to 0 */
static volatile int g_deinterlace = 0; /* 0 = BOB (Fast), 1 = ELA (Sharp), 2 = WEAVE (Detail), 3 = ADAPTIVE (Auto) */
static int g_rf_hooked    = 0;        /* 0 = stock O4 digital, 1 = volatile analog RX hook active */
static u32 g_nf_override  = 0;        /* optional explicit NF hex override */
static u32 g_psd_db[256];             /* latest 256-bin FFT PSD (0..100 dB) */
static u32 g_psd_peak[256];       /* peak-hold PSD */
static u8  g_waterfall[120][256]; /* 120-row scrolling waterfall */
static u32 g_wf_row;
static s8  g_fm_scope[512];       /* demodulated FM baseband waveform preview */
static u32 g_scan_rms[11][8];     /* x100 RMS from last channel scan */
static s32 g_scan_db[11][8];      /* estimated dBm from last channel scan */
static u8  g_scan_hit[11][8];     /* 1 = active carrier above noise floor */
static char g_scan_mask_hex[24] = "0000000000000000000000";

static struct {
    struct sdr_canvas_hdr hdr;
    u32 pixels[CANVAS_W * CANVAS_H];
} g_canvas;

static sdr_shm3_t *g_shm = NULL;
static u32 g_shm_gen = 0u;           /* field id written into slot.gen (never 0) */
static volatile s32 g_scale_native = 0; /* 0 = FULL 1080 (smooth NEON 2.25x), 1 = NATIVE 2X (NTSC 1280x960 crisp) */
static u32 g_field_seq = 0u;         /* strip-path field counter: staged SHM rows belong to one field */
static int g_on_time_ref = 0;        /* committed field ended on natural schedule */

static int shm_ensure_mapped(void)
{
    if (g_shm) return 0;
    s64 fd = sys_open(PATH_SHM_BIN, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return -1;
    if (sys_ftruncate((int)fd, sizeof(sdr_shm3_t)) < 0) {
        sys_close((int)fd);
        return -1;
    }
    void *m = sys_mmap(NULL, sizeof(sdr_shm3_t), PROT_READ | PROT_WRITE, MAP_SHARED, (int)fd, 0);
    sys_close((int)fd);
    if (m == (void *)-1 || !m) return -1;
    g_shm = (sdr_shm3_t *)m;
    __atomic_store_n(&g_shm->magic, 0u, __ATOMIC_RELEASE); /* readers ignore until fully set up */
    g_shm->version      = SDR_SHM3_VERSION;
    g_shm->hdr_size     = (u32)__builtin_offsetof(sdr_shm3_t, ovl);
    g_shm->nslots       = SHM3_NSLOTS;
    g_shm->max_w        = SHM3_MAX_W;
    g_shm->max_h        = SHM3_MAX_H;
    g_shm->ovl_w        = SHM3_OVL_W;
    g_shm->ovl_h        = SHM3_OVL_H;
    g_shm->mode         = 1u;
    g_shm->source       = SHM3_SOURCE_ANALOG;
    g_shm->flags        = g_aspect_16_9 ? 0u : 1u;
    g_shm->present_mode = SHM3_PRESENT_FIELD;
    g_shm->scaler_mode  = __atomic_load_n(&g_scale_native, __ATOMIC_RELAXED) ? SHM3_SCALER_NATIVE2X
                                                                             : SHM3_SCALER_SMOOTH;
    g_shm->active_slot  = 0u;
    g_shm->build_slot   = 1u;
    for (u32 i = 0u; i < SHM3_NSLOTS; i++) {
        g_shm->slot[i].gen = 0u;
        g_shm->slot[i].rows_ready = 0u;
        g_shm->slot[i].h = 0u;
    }
    for (u32 i = 0u; i < SHM3_OVL_W * SHM3_OVL_H; i++) g_shm->ovl[i] = 0u;
    __atomic_store_n(&g_shm->magic, SDR_SHM3_MAGIC, __ATOMIC_RELEASE);
    /* Tiny 64-byte sentinel for analog_menu's am_live_analog_active() & switch-aircraft check */
    struct sdr_canvas_hdr sentinel;
    mset(&sentinel, 0, sizeof(sentinel));
    sentinel.magic = SDR_CANVAS_MAGIC;
    sentinel.w     = CANVAS_W;
    sentinel.h     = CANVAS_H;
    sentinel.mode  = 1u;
    write_file_atomic(PATH_CANVAS_TMP, PATH_CANVAS_BIN, &sentinel, sizeof(sentinel));
    return 0;
}

static void shm_wake(void)
{
    u32 ps = __atomic_load_n(&g_shm->pub_seq, __ATOMIC_RELAXED) + 1u;
    if (ps == 0u) ps = 1u;
    __atomic_store_n(&g_shm->pub_seq, ps, __ATOMIC_RELEASE);
    /* Cross-process FUTEX_WAKE (not _PRIVATE!) wakes mod_sdr_view in < 30 us */
    sc6(SYS_futex, (u64)&g_shm->pub_seq, (u64)FUTEX_WAKE, 4u, 0, 0, 0);
}

static void shm_close_digital(void)
{
    if (g_shm) {
        g_shm->mode = 0u;
        __atomic_store_n(&g_shm->commit_seq, g_shm->commit_seq + 1u, __ATOMIC_RELEASE);
        shm_wake();
        sys_munmap(g_shm, sizeof(sdr_shm3_t));
        g_shm = NULL;
    }
    sys_unlink(PATH_SHM_BIN);
    sys_unlink(PATH_CANVAS_BIN);
}

/* Start a new frame in the build slot (two commits old): zero gen while geometry changes so a
 * reader never pairs a new gen with old dimensions/format, then publish the new gen. */
static u32 shm3_begin(u32 w, u32 h, u32 frame_h, u32 fmt)
{
    u32 s = sdr_shm3_next_slot(__atomic_load_n(&g_shm->active_slot, __ATOMIC_RELAXED));
    sdr_shm3_slot_t *sl = &g_shm->slot[s];
    if (++g_shm_gen == 0u) g_shm_gen = 1u;
    __atomic_store_n(&sl->gen, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&sl->rows_ready, 0u, __ATOMIC_RELAXED);
    __asm__ volatile("dmb ish" ::: "memory");
    sl->w        = w;
    sl->h        = h;
    sl->stride   = SHM3_MAX_W;
    sl->frame_h  = frame_h;
    sl->fmt      = fmt;
    __asm__ volatile("dmb ish" ::: "memory");
    __atomic_store_n(&sl->gen, g_shm_gen, __ATOMIC_RELEASE);
    __atomic_store_n(&g_shm->build_slot, s, __ATOMIC_RELEASE);
    return s;
}

/* Publish stored rows [0..rows) of the build slot as final so sdr-view can pre-scale to back buffer. */
static void shm3_stage(u32 s, u32 rows)
{
    sdr_shm3_slot_t *sl = &g_shm->slot[s];
    sl->ts_us = now_us();
    __atomic_store_n(&sl->rows_ready, rows, __ATOMIC_RELEASE);
    shm_wake();
}

static void shm3_commit(u32 s, u32 mode, u32 freq_mhz, s32 sig_db, u32 ant_sel,
                        u32 hsync_score, u32 flags, u32 hud_meta)
{
    sdr_shm3_slot_t *sl = &g_shm->slot[s];
    u64 t = now_us();
    sl->ts_us = t;
    g_shm->mode         = mode;
    g_shm->freq_mhz     = freq_mhz;
    g_shm->signal_db    = sig_db;
    g_shm->ant_sel      = ant_sel;
    g_shm->hsync_score  = hsync_score;
    g_shm->flags        = flags;
    g_shm->hud_meta     = hud_meta;
    g_shm->present_mode = SHM3_PRESENT_FIELD;
    g_shm->scaler_mode  = __atomic_load_n(&g_scale_native, __ATOMIC_RELAXED) ? SHM3_SCALER_NATIVE2X
                                                                             : SHM3_SCALER_SMOOTH;
    g_shm->frame_ts_us  = t;
    __atomic_store_n(&sl->rows_ready, sl->h, __ATOMIC_RELEASE);
    __atomic_store_n(&g_shm->active_slot, s, __ATOMIC_RELEASE);
    __atomic_store_n(&g_shm->commit_seq, g_shm->commit_seq + 1u, __ATOMIC_RELEASE);
    shm_wake();
}

/* 640x360 UI screens (scan card): exact legacy 3x path on the presenter. */
static u32 *shm_acquire_draw_buf(u32 *out_slot)
{
    if (shm_ensure_mapped() == 0 && g_shm) {
        u32 s = shm3_begin(SHM3_UI_W, SHM3_UI_H, SHM3_UI_H, SHM3_FMT_UI | SHM3_FMT_NEAREST);
        if (out_slot) *out_slot = s;
        return g_shm->pixels[s];
    }
    if (out_slot) *out_slot = 0xffffffffu;
    return g_canvas.pixels;
}

static void shm_commit_draw_buf(u32 slot, u32 mode, u32 freq_mhz, s32 sig_db,
                                u32 ant_sel, u32 hsync_score, u32 seq)
{
    if (g_shm && slot < SHM3_NSLOTS) {
        for (u32 i = 0u; i < SHM3_OVL_W * SHM3_OVL_H; i++) g_shm->ovl[i] = 0u;
        shm3_commit(slot, mode, freq_mhz, sig_db, ant_sel, hsync_score, 0u, 0u);
        return;
    }
    g_canvas.hdr.magic       = SDR_CANVAS_MAGIC;
    g_canvas.hdr.w           = CANVAS_W;
    g_canvas.hdr.h           = CANVAS_H;
    g_canvas.hdr.seq         = seq;
    g_canvas.hdr.mode        = mode;
    g_canvas.hdr.freq_mhz    = freq_mhz;
    g_canvas.hdr.signal_db   = sig_db;
    g_canvas.hdr.ant_sel     = ant_sel;
    g_canvas.hdr.hsync_score = hsync_score;
    write_file_atomic(PATH_CANVAS_TMP, PATH_CANVAS_BIN, &g_canvas, sizeof(g_canvas));
}

/* Tiny 5x7 ASCII bitmap font (mixed-case + digits + symbols) for canvas HUD */
static u8 font5x7_row(char c, int r)
{
    static const u8 DIG[10][7] = {
        {0x0e,0x11,0x13,0x15,0x19,0x11,0x0e}, {0x04,0x0c,0x04,0x04,0x04,0x04,0x0e},
        {0x0e,0x11,0x01,0x06,0x08,0x10,0x1f}, {0x1e,0x01,0x01,0x0e,0x01,0x01,0x1e},
        {0x02,0x06,0x0a,0x12,0x1f,0x02,0x02}, {0x1f,0x10,0x1e,0x01,0x01,0x11,0x0e},
        {0x06,0x08,0x10,0x1e,0x11,0x11,0x0e}, {0x1f,0x01,0x02,0x04,0x08,0x08,0x08},
        {0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e}, {0x0e,0x11,0x11,0x0f,0x01,0x02,0x0c}
    };
    static const u8 LET[26][7] = {
        {0x0e,0x11,0x11,0x1f,0x11,0x11,0x11}, {0x1e,0x11,0x11,0x1e,0x11,0x11,0x1e},
        {0x0e,0x11,0x10,0x10,0x10,0x11,0x0e}, {0x1c,0x12,0x11,0x11,0x11,0x12,0x1c},
        {0x1f,0x10,0x10,0x1e,0x10,0x10,0x1f}, {0x1f,0x10,0x10,0x1e,0x10,0x10,0x10},
        {0x0e,0x11,0x10,0x17,0x11,0x11,0x0f}, {0x11,0x11,0x11,0x1f,0x11,0x11,0x11},
        {0x0e,0x04,0x04,0x04,0x04,0x04,0x0e}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0c},
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1f},
        {0x11,0x1b,0x15,0x15,0x11,0x11,0x11}, {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
        {0x0e,0x11,0x11,0x11,0x11,0x11,0x0e}, {0x1e,0x11,0x11,0x1e,0x10,0x10,0x10},
        {0x0e,0x11,0x11,0x11,0x15,0x12,0x0d}, {0x1e,0x11,0x11,0x1e,0x14,0x12,0x11},
        {0x0f,0x10,0x10,0x0e,0x01,0x01,0x1e}, {0x1f,0x04,0x04,0x04,0x04,0x04,0x04},
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0e}, {0x11,0x11,0x11,0x11,0x11,0x0a,0x04},
        {0x11,0x11,0x11,0x15,0x15,0x1b,0x11}, {0x11,0x11,0x0a,0x04,0x0a,0x11,0x11},
        {0x11,0x11,0x0a,0x04,0x04,0x04,0x04}, {0x1f,0x01,0x02,0x04,0x08,0x10,0x1f}
    };
    static const u8 LOW[26][7] = {
        {0x00,0x00,0x0e,0x01,0x0f,0x11,0x0f}, {0x10,0x10,0x1e,0x11,0x11,0x11,0x1e},
        {0x00,0x00,0x0e,0x10,0x10,0x10,0x0e}, {0x01,0x01,0x0f,0x11,0x11,0x11,0x0f},
        {0x00,0x00,0x0e,0x11,0x1f,0x10,0x0e}, {0x06,0x08,0x1e,0x08,0x08,0x08,0x08},
        {0x00,0x0f,0x11,0x11,0x0f,0x01,0x0e}, {0x10,0x10,0x1e,0x11,0x11,0x11,0x11},
        {0x04,0x00,0x0c,0x04,0x04,0x04,0x0e}, {0x02,0x00,0x06,0x02,0x02,0x12,0x0c},
        {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, {0x0c,0x04,0x04,0x04,0x04,0x04,0x06},
        {0x00,0x00,0x1a,0x15,0x15,0x15,0x11}, {0x00,0x00,0x16,0x19,0x11,0x11,0x11},
        {0x00,0x00,0x0e,0x11,0x11,0x11,0x0e}, {0x00,0x1e,0x11,0x11,0x1e,0x10,0x10},
        {0x00,0x0f,0x11,0x11,0x0f,0x01,0x01}, {0x00,0x00,0x16,0x19,0x10,0x10,0x10},
        {0x00,0x00,0x0f,0x10,0x0e,0x01,0x1e}, {0x08,0x08,0x1e,0x08,0x08,0x09,0x06},
        {0x00,0x00,0x11,0x11,0x11,0x13,0x0d}, {0x00,0x00,0x11,0x11,0x11,0x0a,0x04},
        {0x00,0x00,0x11,0x11,0x15,0x15,0x0a}, {0x00,0x00,0x11,0x0a,0x04,0x0a,0x11},
        {0x00,0x11,0x11,0x0f,0x01,0x02,0x0c}, {0x00,0x00,0x1f,0x02,0x04,0x08,0x1f}
    };
    if (r < 0 || r >= 7) return 0;
    if (c >= '0' && c <= '9') return DIG[c - '0'][r];
    if (c >= 'A' && c <= 'Z') return LET[c - 'A'][r];
    if (c >= 'a' && c <= 'z') return LOW[c - 'a'][r];
    if (c == '-') return (r == 3) ? 0x1f : 0;
    if (c == '+') return (r == 3) ? 0x1f : (r >= 1 && r <= 5) ? 0x04 : 0;
    if (c == '.') return (r == 6) ? 0x04 : 0;
    if (c == ':') return (r == 2 || r == 5) ? 0x04 : 0;
    if (c == '|') return 0x04;
    if (c == '/') return (r >= 1 && r <= 5) ? (u8)(1u << (r - 1)) : 0;
    return 0;
}

static void px_fill_buf(u32 *dst, u32 x, u32 y, u32 w, u32 h, u32 col)
{
    for (u32 j = 0; j < h && (y + j) < CANVAS_H; j++) {
        u32 *row = &dst[(y + j) * CANVAS_W];
        for (u32 i = 0; i < w && (x + i) < CANVAS_W; i++) row[x + i] = col;
    }
}

static void px_text_buf(u32 *dst, u32 x, u32 y, const char *s, u32 col)
{
    while (*s && x + 6 < CANVAS_W) {
        for (int r = 0; r < 7; r++) {
            u8 bits = font5x7_row(*s, r);
            for (int c = 0; c < 5; c++) {
                if (bits & (0x10u >> c)) {
                    if (y + (u32)r < CANVAS_H && x + (u32)c < CANVAS_W)
                        dst[(y + (u32)r) * CANVAS_W + (x + (u32)c)] = col;
                }
            }
        }
        x += 6;
        s++;
    }
}

/* The HUD's settings as the picture file's flags (render_live_video_band has their places), kept in range. */
static u32 hud_flags(int wide)
{
    const int side = __atomic_load_n(&g_hud_side, __ATOMIC_RELAXED), layout = !!__atomic_load_n(&g_hud_layout, __ATOMIC_RELAXED);
    const int font = __atomic_load_n(&g_hud_font, __ATOMIC_RELAXED), size = __atomic_load_n(&g_hud_size, __ATOMIC_RELAXED);
    const int color = __atomic_load_n(&g_hud_color, __ATOMIC_RELAXED);
    const u32 at = side < 0 || side > 2 ? 1u : (u32)side;
    return (!wide && layout && at ? at == 2u ? 16u : 32u : 0u) | (at ? 64u : 0u) |
           (font < 0 || font > 3 ? 0u : (u32)font) << 8 | (size < 0 || size > 3 ? 1u : (u32)size) << 10 |
           (color < 0 || color > 7 ? 0u : (u32)color) << 12 | (u32)layout << 15 | at << 16;
}

static u32 band_lbl_to_idx(const char *lbl)
{
    if (!lbl || !lbl[0]) return 4u; /* R default */
    switch (lbl[0]) {
    case 'A': return 0u;
    case 'B': return 1u;
    case 'E': return 2u;
    case 'F': return 3u;
    case 'R': return 4u;
    case 'L': return 5u;
    case 'X': return 6u;
    case 'H': return 7u;
    case 'U': return 8u;
    case 'O': return 9u;
    case 'D': return 10u;
    default:  return 4u;
    }
}

static void px_fill(u32 x, u32 y, u32 w, u32 h, u32 col)
{
    px_fill_buf(g_canvas.pixels, x, y, w, h, col);
}

static void px_text(u32 x, u32 y, const char *s, u32 col)
{
    px_text_buf(g_canvas.pixels, x, y, s, col);
}

static u32 thermal_color(u8 v)
{
    /* Dark blue -> cyan -> green -> yellow -> bright red */
    u32 r, g, b;
    if (v < 64u)       { r = 4; g = v * 2u; b = 32u + v * 3u; }
    else if (v < 128u) { u32 t = v - 64u; r = 4; g = 128u + t * 2u; b = 224u - t * 3u; }
    else if (v < 192u) { u32 t = v - 128u; r = t * 4u; g = 255u; b = 32u - (t >> 1); }
    else               { u32 t = v - 192u; r = 255u; g = 255u - t * 4u; b = t * 2u; }
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

static const char *ant_chain_name(u32 idx)
{
    switch (idx) {
    case 0u: return "ANT2";
    case 1u: return "ANT3";
    case 2u: return "RX0";
    case 3u: return "RX1";
    case 4u: return "DUAL2+3";
    case 9u: return "FOUR";
    default: return "ANT2";
    }
}

static u32 g_live_fps = 0u;
static u64 g_fps_win_us = 0ULL;
static u32 g_fps_win_cnt = 0u;
/** Analog radio link down (USB error, recovery under way): the paused decode worker draws static meanwhile,
 *  so the goggles never hold the last picture. Set by the main loop, read by the worker. */
static volatile u32 g_bb_nolink = 0u;
/** When the last picture went out (render_live_video_band), for the [gap] log. */
static u64 g_last_render_us = 0ULL;
static u64 g_last_render_cpu = 0ULL;  /* demod thread CPU time (us) at the last render: [gap] tells starved from busy */
static u64 g_last_render_bbwr = 0ULL; /* stream bytes in at the last render: [gap] tells a stalled stream */
static volatile u64 g_bb_wr;          /* defined with the stream ring below */
static u32 g_auto_ant_idx = 3u;  /* Start on RX1 (0x02), probe all 4 chains on lock */
static s32 g_finetune_nf = 0;
static volatile int g_locked_ntsc = 0;

/* ---- Async Non-Blocking Analog MJPEG-in-AVI DVR Engine ----------------- */
#define DVR_SRC_MAX_H 288u
#define DVR_RING_SLOTS 4u
typedef struct {
    u32  src_h;
    int  aspect_16_9;
    int  cvbs_ok;
    int  show_banner;
    int  rec_pill;
    u32  ch_num;
    u32  freq_mhz;
    s32  sig_db;
    u32  ant_sel;
    u64  dvr_sec;
    u64  ts_us;
    char band_lbl[8];
} dvr_job_meta_t;
static u32              g_dvr_ring[DVR_RING_SLOTS][CANVAS_W * DVR_SRC_MAX_H] __attribute__((aligned(64)));
static dvr_job_meta_t   g_dvr_meta[DVR_RING_SLOTS];
static u32              g_dvr_canvas[CANVAS_W * CANVAS_H] __attribute__((aligned(64)));
static dvr_u8           g_dvr_nv12[640u * 480u * 3u / 2u] __attribute__((aligned(64)));
static dvr_u8           g_dvr_jpg[8u + DVR_JPEG_CAP + 4u];
static dvr_idx_entry_t  g_dvr_idx[DVR_MAX_FRAMES];
static dvr_u16          g_dvr_dt_ms[DVR_MAX_FRAMES];
static u8               g_dvr_stack[65536u] __attribute__((aligned(16)));
static volatile u32     g_dvr_wr = 0u;
static volatile u32     g_dvr_rd = 0u;
static volatile int     g_dvr_want = 0;
static volatile int     g_dvr_recording = 0;
static volatile u64     g_dvr_start_us = 0ULL;
static volatile u32     g_dvr_frames = 0u;
static int              g_dvr_thread_ok = 0;

/* ---- Live analog video publish (SHM v3) ----
 * The demod's native frame (640x480 NTSC / 640x576 PAL deinterlaced, or one field tagged
 * FIELD|parity for BOB/RAW) goes into the build slot and sdr-view scales it ONCE into the
 * 1080p OLED back buffer. Strips 0..2 are staged as they finish (video_stage_rows) and the
 * last strip commits the complete field atomically (0% tearing, low tail latency). */
static int g_stage_open = 0;
static u32 g_stage_slot = 0u, g_stage_rows = 0u, g_stage_total = 0u, g_stage_fmt = 0u;
static u32 g_stage_vsc  = 0u;

/* native geometry of the current field and its SHM3 format bits */
static void native_geom(int *rows, int *frame_h, unsigned *fmt)
{
    int full = 0, par = 0;
    cvbs_native_geometry(g_cv, rows, frame_h, &full);
    cvbs_field(g_cv, NULL, &par);
    *fmt = full ? 0u : (SHM3_FMT_FIELD | (par ? SHM3_FMT_PARITY : 0u) |
                        (__atomic_load_n(&g_calm, __ATOMIC_RELAXED) ? SHM3_FMT_CALM : 0u));
}

/* publish the finished rows of the open field (rows are final once a strip is done: concealed in place) */
static void video_stage_rows(int field_rows_done)
{
    if (shm_ensure_mapped() != 0 || !g_shm) return;
    int rows = 0, frame_h = 0;
    unsigned fmt = 0u;
    native_geom(&rows, &frame_h, &fmt);
    if (rows <= 0 || rows > (int)SHM3_MAX_H) return;
    if (g_stage_open && (g_stage_vsc != g_field_seq || g_stage_total != (u32)rows ||
                         g_stage_fmt != (u32)fmt)) {
        g_stage_open = 0;
    }
    if (!g_stage_open) {
        g_stage_slot  = shm3_begin(CVBS_W, (u32)rows, (u32)frame_h, (u32)fmt);
        g_stage_rows  = 0u;
        g_stage_total = (u32)rows;
        g_stage_fmt   = (u32)fmt;
        g_stage_vsc   = g_field_seq;
        g_stage_open  = 1;
    }
    int ready = cvbs_native_rows_ready(g_cv, field_rows_done);
    if (ready > (int)g_stage_rows) {
        cvbs_render_native_rows(g_cv, g_shm->pixels[g_stage_slot], (int)SHM3_MAX_W, (int)g_stage_rows, ready);
        g_stage_rows = (u32)ready;
        shm3_stage(g_stage_slot, g_stage_rows);
    }
}

/* FM-demodulated analog static over columns [x0..x1) of rows [y0..y1) (black outside). */
static void draw_static_rows(u32 *dst, u32 stride, u32 w, u32 x0, u32 x1, u32 y0, u32 y1,
                             u32 seq, const s8 *bb, u32 nbytes)
{
    u32 mask = 0u;
    if (nbytes >= 262144u) mask = 262143u;
    else if (nbytes >= 131072u) mask = 131071u;
    else if (nbytes >= 65536u) mask = 65535u;
    else if (nbytes >= 32768u) mask = 32767u;
    u32 base_off = (seq * 9973u) & mask;
    for (u32 y = y0; y < y1; y++) {
        u32 *row = dst + y * stride;
        for (u32 x = 0; x < x0; x++) row[x] = 0xff000000u;
        u32 row_off = (base_off + y * 983u) & mask;
        if (bb && mask) {
            for (u32 x = x0; x < x1; x++) {
                s32 s = (s32)bb[(row_off + x) & mask];
                s32 v = 128 + ((s * 3) >> 1);
                if (v < 0) v = 0; else if (v > 255) v = 255;
                u32 g = (u32)v;
                row[x] = 0xff000000u | (g << 16) | (g << 8) | g;
            }
        } else {
            for (u32 x = x0; x < x1; x++) row[x] = 0xff101010u;
        }
        for (u32 x = x1; x < w; x++) row[x] = 0xff000000u;
    }
}

/* Top debug OSD strip (16 px, OFF by default) and legacy REC pill (only when native 1080p HUD is OFF). */
static void draw_osd_640(u32 *dst, int cvbs_ok, const char *band_lbl, u32 ch_num, u32 freq_mhz,
                         s32 sig_db, u32 ant_sel, int show_banner, int rec_pill, u64 dvr_sec)
{
    if (show_banner) {
        px_fill_buf(dst, 0, 0, CANVAS_W, 16, AM_GROUND);
        char hud[128], *p = hud;
        p = buf_str(p, "ANALOG ");
        p = buf_str(p, band_lbl); p = buf_u64(p, ch_num);
        p = buf_str(p, " "); p = buf_u64(p, freq_mhz);
        if (ant_sel != 9u && g_finetune_nf != 0) {
            p = buf_str(p, g_finetune_nf > 0 ? "+" : "");
            p = buf_s64(p, g_finetune_nf);
        }
        p = buf_str(p, "M ");
        p = buf_s64(p, sig_db); p = buf_str(p, "dBm ");
        if (ant_sel == 0u) {
            p = buf_str(p, "AUTO:"); p = buf_str(p, ant_chain_name(g_auto_ant_idx));
        } else if (ant_sel == 9u) {
            p = buf_str(p, "MRC:4");
        } else if (ant_sel >= 5u) {
            p = buf_str(p, "MRC:2+3");
        } else {
            p = buf_str(p, ant_chain_name(ant_sel - 1u));
        }
        p = buf_str(p, g_aspect_16_9 ? " 16:9 " : " 4:3 ");
        if (cvbs_ok) {
            const cvbs_stats_t *st = cvbs_stats(g_cv);
            p = buf_str(p, st->std == CVBS_PAL ? "PAL " : "NTSC ");
            p = buf_str(p, ant_sel != 9u && g_video_mode == 1 ? "FAST " : st->color ? "CLR " : "BW ");
            {
                static const char *const dtag[4] = { "BOB ", "ELA ", "WVE ", "ADP " };
                u32 dm = (u32)__atomic_load_n(&g_deinterlace, __ATOMIC_RELAXED);
                if (dm < 4u) p = buf_str(p, dtag[dm]);
            }
            if (g_live_fps > 0u) { p = buf_u64(p, g_live_fps); p = buf_str(p, "FPS"); }
        } else {
            if (ant_sel != 9u && g_video_mode == 1) p = buf_str(p, "FAST ");
            if (g_live_fps > 0u) { p = buf_u64(p, g_live_fps); p = buf_str(p, "FPS | "); }
            p = buf_str(p, "NO SIGNAL | UP QUICK BAR");
        }
        *p = 0;
        px_text_buf(dst, 8, 5, hud, cvbs_ok ? AM_TEXT : AM_QUIET);
    }
    if (rec_pill) {
        u32 mm = (u32)((dvr_sec / 60ULL) % 100ULL);
        u32 ss = (u32)(dvr_sec % 60ULL);
        char rb[24];
        rb[0] = 'R'; rb[1] = 'E'; rb[2] = 'C'; rb[3] = ' ';
        rb[4] = (char)('0' + (mm / 10u)); rb[5] = (char)('0' + (mm % 10u));
        rb[6] = ':';
        rb[7] = (char)('0' + (ss / 10u)); rb[8] = (char)('0' + (ss % 10u));
        rb[9] = 0;
        px_fill_buf(dst, 562, 2, 74, 12, 0xff400a0a);
        if ((dvr_sec & 1ULL) == 0ULL) px_fill_buf(dst, 566, 5, 6, 6, 0xffff3838);
        px_text_buf(dst, 576, 5, rb, 0xffffd8d8);
    }
}

/* DVR copies raw native field rows AFTER shm3_commit (~0.2 ms) and leaves all scaling/OSD/JPEG
 * to the background DVR thread so recording never stalls the RT demod thread or live OLED. */
static void dvr_submit_video(u32 shm_slot, u32 shm_rows, int cvbs_ok,
                             const char *band_lbl, u32 ch_num, u32 freq_mhz, s32 sig_db,
                             u32 ant_sel, int show_banner, int rec_pill, u64 dvr_sec)
{
    if (!g_dvr_thread_ok || !__atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE) || !g_shm) return;
    u32 wr = __atomic_load_n(&g_dvr_wr, __ATOMIC_RELAXED);
    u32 rd = __atomic_load_n(&g_dvr_rd, __ATOMIC_ACQUIRE);
    if ((wr - rd) >= DVR_RING_SLOTS) return; /* DVR busy: drop recording frame, never stall live FPV feed! */
    u32 idx = wr & (DVR_RING_SLOTS - 1u);
    u32 step = (shm_rows > DVR_SRC_MAX_H) ? 2u : 1u;
    u32 out_h = shm_rows / step;
    if (out_h == 0u) return;
    if (out_h > DVR_SRC_MAX_H) out_h = DVR_SRC_MAX_H;
    const u32 *src_base = g_shm->pixels[shm_slot];
    u64 *dst64 = (u64 *)g_dvr_ring[idx];
    for (u32 y = 0u; y < out_h; y++) {
        const u64 *s64 = (const u64 *)(src_base + (y * step) * SHM3_MAX_W);
        u64 *d64 = dst64 + y * (CANVAS_W >> 1);
        for (u32 x = 0u; x < (CANVAS_W >> 1); x++) d64[x] = s64[x];
    }
    dvr_job_meta_t *m = &g_dvr_meta[idx];
    m->src_h = out_h;
    m->aspect_16_9 = g_aspect_16_9;
    m->cvbs_ok = cvbs_ok;
    m->show_banner = show_banner;
    m->rec_pill = rec_pill;
    m->ch_num = ch_num;
    m->freq_mhz = freq_mhz;
    m->sig_db = sig_db;
    m->ant_sel = ant_sel;
    m->dvr_sec = dvr_sec;
    m->ts_us = now_us();
    u32 bi = 0u;
    if (band_lbl) { while (bi < 7u && band_lbl[bi]) { m->band_lbl[bi] = band_lbl[bi]; bi++; } }
    m->band_lbl[bi] = 0;
    __atomic_store_n(&g_dvr_wr, wr + 1u, __ATOMIC_RELEASE);
    sc6(SYS_futex, (u64)&g_dvr_wr, (u64)FUTEX_WAKE_PRIVATE, 1u, 0, 0, 0);
}

static void render_live_video_band(u32 freq_mhz, const char *band_lbl, u32 ch_num,
                                   s32 sig_db, u32 ant_sel, u32 hsync_score,
                                   u32 seq, int cvbs_ok, const s8 *bb, u32 nbytes)
{
    u64 tnow = now_us();
    if (g_last_render_us != 0ULL && tnow - g_last_render_us >= 250000ULL) {
        /* the screen held one picture this long: say so, the cause is in the lines around it */
        char gb[160], *gp = gb;
        gp = buf_str(gp, "[gap] no new picture for ");
        gp = buf_u64(gp, (tnow - g_last_render_us) / 1000ULL);
        gp = buf_str(gp, " ms, nolink=");
        gp = buf_u64(gp, (u64)__atomic_load_n(&g_bb_nolink, __ATOMIC_RELAXED));
        /* demod CPU in the gap (low = it was off-CPU / waiting) and stream KiB in (~ 1200 KiB/s at 10.24 MSPS) */
        gp = buf_str(gp, " cpu_ms=");
        gp = buf_u64(gp, (thread_cpu_us() - g_last_render_cpu) / 1000ULL);
        gp = buf_str(gp, " in_kb=");
        gp = buf_u64(gp, (__atomic_load_n(&g_bb_wr, __ATOMIC_RELAXED) - g_last_render_bbwr) >> 10);
        *gp++ = '\n';
        sys_write(1, gb, (size_t)(gp - gb));
    }
    g_last_render_us = tnow;
    g_last_render_cpu = thread_cpu_us();
    g_last_render_bbwr = __atomic_load_n(&g_bb_wr, __ATOMIC_RELAXED);
    if (g_fps_win_us == 0ULL) {
        g_fps_win_us = tnow;
        g_fps_win_cnt = 1u;
    } else {
        g_fps_win_cnt++;
        u64 dt = tnow - g_fps_win_us;
        if (dt >= 1000000ULL) {
            g_live_fps = (u32)((g_fps_win_cnt * 1000000ULL + (dt >> 1)) / dt);
            g_fps_win_us = tnow;
            g_fps_win_cnt = 0u;
        }
    }

    const int show_banner = __atomic_load_n(&g_show_banner, __ATOMIC_RELAXED) ? 1 : 0;
    const u32 hud         = hud_flags(g_aspect_16_9);
    const u32 hud_side    = hud >> 16 & 3u;
    const int recording   = __atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE) ? 1 : 0;
    const u64 dvr_sec     = (recording && g_dvr_start_us > 0ULL && tnow > g_dvr_start_us)
                                ? ((tnow - g_dvr_start_us) / 1000000ULL) : 0ULL;
    const int rec_pill    = (recording && hud_side == 0) ? 1 : 0;

    /* SHM flags:
     *   bit 0     : 4:3 pillarboxed
     *   bit 2     : live signal is 59.94 Hz NTSC
     *   bit 3     : locked field-complete marker
     *   bit 4     : left 4:3 pillarbox hosts SIDE MIDDLE HUD
     *   bit 5     : right 4:3 pillarbox hosts SIDE MIDDLE HUD
     *   bit 6     : native 1080p G3 Analog HUD enabled (hud_side != 0)
     *   bits 8..9 : hud_font (0..3)
     *   bits 10..11: hud_size (0..3)
     *   bits 12..14: hud_color (0..7)
     *   bit 15    : hud_layout (0=G3 BAR, 1=SIDE MIDDLE)
     *   bits 16..17: hud_side (0=OFF, 1=RIGHT, 2=LEFT)
     *   bit 18    : field ended on natural schedule
     *   bit 19    : bit 18 is meaningful */
    int std_ntsc = cvbs_ok ? (cvbs_stats(g_cv)->std == CVBS_NTSC) : (g_locked_ntsc ? 1 : 0);
    u32 sflags = (g_aspect_16_9 ? 0u : 1u) |
                 (std_ntsc ? 4u : 0u) |
                 (cvbs_ok ? 8u : 0u) |
                 hud |
                 ((cvbs_ok && g_on_time_ref) ? (1u << 18) : 0u) |
                 (1u << 19);
    u32 dvr_clamp = (dvr_sec > 8191ULL) ? 8191u : (u32)dvr_sec;
    u32 ch_m1     = (ch_num >= 1u && ch_num <= 8u) ? (ch_num - 1u) : 0u;
    u32 hud_meta  = (g_auto_ant_idx & 3u) |
                    ((band_lbl_to_idx(band_lbl) & 0xfu) << 2) |
                    ((ch_m1 & 7u) << 6) |
                    ((cvbs_ok ? 1u : 0u) << 9) |
                    ((recording ? 1u : 0u) << 10) |
                    ((dvr_clamp & 0x1fffu) << 11) |
                    (hud_side << 24) |
                    ((show_banner ? 1u : 0u) << 26) |
                    (1u << 27); /* G3H_META_VALID_BIT */

    if (shm_ensure_mapped() != 0 || !g_shm) {
        if (cvbs_ok) {
            cvbs_blit_640x360(g_cv, g_canvas.pixels, g_aspect_16_9);
        } else {
            draw_static_rows(g_canvas.pixels, CANVAS_W, CANVAS_W, g_aspect_16_9 ? 0u : 80u,
                             g_aspect_16_9 ? CANVAS_W : (CANVAS_W - 80u), 0u, CANVAS_H, seq, bb, nbytes);
        }
        draw_osd_640(g_canvas.pixels, cvbs_ok, band_lbl, ch_num, freq_mhz, sig_db, ant_sel,
                     show_banner, rec_pill, dvr_sec);
        shm_commit_draw_buf(0xffffffffu, 1u, freq_mhz, sig_db, ant_sel, hsync_score, seq);
        g_stage_open = 0;
        return;
    }

    u32 slot;
    u32 shm_rows = 0u;
    if (cvbs_ok) {
        int rows = 0, frame_h = 0;
        unsigned fmt = 0u;
        native_geom(&rows, &frame_h, &fmt);
        if (rows > (int)SHM3_MAX_H) rows = (int)SHM3_MAX_H;
        shm_rows = (u32)rows;
        if (!(g_stage_open && g_stage_vsc == g_field_seq &&
              g_stage_total == (u32)rows && g_stage_fmt == (u32)fmt)) {
            g_stage_slot = shm3_begin(CVBS_W, (u32)rows, (u32)frame_h, (u32)fmt);
            g_stage_rows = 0u;
        }
        slot = g_stage_slot;
        if ((int)g_stage_rows < rows) {
            cvbs_render_native_rows(g_cv, g_shm->pixels[slot], (int)SHM3_MAX_W, (int)g_stage_rows, rows);
        }
    } else {
        /* one field after the other: the display's video layer takes nothing else, and DJI's menus open only above that */
        shm_rows = g_locked_ntsc ? 240u : 288u;
        slot = shm3_begin(CVBS_W, shm_rows, 2u * shm_rows, SHM3_FMT_FIELD | (g_shm_gen & 1u ? SHM3_FMT_PARITY : 0u));
        draw_static_rows(g_shm->pixels[slot], SHM3_MAX_W, CVBS_W, 0u, CVBS_W, 0u, shm_rows,
                         seq, bb, nbytes);
    }
    g_stage_open = 0;

    {
        u32 *ovl = g_shm->ovl;
        g_shm->ovl_gen |= 1u;
        __asm__ volatile("dmb ish" ::: "memory");
        for (u32 i = 0u; i < SHM3_OVL_W * SHM3_OVL_H; i++) ovl[i] = 0u;
        if (show_banner || rec_pill) {
            draw_osd_640(ovl, cvbs_ok, band_lbl, ch_num, freq_mhz, sig_db, ant_sel,
                         show_banner, rec_pill, dvr_sec);
        }
        __atomic_store_n(&g_shm->ovl_gen, g_shm->ovl_gen + 1u, __ATOMIC_RELEASE);
    }
    shm3_commit(slot, 1u, freq_mhz, sig_db, ant_sel, hsync_score, sflags, hud_meta);
    dvr_submit_video(slot, shm_rows, cvbs_ok, band_lbl, ch_num, freq_mhz, sig_db, ant_sel,
                     show_banner, rec_pill, dvr_sec);
}

static void render_live_video_canvas(u32 freq_mhz, const char *band_lbl, u32 ch_num,
                                     s32 sig_db, u32 ant_sel, u32 hsync_score,
                                     u32 seq, int cvbs_ok, const s8 *bb, u32 nbytes)
{
    render_live_video_band(freq_mhz, band_lbl, ch_num, sig_db, ant_sel, hsync_score,
                           seq, cvbs_ok, bb, nbytes);
}

static void render_canvas(u32 mode, u32 freq_mhz, const char *band_lbl, u32 ch_num,
                          s32 sig_db, u32 ant_sel, u32 hsync_score, u32 seq)
{
    g_canvas.hdr.magic       = SDR_CANVAS_MAGIC;
    g_canvas.hdr.w           = CANVAS_W;
    g_canvas.hdr.h           = CANVAS_H;
    g_canvas.hdr.seq         = seq;
    g_canvas.hdr.mode        = mode;
    g_canvas.hdr.freq_mhz    = freq_mhz;
    g_canvas.hdr.signal_db   = sig_db;
    g_canvas.hdr.ant_sel     = ant_sel;
    g_canvas.hdr.hsync_score = hsync_score;

    /* Background */
    px_fill(0, 0, CANVAS_W, CANVAS_H, AM_GROUND);

    /* Top HUD bar (24 px) */
    px_fill(0, 0, CANVAS_W, 24, AM_SELECT);
    px_fill(0, 23, CANVAS_W, 1, AM_ACCENT);
    char hud[128], *p = hud;
    px_text(12, 8, "ANALOG FPV", AM_ACCENT);
    p = buf_str(p, mode == 2 ? "SEARCHING  " : (mode == 1 ? "SPECTRUM  " : "DJI  "));
    p = buf_str(p, band_lbl); p = buf_u64(p, ch_num);
    p = buf_str(p, " "); p = buf_u64(p, freq_mhz); p = buf_str(p, " MHZ | ");
    p = buf_s64(p, sig_db); p = buf_str(p, " DBM | ");
    p = buf_str(p, ant_sel == 2 ? "ANT3" : (ant_sel == 1 ? "ANT2" : "AUTO"));
    p = buf_str(p, " | SYNC "); p = buf_u64(p, hsync_score);
    px_text(92, 8, hud, AM_TEXT);

    /* Left top: 256-bin live RF Spectrum (x=12..524, y=32..148 -> 512x116) */
    px_fill(12, 32, 512, 116, AM_SELECT);
    for (u32 gy = 48; gy < 148; gy += 24) px_fill(12, gy, 512, 1, AM_LINE);
    px_fill(12 + 256, 32, 1, 116, AM_BORDER); /* center freq marker */
    for (u32 i = 0; i < 256; i++) {
        u32 v = g_psd_db[i]; if (v > 100u) v = 100u;
        u32 pk = g_psd_peak[i]; if (pk > 100u) pk = 100u;
        u32 h  = (v * 110u) / 100u;
        u32 hp = (pk * 110u) / 100u;
        u32 x  = 12u + i * 2u;
        if (h > 0) px_fill(x, 146u - h, 2, h, AM_QUIET);
        px_fill(x, 146u - hp, 2, 2, AM_ACCENT);
    }
    px_text(16, 35, "RF SPECTRUM   15.36 MSPS", AM_TEXT);

    /* Left bottom: 120-row scrolling RF Waterfall (x=12..524, y=156..276) */
    for (u32 r = 0; r < 120u; r++) {
        u32 src_r = (g_wf_row + 120u - 1u - r) % 120u;
        u32 *dst = &g_canvas.pixels[(156u + r) * CANVAS_W + 12u];
        for (u32 i = 0; i < 256u; i++) {
            u32 col = thermal_color(g_waterfall[src_r][i]);
            dst[i * 2u] = col;
            dst[i * 2u + 1u] = col;
        }
    }
    px_text(16, 159, "WATERFALL", AM_TEXT);

    /* Bottom strip: Demodulated FM Baseband Scope (x=12..524, y=284..352) */
    px_fill(12, 284, 512, 68, AM_SELECT);
    px_fill(12, 318, 512, 1, AM_LINE);
    for (u32 i = 0; i < 512u; i++) {
        s32 y = 318 - ((s32)g_fm_scope[i] * 28) / 128;
        if (y < 286) y = 286;
        if (y > 350) y = 350;
        g_canvas.pixels[(u32)y * CANVAS_W + 12u + i] = AM_ACCENT;
    }
    px_text(16, 287, "FM VIDEO", AM_QUIET);

    /* Right column: 5.8 GHz Raceband R1-R8 Live Channel Scanner Bars (x=532..632, y=32..352) */
    px_fill(532, 32, 100, 320, AM_SELECT);
    px_text(538, 38, "RACEBAND", AM_ACCENT);
    for (u32 c = 0; c < 8u; c++) {
        u32 y = 56u + c * 36u;
        char lbl[16], *lp = lbl;
        lp = buf_str(lp, "R"); lp = buf_u64(lp, c + 1u);
        lp = buf_str(lp, " "); lp = buf_u64(lp, BAND_FREQ[4][c]);
        u32 col_txt = (BAND_FREQ[4][c] == freq_mhz) ? AM_ACCENT : AM_TEXT;
        px_text(538, y, lbl, col_txt);
        /* Signal bar */
        s32 db = g_scan_db[4][c];
        if (db == 0) db = -105;
        s32 norm = db + 110;
        if (norm < 2) norm = 2;
        if (norm > 80) norm = 80;
        u32 bw = (u32)((norm * 86) / 80);
        u32 bcol = g_scan_hit[4][c] ? AM_GOOD : AM_QUIET;
        px_fill(538, y + 12u, 86, 10, AM_LINE);
        px_fill(538, y + 12u, bw, 10, bcol);
    }

    write_file_atomic(PATH_CANVAS_TMP, PATH_CANVAS_BIN, &g_canvas, sizeof(g_canvas));
}

static void save_canvas_ppm(const char *path)
{
    s64 fd = sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    const char *hdr = "P6\n640 360\n255\n";
    sys_write((int)fd, hdr, slen(hdr));
    static u8 row_rgb[CANVAS_W * 3u];
    for (u32 y = 0; y < CANVAS_H; y++) {
        for (u32 x = 0; x < CANVAS_W; x++) {
            u32 p = g_canvas.pixels[y * CANVAS_W + x];
            row_rgb[x * 3u + 0u] = (u8)((p >> 16) & 0xffu);
            row_rgb[x * 3u + 1u] = (u8)((p >> 8)  & 0xffu);
            row_rgb[x * 3u + 2u] = (u8)(p & 0xffu);
        }
        sys_write((int)fd, row_rgb, sizeof(row_rgb));
    }
    sys_close((int)fd);
}

/* ---- Build 88-bit hex scan_mask matching analog_menu.c (11 bands x 8 channels) ---- */
static void update_scan_mask_hex(void)
{
    static const char H[] = "0123456789abcdef";
    /* analog_menu.c checks bit (b*8 + c) from LSB of the hex string (22 hex digits = 88 bits) */
    for (int nib = 21; nib >= 0; nib--) {
        u32 v = 0;
        for (int k = 0; k < 4; k++) {
            int bit = nib * 4 + k;
            int b = bit / 8;
            int c = bit % 8;
            if (b < 11 && c < 8 && g_scan_hit[b][c]) v |= (1u << k);
        }
        g_scan_mask_hex[21 - nib] = H[v & 0xfu];
    }
    g_scan_mask_hex[22] = 0;
}

/* ---- Background status worker: keeps sysfs thermal read + /data rename off RT paths ---- */
static u8           g_aux_stack[32768u] __attribute__((aligned(16)));
static volatile int g_aux_ok      = 0;
static volatile u32 g_aux_seq     = 0u;
static volatile u32 g_aux_pending = 0u;
static volatile s32 g_aux_link    = 0;
static volatile s32 g_aux_dbm     = -110;
static volatile u32 g_aux_frames  = 0u;
static volatile u32 g_aux_uptime  = 0u;

static volatile u32   g_bb_band           = 4u;
static volatile u32   g_bb_ch             = 5u;
/* O05: publish the committed channel so analog.status (tuned_band/tuned_ch, which the
 * menu adopts on open) matches it even before the next stream epoch stores g_bb_*. */
#define PUBLISH_TUNED_CH() do { \
        __atomic_store_n(&g_bb_band, cur_band, __ATOMIC_RELAXED); \
        __atomic_store_n(&g_bb_ch,   cur_ch,   __ATOMIC_RELAXED); \
    } while (0)

/* Live decoder numbers for analog.status (the menu's LIVE STATS and ANTENNA rows), set once per perf window. */
static volatile u32 g_st_dec_us = 0u, g_st_conc_pct = 0u, g_st_fp16 = 0u, g_st_chain = 0u, g_st_dual_fb = 0u;
static volatile u32 g_st_valid = 0u;
#ifdef N3_FOUR
static u32 g_four_live, g_four_fallback, g_four_hot;
static u32 g_four_restarts;      /* since the last tune, counted as gaps */
static const char *g_four_why;   /* a literal, set before g_four_fallback */
static s32 g_four_gain;
static int four_owned; /* main thread only, includes startup and teardown */

static void four_fall_back(const char *why)
{
    __atomic_store_n(&g_four_why, why, __ATOMIC_RELAXED);
    __atomic_store_n(&g_four_fallback, 1u, __ATOMIC_RELEASE);
}
#endif

static void write_analog_status_now(int link, s32 signal_db, u32 frames, u32 uptime_s)
{
    char buf[1536], *p = buf;
    s32 tc = read_soc_temp_c();
    int rf_hk = __atomic_load_n(&g_rf_hooked, __ATOMIC_RELAXED);
    p = buf_str(p, "link=");      p = buf_u64(p, (u64)(link ? 1 : 0)); p = buf_str(p, "\n");
    p = buf_str(p, "armed=0\n");
    p = buf_str(p, "signal_db="); p = buf_s64(p, signal_db);           p = buf_str(p, "\n");
    if (tc >= 0) {
        p = buf_str(p, "temp_c="); p = buf_s64(p, tc); p = buf_str(p, "\n");
    }
    const s32 mhz = read_cpu_mhz("scaling_cur_freq"), mhz_max = read_cpu_mhz("cpuinfo_max_freq");
    __atomic_store_n(&g_cpu_mhz, mhz, __ATOMIC_RELAXED);
    if (mhz > 0 && mhz_max > 0) {
        p = buf_str(p, "cpu_mhz="); p = buf_s64(p, mhz); p = buf_str(p, "\n");
        p = buf_str(p, "cpu_max_mhz="); p = buf_s64(p, mhz_max); p = buf_str(p, "\n");
    }
    p = buf_str(p, "frames=");    p = buf_u64(p, frames);              p = buf_str(p, "\n");
    p = buf_str(p, "uptime_s=");  p = buf_u64(p, uptime_s);            p = buf_str(p, "\n");
    p = buf_str(p, "recording="); p = buf_u64(p, (u64)(__atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE) ? 1 : 0)); p = buf_str(p, "\n");
    const char *die = rf_hk ? "Sparrow2-Analog-RX\n" : "Stock-O4-Digital\n";
#ifdef N3_HDZERO_IQP
    p = buf_str(p, "hdz_iqp=2\nhdz_continuous=1\nhdz_standalone=1\n");
    if (__atomic_load_n(&g_hdz_fifo, __ATOMIC_ACQUIRE) >= 0) {
        die = "Sparrow2-HDZero-RX\n";
        if (__atomic_load_n(&g_hdz_onboard, __ATOMIC_RELAXED)) p = buf_str(p, "hdz_onboard=1\n");
        if (__atomic_load_n(&g_hdz_tuning, __ATOMIC_RELAXED)) p = buf_str(p, "hdz_tuning=1\n");
        if (__atomic_load_n(&g_hdz_searching, __ATOMIC_RELAXED)) p = buf_str(p, "hdz_search=1\n");
        p = buf_str(p, "hdz_mhz="); p = buf_u64(p, __atomic_load_n(&g_hdz_mhz, __ATOMIC_RELAXED)); p = buf_str(p, "\n");
    }
#endif
#ifdef N3_AVATAR
    const int avatar = __atomic_load_n(&g_avatar, __ATOMIC_ACQUIRE);
    if (avatar >= 0) p = buf_str(p, "avatar_available=1\n");
    if (avatar) die = avatar > 0 ? "Sparrow2-Avatar\n" : "Avatar-Recovery-Failed\n";
#endif
    p = buf_str(p, "die=");       p = buf_str(p, die);
    p = buf_str(p, "air_model=Sparrow2-Internal-SDR\n");
    p = buf_str(p, "air_sw=");    p = buf_str(p, rf_hk ? "s2-volatile-rx\n" : "stock-o4\n");
    p = buf_str(p, "air_hw=Sparrow2-RXDFE\n");
    p = buf_str(p, "scan_mask="); p = buf_str(p, g_scan_mask_hex);     p = buf_str(p, "\n");
    p = buf_str(p, "tuned_band="); p = buf_u64(p, __atomic_load_n(&g_bb_band, __ATOMIC_RELAXED)); p = buf_str(p, "\n");
    p = buf_str(p, "tuned_ch=");   p = buf_u64(p, __atomic_load_n(&g_bb_ch, __ATOMIC_RELAXED));   p = buf_str(p, "\n");
    p = buf_str(p, "version=" ANALG3N_VERSION "\n");
#ifdef N3_FOUR
    __atomic_store_n(&g_four_hot, tc >= N3_HOT_C, __ATOMIC_RELEASE);
    const unsigned mask = __atomic_load_n(&g_four_live, __ATOMIC_ACQUIRE) ? n3_four_mask() : 0;
    p = buf_str(p, "four_capable=1\nfour_mask="); p = buf_u64(p, mask);
    p = buf_str(p, "\nfour_gaps="); p = buf_u64(p, n3_four_gaps() + __atomic_load_n(&g_four_restarts, __ATOMIC_RELAXED));
    if (__atomic_load_n(&g_four_fallback, __ATOMIC_ACQUIRE)) {
        p = buf_str(p, "\nfour_fallback=1\nfour_reason="); p = buf_str(p, __atomic_load_n(&g_four_why, __ATOMIC_RELAXED));
    } else p = buf_str(p, "\nfour_fallback=0");
    p = buf_str(p, "\n");
#endif
    if (__atomic_load_n(&g_st_valid, __ATOMIC_RELAXED)) {
        p = buf_str(p, "fps=");        p = buf_u64(p, (u64)g_live_fps);                                        p = buf_str(p, "\n");
        p = buf_str(p, "dec_us=");     p = buf_u64(p, (u64)__atomic_load_n(&g_st_dec_us, __ATOMIC_RELAXED));   p = buf_str(p, "\n");
        p = buf_str(p, "conc_pct=");   p = buf_u64(p, (u64)__atomic_load_n(&g_st_conc_pct, __ATOMIC_RELAXED)); p = buf_str(p, "\n");
        p = buf_str(p, "fp16=");       p = buf_u64(p, (u64)__atomic_load_n(&g_st_fp16, __ATOMIC_RELAXED));    p = buf_str(p, "\n");
        u32 chain = __atomic_load_n(&g_st_chain, __ATOMIC_RELAXED);
#ifdef N3_FOUR
        if (chain != 9u || mask == 15u)
#endif
        {
            p = buf_str(p, "ant_active="); p = buf_str(p, ant_chain_name(chain)); p = buf_str(p, "\n");
        }
        p = buf_str(p, "dual_fallback="); p = buf_u64(p, (u64)__atomic_load_n(&g_st_dual_fb, __ATOMIC_RELAXED)); p = buf_str(p, "\n");
        p = buf_str(p, __atomic_load_n(&g_bb_wide, __ATOMIC_RELAXED) ? "rx_mhz=20\n" : "rx_mhz=10\n");
    }
    write_file_atomic(PATH_ANALOG_TMP, PATH_ANALOG_ST, buf, (size_t)(p - buf));
}

static void write_analog_status(int link, s32 signal_db, u32 frames, u32 uptime_s)
{
    if (!__atomic_load_n(&g_aux_ok, __ATOMIC_ACQUIRE)) {
        write_analog_status_now(link, signal_db, frames, uptime_s);
        return;
    }
    __atomic_store_n(&g_aux_link,   link,      __ATOMIC_RELAXED);
    __atomic_store_n(&g_aux_dbm,    signal_db, __ATOMIC_RELAXED);
    __atomic_store_n(&g_aux_frames, frames,    __ATOMIC_RELAXED);
    __atomic_store_n(&g_aux_uptime, uptime_s,  __ATOMIC_RELAXED);
    __atomic_store_n(&g_aux_pending, 1u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_aux_seq, 1u, __ATOMIC_RELEASE);
    sc6(SYS_futex, (u64)&g_aux_seq, (u64)FUTEX_WAKE_PRIVATE, 1u, 0, 0, 0);
}

static void aux_worker_main(void)
{
    sc6(SYS_setpriority, 0, 0, (u64)(s64)4, 0, 0, 0); /* background: never preempt USB3/demod */
    u32 seen = 0u;
    for (;;) {
        u32 seq = __atomic_load_n(&g_aux_seq, __ATOMIC_ACQUIRE);
        if (seq != seen || __atomic_exchange_n(&g_aux_pending, 0u, __ATOMIC_ACQ_REL)) {
            seen = seq;
            __atomic_store_n(&g_aux_pending, 0u, __ATOMIC_RELAXED);
            write_analog_status_now(__atomic_load_n(&g_aux_link,   __ATOMIC_RELAXED),
                                    __atomic_load_n(&g_aux_dbm,    __ATOMIC_RELAXED),
                                    __atomic_load_n(&g_aux_frames, __ATOMIC_RELAXED),
                                    __atomic_load_n(&g_aux_uptime, __ATOMIC_RELAXED));
            continue;
        }
        sc6(SYS_futex, (u64)&g_aux_seq, (u64)FUTEX_WAIT_PRIVATE, (u64)seq, 0, 0, 0);
    }
}

/* ---- Process raw auto-shifted int8 I/Q field 100% on E3T Cortex-A55 (ZERO M7 FM math!) ---- */
static u32 g_nolock_streak = 0;
static u32 g_poor_streak   = 0;
static volatile s32 g_rf_gain_mode = 0;  /* 0=AUTO, 1=LOW, 2=MED, 3=HIGH, 4=MAX, 100..113=exact idx */
static volatile s32 g_rf_gain_idx  = 12; /* 0..13 (12 = stock 0 dB: r21=0x7c, r25=0x16) */
static u32          g_agc_hi_streak  = 0u;
static u32          g_agc_low_streak = 0u;
static int g_seize_on = 0;   /* N3 seize fix word is live on the radio (see seize_apply) */
static int g_seize_stub = 0; /* N3 zero-seize stub is live (s2_rf_switch.sh, n3_zero_seize): nothing to patch, retunes stay instant */
static volatile int g_n3_0900 = 0; /* seize word seen (stock or patched): N3 0900 L1C2, no AUTO gain steps */
static inline u32 cp_offload_active(void)
{
    if (!__atomic_load_n(&g_cp_ready, __ATOMIC_ACQUIRE)) return 0u;
    if (__atomic_load_n(&g_n3_0900, __ATOMIC_ACQUIRE))
        return __atomic_load_n(&g_cp_want, __ATOMIC_ACQUIRE) ? 1u : 0u;
    return 1u;
}
static inline u32 dsp_offload_active(void)
{
    if (!__atomic_load_n(&g_dsp_ready, __ATOMIC_ACQUIRE)) return 0u;
    return __atomic_load_n(&g_dsp_want, __ATOMIC_ACQUIRE) ? 1u : 0u;
}

/* 104-byte Thumb-2 L1C2 volatile DSP-reset trampoline (N3 01.00.0900 SHARERAM 0x73068080).
 * Hooked at 0x73029EBC (bl 0x730528ba -> bl 0x73068080); executes L1C-private 0x50013090/94
 * DSP reset pulse on demand when AP writes DSP_STAGE0_ADDR to 0x7124FFF4, then clears it. */
static const u32 g_dsp_l1c_tramp[26] = {
    0x4c16b51fu, 0x30016860u, 0x68206060u, 0x4a14b308u,
    0x60504b14u, 0x60912101u, 0x0100f242u, 0xd1fd3901u,
    0x60192103u, 0x0100f242u, 0xd1fd3901u, 0x60592103u,
    0x0100f242u, 0xd1fd3901u, 0x60912100u, 0x0100f242u,
    0xd1fd3901u, 0x60d12120u, 0x60212100u, 0x300168a0u,
    0xe8bd60a0u, 0xf7ea401fu, 0x0000bbf0u, 0x2004fff4u,
    0x500d0000u, 0x50013090u,
};

static int s2_w32_batch(int fd, const u32 *kv, u32 npairs)
{
    if (g_spec_pending && spec_consume(fd, 3000) != 0) return -1;
    while (npairs > 0u) {
        u32 n = npairs > 60u ? 60u : npairs;
        u8 pkt[sizeof(struct odji_req) + 60u * 8u];
        struct odji_req *req = (struct odji_req *)pkt;
        req->magic = ODJI_MAGIC;
        req->cmd   = CMD_W32_BATCH;
        req->a0    = n;
        req->a1    = 0u;
        req->a2    = 0u;
        req->a3    = 0u;
        u32 *dst = (u32 *)(pkt + sizeof(struct odji_req));
        for (u32 i = 0u; i < n * 2u; i++) dst[i] = kv[i];
        u32 plen = (u32)sizeof(struct odji_req) + n * 8u;
        if (bulk_xfer(fd, EP_OUT, pkt, plen, 2000) != (s64)plen) return -1;
        struct odji_rsp rsp;
        if (bulk_read_exact(fd, (u8 *)&rsp, sizeof(rsp), 2000) != 0) return -1;
        if (rsp.magic != ODJI_MAGIC || rsp.cmd != CMD_W32_BATCH || rsp.status != n) return -1;
        kv += n * 2u;
        npairs -= n;
    }
    return 0;
}

static int dsp_upload_words(int fd, u32 dst_addr, const u32 *words, u32 nwords)
{
    u32 kv[120];
    u32 off = 0u;
    while (off < nwords) {
        u32 n = nwords - off;
        if (n > 60u) n = 60u;
        for (u32 i = 0u; i < n; i++) {
            kv[i * 2u + 0u] = dst_addr + (off + i) * 4u;
            kv[i * 2u + 1u] = words[off + i];
        }
        if (s2_w32_batch(fd, kv, n) != 0) return -1;
        off += n;
    }
    return 0;
}

static int dsp_upload_file(int fd, const char *path, u32 dst_addr, u32 max_bytes)
{
    static u8 fbuf[28672]; /* up to 28 KiB DSP binary */
    if (max_bytes > sizeof(fbuf)) max_bytes = (u32)sizeof(fbuf);
    s64 ffd = sys_open(path, O_RDONLY, 0);
    if (ffd < 0) return -1;
    u32 tot = 0u;
    while (tot < max_bytes) {
        s64 n = sys_read((int)ffd, fbuf + tot, max_bytes - tot);
        if (n <= 0) break;
        tot += (u32)n;
    }
    sys_close((int)ffd);
    if (tot < 16u) return -2;
    while (tot & 3u) fbuf[tot++] = 0u;
    return dsp_upload_words(fd, dst_addr, (const u32 *)fbuf, tot >> 2);
}

static int dsp_boot_load(int fd, int force_reload)
{
    if (fd < 0) return -1;
    struct odji_rsp rsp;
    u32 magic = 0u, rb = 0u;
    if (s2_cmd(fd, CMD_R32, DSP_CTRL_ADDR, 1u, 0, 0, &rsp, &magic, 4u, 1000) != 0 || rsp.len < 4u)
        return -1;
    if (magic == DSP_READY_MAGIC && !force_reload) {
        __atomic_store_n(&g_dsp_ready, 1u, __ATOMIC_RELEASE);
        return 0;
    }
    if (dsp_upload_file(fd, PATH_DSP_STAGE0, DSP_STAGE0_ADDR, 1024u) != 0) {
        err_str("[dsp] failed to upload " PATH_DSP_STAGE0 "\n");
        return -2;
    }
    if (dsp_upload_file(fd, PATH_DSP_KERNEL, DSP_STAGE1_ADDR, 27648u) != 0) {
        err_str("[dsp] failed to upload " PATH_DSP_KERNEL "\n");
        return -3;
    }
    if (magic == DSP_READY_MAGIC && force_reload) {
        /* Hot-reload in place via op=3 (jumps to Stage-0 at 0x733B7000 -> PDMA -> PTCM 0x29100) */
        u32 seq = 0u;
        s2_cmd(fd, CMD_R32, DSP_CTRL_ADDR + 0x0cu, 1u, 0, 0, &rsp, &seq, 4u, 1000);
        u32 kv[8] = {
            DSP_CTRL_ADDR + 0x00u, 0u,
            DSP_CTRL_ADDR + 0x14u, DSP_OP_HOT_RELOAD,
            DSP_CTRL_ADDR + 0x0cu, seq + 1u,
        };
        if (s2_w32_batch(fd, kv, 3u) != 0) return -4;
    } else {
        /* Cold boot via volatile L1C2 DSP-reset trampoline (N3 01.00.0900) */
        u32 hookw = 0u;
        if (s2_cmd(fd, CMD_R32, DSP_L1C_HOOK_ADDR, 1u, 0, 0, &rsp, &hookw, 4u, 1000) != 0 || rsp.len < 4u)
            return -5;
        if (hookw != DSP_L1C_HOOK_ORIG && hookw != DSP_L1C_HOOK_PATCH) {
            err_str("[dsp] unsupported L1C hook word (not N3 01.00.0900)\n");
            return -6;
        }
        if (dsp_upload_words(fd, DSP_L1C_TRAMP_ADDR, g_dsp_l1c_tramp, 26u) != 0) return -7;
        u32 prep[10] = {
            DSP_L1C_TRIG_ADDR,     0u,
            DSP_CTRL_ADDR + 0x00u, 0u,
            DSP_CTRL_ADDR + 0x0cu, 0u,
            DSP_CTRL_ADDR + 0x10u, 0u,
            DSP_L1C_HOOK_ADDR,     DSP_L1C_HOOK_PATCH,
        };
        if (s2_w32_batch(fd, prep, 5u) != 0) return -8;
        if (s2_cmd(fd, CMD_W32, DSP_L1C_TRIG_ADDR, DSP_STAGE0_ADDR, 0, 0, &rsp, &rb, 4u, 1000) != 0)
            return -9;
    }
    for (u32 t = 0u; t < 20u; t++) {
        sleep_ms(10u);
        u32 st[4] = {0};
        if (s2_cmd(fd, CMD_R32, DSP_CTRL_ADDR, 4u, 0, 0, &rsp, st, sizeof(st), 1000) == 0 &&
            rsp.len >= 16u && st[0] == DSP_READY_MAGIC) {
            __atomic_store_n(&g_dsp_ready, 1u, __ATOMIC_RELEASE);
            char db[128], *dp = db;
            dp = buf_str(dp, "[dsp] CEVA-X PHY DSP ONLINE build=0x");
            dp = buf_hex16(dp, st[1] >> 16); dp = buf_hex16(dp, st[1]);
            dp = buf_str(dp, " hb="); dp = buf_u64(dp, (u64)st[2]);
            *dp++ = '\n'; *dp = 0;
            out_str(db);
            return 0;
        }
    }
    __atomic_store_n(&g_dsp_ready, 0u, __ATOMIC_RELEASE);
    err_str("[dsp] CEVA-X PHY DSP boot timeout (magic not seen)\n");
    return -10;
}
static volatile u32 g_inline_gain    = 1u;  /* see request_rf_gain_idx */
static s32          g_gain_pending   = -1;  /* inline gain step for the next stream request */

static void apply_rf_gain_idx(int fd, s32 idx)
{
    if (idx < 0) idx = 0;
    if (idx > 13) idx = 13;
    if (fd >= 0) {
        struct odji_rsp rsp;
        u32 res[4] = {0};
        if (s2_cmd(fd, CMD_SET_RX_GAIN, (u32)idx, 0u, 0u, 0u,
                   &rsp, res, sizeof(res), 1000) == 0) {
            g_rf_gain_idx = idx;
            g_gain_pending = -1;   /* a synchronous apply supersedes a queued inline step */
            char lbuf[128], *lp = lbuf;
            lp = buf_str(lp, "[sdr] HW RFIC gain -> idx="); lp = buf_u64(lp, (u64)idx);
            lp = buf_str(lp, " r21=0x"); lp = buf_hex16(lp, res[0]);
            lp = buf_str(lp, " r25=0x"); lp = buf_hex16(lp, res[1]);
            lp = buf_str(lp, " tpls=");  lp = buf_u64(lp, res[2]);
            *lp++ = '\n';
            sys_write(1, lbuf, (size_t)(lp - lbuf));
        }
    }
}
/* Inline gain (analog.cmd set-inlinegain 0|1, default 1; needs the matching hook). While streaming, a gain
 * step rides on the next CMD_IQ_FIELD_FM request (a2 = 0x40000000 | idx) instead of a separate
 * CMD_SET_RX_GAIN between epochs, which made the hook drain its TX ring and overran the 10 ms DMA ring
 * (a burst of holes and up to ~1 s of stutter per step). */
static void request_rf_gain_idx(int fd, s32 idx, int streaming)
{
    if (idx < 0) idx = 0;
    if (idx > 13) idx = 13;
    if (!(streaming && g_inline_gain)) {
        apply_rf_gain_idx(fd, idx);
        return;
    }
    g_gain_pending = idx;
    g_rf_gain_idx  = idx;   /* the AGC streak logic acts on the requested step */
    char lbuf[64], *lp = lbuf;
    lp = buf_str(lp, "[sdr] HW RFIC gain -> idx="); lp = buf_u64(lp, (u64)idx);
    lp = buf_str(lp, " (inline)\n");
    sys_write(1, lbuf, (size_t)(lp - lbuf));
}

static int g_pol_locked    = 0;
static u64 g_last_good_us  = 0;
static s32 g_ant_scores[4] = { -1000, -1000, -1000, -1000 };
static volatile u32 g_ant_probe_rem = 1u; /* Single 4 ms 4-chain blitz probe on fresh lock */
/* DUAL (0x0c) stuck in dup=1 even after the bw re-clock: the 16 B/sample MRC loop runs below
 * real time on the M7 (measured ~6-11 overruns per 82 ms epoch, usb_ms ~120), so every field
 * has a 3 ms hole and lock never holds (black/white flashes, torn frames). Use the best
 * single chain (AUTO) instead until the antenna setting or analog mode is changed. */
static int g_dual_fallback = 0;
/* DUAL dropped the radio off USB: stay on one antenna (across re-entry too) until the user
 * actually changes the antenna setting. */
static int g_dual_crashed = 0;
static volatile u32 g_ant_probe_idx = 0u;

/* A channel's level in counts x 100, at its stronger antenna; 0: no answer. A camera sends all the time and Wi-Fi in
 * bursts, so where there is something the least of five looks counts (13 ms each; an empty channel has 3 to 5 counts). */
static u32 scan_level(int fd, u32 nf)
{
    u32 least = ~0u;
    for (u32 k = 0u; k < 5u && least >= 600u; k++) {
        struct odji_rsp rsp;
        u32 res[8] = {0};
        if (s2_cmd(fd, CMD_SCAN_CH, nf, SCAN_BYTES, 0, 0, &rsp, res, sizeof(res), 4000) != 0) return 0u;
        const u32 rms = res[4] > res[6] ? res[4] : res[6];
        if (rms < least) least = rms;
    }
    return least;
}

/* Fast Raceband R1-R8 scan (~0.35 s) used on initial Analog entry when default channel is empty */
static int quick_scan_raceband(int fd, u32 *io_band, u32 *io_ch, u32 *io_freq)
{
    u32 rms_vals[8] = {0};
    u32 best_rms = 0, best_c = 0;
    for (u32 c = 0; c < 8u; c++) {
        u32 nf = mhz_to_nf(BAND_FREQ[4][c]);
        if (!nf) continue;
        const u32 r = scan_level(fd, nf);
        rms_vals[c] = r;
        if (r > best_rms) { best_rms = r; best_c = c; }
    }
    /* Compute median noise floor across R1..R8 */
    u32 sorted[8];
    for (u32 i = 0; i < 8u; i++) sorted[i] = rms_vals[i];
    for (u32 i = 0; i < 8u; i++) {
        for (u32 j = i + 1u; j < 8u; j++) {
            if (sorted[j] < sorted[i]) { u32 t = sorted[i]; sorted[i] = sorted[j]; sorted[j] = t; }
        }
    }
    u32 med = sorted[4];
    if (best_rms >= med * 2u + 450u) {
        *io_band = 4u;
        *io_ch   = best_c + 1u;
        *io_freq = BAND_FREQ[4][best_c];
        char msg[128], *mp = msg;
        mp = buf_str(mp, "s2_sdr_daemon: auto-locked active VTX on R");
        mp = buf_u64(mp, best_c + 1u);
        mp = buf_str(mp, " ("); mp = buf_u64(mp, *io_freq);
        mp = buf_str(mp, " MHz, rms="); mp = buf_u64(mp, best_rms / 100u);
        mp = buf_str(mp, " vs med="); mp = buf_u64(mp, med / 100u);
        mp = buf_str(mp, ")\n");
        out_str(msg);
        return 1;
    }
    return 0;
}

/* ---- Process live I/Q buffer: FFT + Waterfall + FM Discriminator + FM-CVBS Video + RSSI ---- */
static s32 process_iq_frame(const u8 *raw, u32 nbytes, u32 ant_sel, int single_ant,
                            u32 *out_hsync, int *out_cvbs_ok)
{
    u32 npairs = nbytes / 8u;
    if (npairs < 512u) {
        if (out_hsync) *out_hsync = 0;
        if (out_cvbs_ok) *out_cvbs_ok = 0;
        return -110;
    }
    const s16 *s = (const s16 *)raw;

    /* Measure RMS & DC on first 4096 samples */
    u32 n_meas = npairs < 4096u ? npairs : 4096u;
    s64 si2 = 0, sq2 = 0, si3 = 0, sq3 = 0;
    for (u32 k = 0; k < n_meas; k++) {
        si2 += s[4u * k + 0u]; sq2 += s[4u * k + 1u];
        si3 += s[4u * k + 2u]; sq3 += s[4u * k + 3u];
    }
    s32 mi2 = (s32)(si2 / (s64)n_meas), mq2 = (s32)(sq2 / (s64)n_meas);
    s32 mi3 = (s32)(si3 / (s64)n_meas), mq3 = (s32)(sq3 / (s64)n_meas);
    u64 e2 = 0, e3 = 0;
    for (u32 k = 0; k < n_meas; k++) {
        s32 di2 = s[4u * k + 0u] - mi2, dq2 = s[4u * k + 1u] - mq2;
        s32 di3 = s[4u * k + 2u] - mi3, dq3 = s[4u * k + 3u] - mq3;
        e2 += (u64)(di2 * di2 + dq2 * dq2);
        e3 += (u64)(di3 * di3 + dq3 * dq3);
    }
    u32 rms2 = isqrt32((u32)((e2 * 100ULL) / n_meas)); /* x10 */
    u32 rms3 = isqrt32((u32)((e3 * 100ULL) / n_meas));
    u32 use_a3 = single_ant ? 0u : ((ant_sel == 2u) || (ant_sel == 0u && rms3 > rms2));
    u32 off = use_a3 ? 2u : 0u;
    s32 mi = use_a3 ? mi3 : mi2, mq = use_a3 ? mq3 : mq2;
    u32 rms_x10 = use_a3 ? rms3 : rms2;

    if (out_cvbs_ok) *out_cvbs_ok = 0;

    /* Averaged 256-point FFT across up to 16 non-overlapping blocks */
    u32 nblks = npairs / 256u;
    if (nblks > 16u) nblks = 16u;
    u64 psd_acc[256];
    mset(psd_acc, 0, sizeof(psd_acc));
    for (u32 b = 0; b < nblks; b++) {
        s32 re[256], im[256];
        for (u32 k = 0; k < 256u; k++) {
            u32 idx = b * 256u + k;
            /* Hann window: (1 - cos(2*pi*k/256))/2 */
            s32 w = (32768 - (s32)lut_cos(k)) >> 1; /* 0..32767 */
            re[k] = (((s32)s[4u * idx + off]     - mi) * w) >> 11;
            im[k] = (((s32)s[4u * idx + off + 1] - mq) * w) >> 11;
        }
        fft256(re, im);
        for (u32 k = 0; k < 256u; k++) {
            u32 sk = (k + 128u) & 255u; /* fftshift */
            psd_acc[sk] += (u64)((s64)re[k] * re[k] + (s64)im[k] * im[k]);
        }
    }
    for (u32 k = 0; k < 256u; k++) {
        u32 pavg = (u32)(psd_acc[k] / (nblks ? nblks : 1u));
        u32 mag  = isqrt32(pavg);
        u32 db   = (u32)approx_20log10(mag + 1u);
        if (db > 100u) db = 100u;
        g_psd_db[k] = db;
        if (db > g_psd_peak[k]) g_psd_peak[k] = db;
        else if (g_psd_peak[k] > 0) g_psd_peak[k]--;
        u32 wf = (db * 255u) / 85u;
        g_waterfall[g_wf_row][k] = (u8)(wf > 255u ? 255u : wf);
    }
    g_wf_row = (g_wf_row + 1u) % 120u;

    /* Fast FM discriminator over 2048 samples -> 512-pt decimated baseband scope + H-sync score */
    u32 n_fm = npairs < 2048u ? npairs : 2048u;
    s32 pi = s[off] - mi, pq = s[off + 1u] - mq;
    u32 sync_dips = 0;
    for (u32 k = 1u; k < n_fm; k++) {
        s32 ci = s[4u * k + off] - mi, cq = s[4u * k + off + 1u] - mq;
        s32 f  = fast_fm_discrim(pi, pq, ci, cq);
        pi = ci; pq = cq;
        if (f < -75) sync_dips++;
        if ((k & 3u) == 0u && (k >> 2) < 512u) g_fm_scope[k >> 2] = (s8)f;
    }
    if (out_hsync) {
        u32 sc = (sync_dips * 100u) / 160u;
        *out_hsync = sc > 100u ? 100u : sc;
    }

    /* Calibrated dBm estimate: rms_x10=30 (rms=3.0 noise floor) -> ~-102 dBm, rms=1000 -> -52 dBm */
    s32 dbm = -112 + approx_20log10(rms_x10 + 1u) - 10;
    if (dbm < -115) dbm = -115;
    if (dbm > -20)  dbm = -20;
    return dbm;
}

/* Live scan progress card rendered directly into zero-copy SHM so the screen never freezes! */
static u32 g_scan_seq = 1u;
static void render_scan_progress(u32 done, u32 total, u32 cur_b, u32 cur_c, u32 cur_mhz,
                                 u32 best_b, u32 best_c, s32 best_db)
{
    u32 slot = 0u;
    u32 *dst = shm_acquire_draw_buf(&slot);

    /* The 640x360 card maps to the same 1056x408 panel as HDZero at 3x. */
    px_fill_buf(dst, 0, 0, CANVAS_W, CANVAS_H, AM_GROUND);
    px_fill_buf(dst, 144, 112, 352, 136, AM_SELECT);
    px_fill_buf(dst, 144, 112, 2, 136, AM_ACCENT);
    px_text_buf(dst, 160, 126, "ANALOG FPV", AM_ACCENT);
    char count[32], *p = buf_u64(count, done);
    p = buf_str(p, " / "); buf_u64(p, total);
    px_text_buf(dst, 480u - (u32)slen(count) * 6u, 126, count, AM_QUIET);
    px_fill_buf(dst, 160, 145, 320, 1, AM_BORDER);

    char line[96];
    p = buf_str(line, "SEARCHING   ");
    p = buf_str(p, BAND_NAMES[cur_b]); p = buf_u64(p, cur_c + 1u);
    p = buf_str(p, "   "); p = buf_u64(p, cur_mhz); buf_str(p, " MHz");
    px_text_buf(dst, 160, 159, line, AM_TEXT);

    p = buf_str(line, "STRONGEST   ");
    p = buf_str(p, BAND_NAMES[best_b]); p = buf_u64(p, best_c + 1u);
    p = buf_str(p, "   "); p = buf_u64(p, BAND_FREQ[best_b][best_c]);
    p = buf_str(p, " MHz   "); p = buf_s64(p, best_db); buf_str(p, " dBm");
    px_text_buf(dst, 160, 181, line, AM_ACCENT);
    px_text_buf(dst, 160, 202, "Auto-tunes when the search ends", AM_QUIET);
    px_fill_buf(dst, 160, 225, 320, 4, AM_BORDER);
    u32 pw = total ? (done * 320u) / total : 0u;
    px_fill_buf(dst, 160, 225, pw > 320u ? 320u : pw, 4, AM_ACCENT);

    shm_commit_draw_buf(slot, 2u, cur_mhz, best_db, 0u, 0u, ++g_scan_seq);
}

static s32 scan_dbm(u32 rms)
{
    const s32 db = -122 + approx_20log10(rms / 10u + 1u);
    return db < -115 ? -115 : db > -20 ? -20 : db;
}

typedef struct { u32 band, ch, mhz; s32 db; } spectrum_bin;

/* A bar is one measured channel, sorted by centre frequency. F8 and R7 share one. */
static u32 spectrum_channels(spectrum_bin *bins, int all)
{
    u32 n = 0;
    for (u32 b = 0; b < 11u; b++) {
        if (!all && b >= 5u && b != 9u) continue;
        for (u32 c = 0; c < 8u; c++) {
            u32 mhz = BAND_FREQ[b][c], k = 0;
            if (!mhz_to_nf(mhz)) continue;
            while (k < n && bins[k].mhz < mhz) k++;
            if (k < n && bins[k].mhz == mhz) continue;
            for (u32 j = n++; j > k; j--) bins[j] = bins[j-1];
            bins[k] = (spectrum_bin){ b, c, mhz, 0 };
        }
    }
    return n;
}

static const spectrum_bin *spectrum_extreme(const spectrum_bin *bins, u32 n, int peak)
{
    const spectrum_bin *best = NULL;
    for (u32 i = 0; i < n; i++)
        if (bins[i].db && (!best || (peak ? bins[i].db > best->db : bins[i].db < best->db)))
            best = bins + i;
    return best;
}

static void spectrum_readout(u32 *dst, u32 x, u32 y, const spectrum_bin *bin, u32 colour)
{
    if (!bin) { px_text_buf(dst, x, y, "-", AM_QUIET); return; }
    char line[48], *p = buf_str(line, BAND_NAMES[bin->band]);
    p = buf_u64(p, bin->ch+1u); p = buf_str(p, "   ");
    p = buf_u64(p, bin->mhz); p = buf_str(p, " MHz   ");
    p = buf_s64(p, bin->db); buf_str(p, " dBm");
    px_text_buf(dst, x, y, line, colour);
}

static void spectrum_draw(const spectrum_bin *bins, u32 n, u32 at, u32 remaining)
{
    const spectrum_bin *high = spectrum_extreme(bins, n, 1);
    /* A suggestion before the first full sweep would ignore unvisited channels. */
    const spectrum_bin *low = bins[n-1].db ? spectrum_extreme(bins, n, 0) : NULL;
    u32 slot, *dst = shm_acquire_draw_buf(&slot);
    if (slot >= SHM3_NSLOTS) return; /* avoid the full-canvas file fallback for repeated sweeps */
    px_fill_buf(dst, 0, 0, CANVAS_W, CANVAS_H, AM_GROUND);
    px_fill_buf(dst, 58, 42, 524, 276, AM_SELECT);
    px_fill_buf(dst, 58, 42, 2, 276, AM_ACCENT);
    px_text_buf(dst, 78, 57, "LIVE SPECTRUM    |    Channel levels in MHz", AM_ACCENT);
    char label[40], *p = buf_u64(label, remaining);
    buf_str(p, "s   Back to stop");
    px_text_buf(dst, 562u-(u32)slen(label)*6u, 57, label, AM_QUIET);
    for (u32 i = 0; i < 4u; i++) {
        buf_s64(label, -20 - (s32)i*30);
        px_text_buf(dst, 78, 84+i*48u, label, AM_QUIET);
        px_fill_buf(dst, 106, 87+i*48u, 456, 1, AM_BORDER);
    }
    for (u32 i = 0; i < n; i++) {
        u32 x = 106 + i*456u/n, w = 456u/n - 1u;
        if (bins[i].db) {
            u32 h = 2u + (u32)(bins[i].db+115)*8u/5u;
            u32 col = bins+i == high ? AM_ACCENT : bins+i == low ? AM_GOOD : AM_QUIET;
            px_fill_buf(dst, x, 241u-h, w, h, col);
        }
        if (i == at) px_fill_buf(dst, x, 243, w, 3, AM_TEXT);
        if (i % 8 == 0 && n-i >= 5) {
            buf_u64(label, bins[i].mhz);
            px_text_buf(dst, x, 251, label, AM_QUIET);
        }
    }
    buf_u64(label, bins[n-1].mhz);
    px_text_buf(dst, 538, 251, label, AM_QUIET);
    px_text_buf(dst, 78, 276, "PEAK", AM_ACCENT);
    spectrum_readout(dst, 118, 276, high, AM_TEXT);
    px_text_buf(dst, 330, 276, "QUIETEST", AM_GOOD);
    spectrum_readout(dst, 398, 276, low, AM_TEXT);
    px_text_buf(dst, 78, 297, "Estimated levels   |   Returns to the original channel", AM_QUIET);
    shm_commit_draw_buf(slot, 2u, bins[at].mhz, bins[at].db, 0u, 0u, ++g_scan_seq);
}

/* Back reopens the menu. An incoming command also stops the sweep before the usual
 * post-search handling, which honours a return to digital even during a scan. */
static int spectrum_stop(s64 offset)
{
    s64 fd = sys_open(PATH_ANALOG_ON, O_RDONLY, 0);
    if (fd >= 0) { sys_close((int)fd); return 1; }
    fd = sys_open(PATH_ANALOG_CMD, O_RDONLY, 0);
    if (fd < 0) return 1;
    s64 end = sys_lseek((int)fd, 0, SEEK_END);
    sys_close((int)fd);
    return end != offset;
}

static void run_spectrum(int fd, int all, s64 offset)
{
    spectrum_bin bins[11*8];
    const u32 n = spectrum_channels(bins, all);
    const u64 stop = now_us() + N3_SPECTRUM_MS * 1000ULL;
    u64 next_draw = 0;
    if (!n || shm_ensure_mapped() != 0) return;
    for (u32 i = 0; now_us() < stop && !spectrum_stop(offset); i = (i+1u) % n) {
        u32 rms = scan_level(fd, mhz_to_nf(bins[i].mhz));
        bins[i].db = rms ? scan_dbm(rms) : 0;
        u64 now = now_us();
        if (now >= stop || !rms) break;
        if (now >= next_draw || i+1u == n) {
            spectrum_draw(bins, n, i, (u32)((stop-now+999999u)/1000000u));
            next_draw = now + 100000u;
        }
    }
}

static int scan_allowed(const char *line, int live)
{
    if (starts_with(line, "search ")) return 1; /* existing manual search */
    int requested = live ? streq(line, "spectrum all") || streq(line, "spectrum common") :
                           streq(line, "find-start all") || streq(line, "find-start common");
    return requested && !__atomic_load_n(&g_dvr_want, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE);
}

/* ---- Live hardware 5.8 GHz channel scan (common=A,B,E,F,R,H | all=all 11 bands) ----
 * Returns how many channels have a signal. Without one it names no best channel. */
static u32 run_live_scan(int fd, int scan_all, u32 *out_best_b, u32 *out_best_c, s32 *out_best_db)
{
    struct odji_rsp rsp;
    u32 rb = 0;
    /* Set 10 MHz BW (bw=4, 15.36 MSPS) for optimal 8 MHz analog channel selectivity */
    s2_cmd(fd, CMD_SET_BW, 4u, 0, 0, 0, &rsp, &rb, 4u, 3000);

    mset(g_scan_rms, 0, sizeof(g_scan_rms));
    mset(g_scan_db,  0, sizeof(g_scan_db));
    mset(g_scan_hit, 0, sizeof(g_scan_hit));

    static char report[8192];
    char *rp = report;
    rp = buf_str(rp, "# ODJI Sparrow2 Live 5 GHz Hardware Channel Scan\n");
    rp = buf_str(rp, "# band ch freq_mhz nf_hex rms2 rms3 pk2 pk3 est_dbm hit\n");

    u32 total_ch = 0u;
    for (u32 b = 0; b < 11u; b++) {
        if (!scan_all && b >= 5u && b != 9u) continue;
        for (u32 c = 0; c < 8u; c++) {
            if (mhz_to_nf(BAND_FREQ[b][c]) != 0u) total_ch++;
        }
    }

    u32 scanned = 0;
    u32 rms_list[88];
    u32 best_rms = 0, best_b = 4, best_c = 0;
    s32 best_db = -110;

    for (u32 b = 0; b < 11u; b++) {
        if (!scan_all && b >= 5u && b != 9u) continue; /* common: A,B,E,F,R + H */
        for (u32 c = 0; c < 8u; c++) {
            u32 mhz = BAND_FREQ[b][c];
            u32 nf  = mhz_to_nf(mhz);
            if (nf == 0u) continue;
            const u32 rms = scan_level(fd, nf);
            if (!rms) continue;
            s32 dbm = scan_dbm(rms);
            g_scan_rms[b][c] = rms;
            g_scan_db[b][c]  = dbm;
            if (scanned < 88u) rms_list[scanned] = rms;
            scanned++;
            if (rms > best_rms) { best_rms = rms; best_b = b; best_c = c; best_db = dbm; }
            if (scanned == 1u || (scanned & 1u) == 0u || scanned == total_ch) {
                render_scan_progress(scanned, total_ch, b, c, mhz, best_b, best_c, best_db);
            }
        }
    }

    /* Simple bubble sort to find median noise floor RMS */
    for (u32 i = 0; i < scanned; i++) {
        for (u32 j = i + 1; j < scanned; j++) {
            if (rms_list[j] < rms_list[i]) {
                u32 t = rms_list[i]; rms_list[i] = rms_list[j]; rms_list[j] = t;
            }
        }
    }
    u32 med_rms = scanned ? rms_list[scanned / 2u] : 350u;
    u32 thresh  = med_rms * 2u; /* 6 dB: a camera 5 dB above the noise, about the least that gives a picture */

    u32 hits = 0;
    for (u32 b = 0; b < 11u; b++) {
        for (u32 c = 0; c < 8u; c++) {
            if (g_scan_rms[b][c] == 0u) continue;
            if (g_scan_rms[b][c] >= thresh) { g_scan_hit[b][c] = 1u; hits++; }
            u32 nf = mhz_to_nf(BAND_FREQ[b][c]);
            rp = buf_str(rp, BAND_NAMES[b]); rp = buf_str(rp, " ");
            rp = buf_u64(rp, c + 1u);        rp = buf_str(rp, " ");
            rp = buf_u64(rp, BAND_FREQ[b][c]); rp = buf_str(rp, " 0x");
            rp = buf_hex16(rp, nf);          rp = buf_str(rp, " ");
            rp = buf_u64(rp, g_scan_rms[b][c] / 100u); rp = buf_str(rp, ".");
            if ((g_scan_rms[b][c] % 100u) < 10u) rp = buf_str(rp, "0");
            rp = buf_u64(rp, g_scan_rms[b][c] % 100u); rp = buf_str(rp, " ");
            rp = buf_s64(rp, g_scan_db[b][c]); rp = buf_str(rp, " ");
            rp = buf_u64(rp, g_scan_hit[b][c]); rp = buf_str(rp, "\n");
        }
    }
    update_scan_mask_hex();
    write_file_atomic(ODJI_DIR "/scan-results.txt.tmp", PATH_SCAN_TXT, report, (size_t)(rp - report));

    if (hits) {
        *out_best_b = best_b;
        *out_best_c = best_c;
        *out_best_db = best_db;
    }

    char summary[160], *sp = summary;
    sp = buf_str(sp, "SCAN DONE: ch="); sp = buf_u64(sp, scanned);
    sp = buf_str(sp, " hits="); sp = buf_u64(sp, hits);
    sp = buf_str(sp, " med_rms="); sp = buf_u64(sp, med_rms / 100u);
    sp = buf_str(sp, " best="); sp = buf_str(sp, BAND_NAMES[best_b]); sp = buf_u64(sp, best_c + 1u);
    sp = buf_str(sp, "("); sp = buf_u64(sp, BAND_FREQ[best_b][best_c]); sp = buf_str(sp, "MHz ");
    sp = buf_s64(sp, best_db); sp = buf_str(sp, "dBm) mask="); sp = buf_str(sp, g_scan_mask_hex);
    sp = buf_str(sp, "\n");
    out_str(summary);
    return hits;
}

static int g_slot2;          /* the radio receives on its second scan slot (20 MHz): 0, 1, or -1 = unknown */
static u32 g_wide_bad;       /* failed tries of that slot; from WIDE_TRIES on the stream stays at 10 MHz */
#define WIDE_TRIES 3u

/* What a start spent its time on, in ms since the request; 0 = no start under way */
static u64 g_start_us;
static u32 g_start_frames;
static void start_mark(const char *what)
{
    if (!g_start_us) return;
    char m[64], *p = buf_str(m, "[start] ");
    p = buf_str(p, what);
    p = buf_str(p, " ");
    p = buf_u64(p, (now_us() - g_start_us) / 1000ULL);
    p = buf_str(p, " ms\n");
    *p = 0;
    out_str(m);
}

/* ---- Run on-device volatile RF switcher script (/vendor/odji or /data/local/tmp/odji) ---- */
static int run_rf_switch(const char *action)
{
    const char *script = PATH_RF_SWITCH;
    s64 vfd = sys_open(PATH_RF_SWITCH_V, O_RDONLY, 0);
    if (vfd >= 0) {
        sys_close((int)vfd);
        script = PATH_RF_SWITCH_V;
    }
    s64 pid = sc6(SYS_clone, (u64)SIGCHLD, 0, 0, 0, 0, 0);
    if (pid < 0) return -1;
    if (pid == 0) {
        const char *argv[5];
        argv[0] = "/system/bin/sh";
        argv[1] = script;
        argv[2] = action;
        argv[3] = "Analog";
#ifdef N3_HDZERO_IQP
        if (g_hdz_fifo >= 0) argv[3] = "HDZero";
#endif
        argv[4] = NULL;
        const char *envp[2];
        envp[0] = "PATH=/system/bin:/vendor/bin:/vendor/odji:/data/local/tmp";
        envp[1] = NULL;
        sc6(SYS_execve, (u64)argv[0], (u64)argv, (u64)envp, 0, 0, 0);
        sc6(SYS_exit_group, 127, 0, 0, 0, 0, 0);
    }
    int status = 0;
    for (;;) {
        s64 w = sc6(SYS_wait4, (u64)pid, (u64)&status, 0, 0, 0, 0);
        if (w == -4) continue; /* EINTR */
        if (w < 0) return -1;
        break;
    }
    const int rc = ((status & 0x7f) == 0) ? ((status >> 8) & 0xff) : -1;
    g_slot2 = rc ? -1 : 0;   /* both actions reset the radio, and it starts on its first slot */
    return rc;
}

/* ms: how long to wait for the answer. DJI's own radio program never gives one. */
static int probe_hook_live(int *fdp, u32 ms)
{
    struct odji_rsp rsp;
    u32 pinfo[8] = {0};
    if (*fdp < 0) *fdp = open_sparrow2_bulk10();
    if (*fdp < 0) return 0;
    /* A pipelined epoch still queued at the M7 (retune while streaming): read it the normal
     * way. Drained raw below, s2_cmd(PING) would then wait for it again, time out and send
     * every channel change through a full radio setup (2026-12-10). */
    if (g_spec_pending) spec_consume(*fdp, 3000);
    /* After a failed stream the M7 may still be sending the abandoned epoch; its data would
     * land in the PING's 24-byte header read. Drop it (<= 256 x 64 KiB, stops at 100 ms idle). */
    for (u32 i = 0u; i < 256u; i++) {
        if (bulk_xfer(*fdp, EP_IN, g_async_buf[0], 65536u, 100u) <= 0) break;
    }
    if (s2_cmd(*fdp, CMD_PING, 0, 0, 0, 0, &rsp, pinfo, sizeof(pinfo), ms) == 0) {
        g_rf_hooked = 1;
        u32 szw = 0u;
        if (s2_cmd(*fdp, CMD_R32, SEIZE_ADDR, 1u, 0, 0, &rsp, &szw, 4u, 500) == 0 &&
            rsp.len >= 4u && (szw == SEIZE_STOCK || szw == SEIZE_PATCH || szw == SEIZE_STUB)) {
            __atomic_store_n(&g_n3_0900, 1, __ATOMIC_RELEASE);
        }
        u32 cp_rdy = 0u;
        if (s2_cmd(*fdp, CMD_R32, CP_CTRL_ADDR, 1u, 0, 0, &rsp, &cp_rdy, 4u, 500) == 0 &&
            rsp.len >= 4u && cp_rdy == CP_READY_MAGIC) {
            __atomic_store_n(&g_cp_ready, 1u, __ATOMIC_RELEASE);
            if (__atomic_load_n(&g_n3_0900, __ATOMIC_ACQUIRE) && !__atomic_load_n(&g_cp_want, __ATOMIC_ACQUIRE))
                out_str("s2_sdr_daemon: Sparrow2 CP 624MHz DSP hook READY (opt-in on N3: send 'set-cp 1' to enable)\n");
            else
                out_str("s2_sdr_daemon: Sparrow2 CP 624MHz DSP offload ACTIVE (15.36 MSPS 360-MRC + IF filter)\n");
        } else {
            __atomic_store_n(&g_cp_ready, 0u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_bb_cp, cp_offload_active(), __ATOMIC_RELEASE);
        u32 dsp_rdy = 0u;
        if (s2_cmd(*fdp, CMD_R32, DSP_CTRL_ADDR, 1u, 0, 0, &rsp, &dsp_rdy, 4u, 500) == 0 &&
            rsp.len >= 4u && dsp_rdy == DSP_READY_MAGIC) {
            __atomic_store_n(&g_dsp_ready, 1u, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&g_dsp_ready, 0u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_bb_dsp, dsp_offload_active(), __ATOMIC_RELEASE);
        return 1;
    }
    close_sparrow2_bulk10(*fdp);
    *fdp = -1;
    g_rf_hooked = 0;
    __atomic_store_n(&g_cp_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_cp, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_dsp_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_dsp, 0u, __ATOMIC_RELEASE);
    return 0;
}

static int ensure_analog_rf(int *fdp)
{
    if (g_rf_hooked && probe_hook_live(fdp, 300u)) return 0;
    start_mark("setup");
    /* Hide analog-menu overlay so user sees the centered volatile RF setup popup cleanly */
    sys_unlink(PATH_ANALOG_ON);
    out_str("s2_sdr_daemon: running on-device volatile Analog RF setup...\n");
    int rc = run_rf_switch("setup");
    g_seize_on = 0; g_seize_stub = 0; /* fresh radio images: the seize word is stock again */
    if (rc != 0) {
        err_str("s2_sdr_daemon: volatile Analog RF setup failed\n");
        g_rf_hooked = 0;
        return -1;
    }
    if (probe_hook_live(fdp, 1000u)) {
        start_mark("radio");
        out_str("s2_sdr_daemon: volatile Analog RF online\n");
        return 0;
    }
    err_str("s2_sdr_daemon: post-setup ping failed\n");
    g_rf_hooked = 0;
    return -1;
}

static void revert_to_stock_digital(int *fdp)
{
    sys_unlink(PATH_ANALOG_ON);
    shm_close_digital();
    if (*fdp >= 0) {
        close_sparrow2_bulk10(*fdp);
        *fdp = -1;
    }
    out_str("s2_sdr_daemon: reverting Sparrow2 to stock DJI O4 digital RF...\n");
    run_rf_switch("revert");
    g_rf_hooked = 0;
    g_seize_on = 0; g_seize_stub = 0;
}

static void load_analog_conf(u32 *band, u32 *ch, u32 *freq, u32 *ant)
{
    static char buf[2048];
    s64 fd = sys_open(PATH_ANALOG_CONF, O_RDONLY, 0);
    if (fd < 0) return;
    s64 n = sys_read((int)fd, buf, sizeof(buf) - 1);
    sys_close((int)fd);
    if (n <= 0) return;
    buf[n] = 0;
    /* O09: band= / channel= are parsed into locals and committed only as a tunable
     * pair, so a legacy conf holding an untunable channel keeps the prior tunable one. */
    int cf_b = -1, cf_c = -1, sat_rev = 0;
    const u32 e_band = *band, e_ch = *ch;
    char *line = buf;
    while (*line) {
        char *nl = line;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        char saved = *nl; *nl = 0;
        if (starts_with(line, "aspect=")) {
            int v = parse_dec(line + 7);
            g_aspect_16_9 = (v == 1 || v == 2) ? 1 : 0;
        } else if (starts_with(line, "banner=")) {
            int v = parse_dec(line + 7);
            __atomic_store_n(&g_show_banner, v ? 1 : 0, __ATOMIC_RELAXED);
        } else if (starts_with(line, "hud_side=")) {
            int v = parse_dec(line + 9);
            if (v < 0) v = 0;
            if (v > 2) v = 2;
            __atomic_store_n(&g_hud_side, v, __ATOMIC_RELAXED);
        } else if (starts_with(line, "hud_layout=")) {
            int v = parse_dec(line + 11) ? 1 : 0;
            __atomic_store_n(&g_hud_layout, v, __ATOMIC_RELAXED);
        } else if (starts_with(line, "hud_font=")) {
            int v = parse_dec(line + 9);
            if (v < 0) v = 0;
            if (v > 3) v = 3;
            __atomic_store_n(&g_hud_font, v, __ATOMIC_RELAXED);
        } else if (starts_with(line, "hud_size=")) {
            int v = parse_dec(line + 9);
            if (v < 0) v = 0;
            if (v > 3) v = 3;
            __atomic_store_n(&g_hud_size, v, __ATOMIC_RELAXED);
        } else if (starts_with(line, "hud_color=")) {
            int v = parse_dec(line + 10);
            if (v < 0) v = 0;
            if (v > 7) v = 7;
            __atomic_store_n(&g_hud_color, v, __ATOMIC_RELAXED);
        } else if (starts_with(line, "ant_hud=")) {
            int v = parse_dec(line + 8);
            if (v == 0)      { __atomic_store_n(&g_hud_side, 0, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 0, __ATOMIC_RELAXED); }
            else if (v == 1) { __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 0, __ATOMIC_RELAXED); }
            else if (v == 2) { __atomic_store_n(&g_hud_side, 2, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED); }
            else if (v == 3) { __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED); }
        } else if (starts_with(line, "standard=")) {
            g_std_override = parse_dec(line + 9);
        } else if (starts_with(line, "video_mode=")) {
            const char *vv = line + 11;
            if (starts_with(vv, "fast") || starts_with(vv, "bw")) g_video_mode = 1;
            else if (starts_with(vv, "raw")) g_video_mode = 0;       /* v9 RAW CLR: v10 decodes it as QUALITY */
            else if (starts_with(vv, "quality")) g_video_mode = 0;
            else {
                int v = parse_dec(vv);
                if (v >= 0 && v <= 2) g_video_mode = (v == 1) ? 1 : 0;
            }
        } else if (starts_with(line, "deinterlace=")) {
            const char *dv = line + 12;
            if (starts_with(dv, "bob")) __atomic_store_n(&g_deinterlace, 0, __ATOMIC_RELAXED);
            else if (starts_with(dv, "ela")) __atomic_store_n(&g_deinterlace, 1, __ATOMIC_RELAXED);
            else if (starts_with(dv, "weave")) __atomic_store_n(&g_deinterlace, 2, __ATOMIC_RELAXED);
            else if (starts_with(dv, "adaptive") || starts_with(dv, "auto") || starts_with(dv, "yadif")) __atomic_store_n(&g_deinterlace, 3, __ATOMIC_RELAXED);
            else {
                int v = parse_dec(dv);
                if (v >= 0 && v <= 3) __atomic_store_n(&g_deinterlace, v, __ATOMIC_RELAXED);
            }
        } else if (starts_with(line, "picture_preset=")) {
            int preset = parse_dec(line + 15);
            g_picture_preset = preset >= N3_CUSTOM && preset <= N3_RESCUE ? preset : N3_CUSTOM;
        } else if (starts_with(line, "click_filter=")) {
            g_click_med = n3_click_width(parse_dec(line + 13));
        } else if (starts_with(line, "temporal_filter=")) {
            g_temporal = parse_dec(line + 16) != 0;
        } else if (starts_with(line, "hold_lost_lines=")) {
            g_nzhide = parse_dec(line + 16) != 0;
        } else if (starts_with(line, "rx_bw=")) {
            g_rx_bw20 = (parse_dec(line + 6) == 10) ? 0 : 1;
        } else if (starts_with(line, "cp=")) {
            /* analog.conf cp=0|1: second-core (CP) demod at boot; it still needs $ODJI_DIR/n3_cp to load */
            __atomic_store_n(&g_cp_want, (parse_dec(line + 3) != 0) ? 1u : 0u, __ATOMIC_RELEASE);
        } else if (starts_with(line, "cp_dup=")) {
            g_cp_dup_ok = (parse_dec(line + 7) != 0) ? 1u : 0u;
        } else if (starts_with(line, "luma_sharp=")) {
            s32 sp = parse_dec(line + 11);
            g_sharp_pct = sp < 0 ? 0 : sp > 200 ? 200 : sp;
        } else if (starts_with(line, "color_sat=")) {
            s32 sp = parse_dec(line + 10);
            g_sat_pct = sp < 0 ? 0 : sp > 200 ? 200 : sp;
        } else if (starts_with(line, "sat_rev=")) {
            sat_rev = 1;
        } else if (starts_with(line, "scale_mode=")) {
            __atomic_store_n(&g_scale_native, parse_dec(line + 11) ? 1 : 0, __ATOMIC_RELAXED);
        } else if (starts_with(line, "gain=")) {
            int gidx = -1;
            if (sdr_gain_parse(line + 5, &gidx)) {
                g_rf_gain_mode = (gidx < 0) ? 0 : (100 + gidx);
                if (gidx >= 0) g_rf_gain_idx = gidx;
            }
        } else if (starts_with(line, "antenna=")) {
            int v = parse_dec(line + 8);
#ifdef N3_FOUR
            if (streq(line + 8, "9")) {
                __atomic_store_n(&g_cp_want, 1u, __ATOMIC_RELEASE);
                *ant = 9u;
            } else
#endif
            if (v == 5) {   /* saved menu "DUAL": DUAL 2+3 needs the CP (M7 cannot keep up) */
                __atomic_store_n(&g_cp_want, 1u, __ATOMIC_RELEASE);
                *ant = 5u;
            } else if (v >= 0 && v <= 8) {
                *ant = (v >= 5) ? 5u : (u32)v;
            }
        } else if (starts_with(line, "fine_tune=") || starts_with(line, "finetune=")) {
            /* The menu saves "fine_tune=" (auto | -3..3 MHz); "finetune=" is the old key. AUTO is
             * the nominal channel for now (no carrier tracking yet). 1 nf step = 1 MHz. */
            const char *fv = line + (line[4] == '_' ? 10 : 9);
            int v = starts_with(fv, "auto") ? 0 : parse_dec(fv);
            if (v >= -3 && v <= 3) g_finetune_nf = v;
        } else if (starts_with(line, "band=")) {
            for (u32 bi = 0; bi < 11u; bi++)
                if (BAND_NAMES[bi][0] == line[5]) cf_b = (int)bi;
        } else if (starts_with(line, "channel=")) {
            int v = parse_dec(line + 8);
            if (v >= 0 && v < 8) cf_c = v + 1;
        } else if (starts_with(line, "freq_mhz=")) {
            int v = parse_dec(line + 9);
            if (mhz_to_nf((u32)v)) *freq = (u32)v;
        }
        if (!saved) break;
        line = nl + 1;
        while (*line == '\n' || *line == '\r') line++;
    }
    if (!sat_rev && g_sat_pct == 60) g_sat_pct = 100;   /* the old default, as in the menu */
    if (cf_b >= 0 || cf_c >= 0) {
        u32 vb = (cf_b >= 0) ? (u32)cf_b : e_band;
        u32 vc = (cf_c >= 0) ? (u32)cf_c : e_ch;
        if (vc >= 1u && vc <= 8u && mhz_to_nf(BAND_FREQ[vb][vc - 1u])) {
            *band = vb; *ch = vc;
        } else {   /* untunable pair (legacy conf): keep the prior tunable channel */
            *band = e_band; *ch = e_ch;
        }
    }
}

/* ---- Load persisted scan-results.txt so Raceband R1-R8 bars show immediately ---- */
static void load_saved_scan_results(void)
{
    static char buf[8192];
    s64 fd = sys_open(PATH_SCAN_TXT, O_RDONLY, 0);
    if (fd < 0) return;
    s64 n = sys_read((int)fd, buf, sizeof(buf) - 1);
    sys_close((int)fd);
    if (n <= 0) return;
    buf[n] = 0;
    char *line = buf;
    while (*line) {
        char *nl = line;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        char saved = *nl; *nl = 0;
        if (line[0] && line[0] != '#') {
            int bi = -1;
            for (int b = 0; b < 11; b++) if (BAND_NAMES[b][0] == line[0]) { bi = b; break; }
            if (bi >= 0 && line[1] == ' ') {
                const char *p = line + 2;
                int ch = parse_dec(p);
                /* skip ch, freq, nf, rms -> parse est_dbm & hit */
                for (int f = 0; f < 4 && *p; f++) {
                    while (*p && *p != ' ') p++;
                    while (*p == ' ') p++;
                }
                s32 dbm = parse_dec(p);
                while (*p && *p != ' ') p++;
                while (*p == ' ') p++;
                int hit = parse_dec(p);
                if (ch >= 1 && ch <= 8) {
                    g_scan_db[bi][ch - 1] = dbm;
                    g_scan_hit[bi][ch - 1] = (u8)(hit ? 1 : 0);
                }
            }
        }
        if (!saved) break;
        line = nl + 1;
        while (*line == '\n' || *line == '\r') line++;
    }
    update_scan_mask_hex();
}

/* ---- Zero-Queue Lock-Free Streaming Ring + Rolling Half-Field Beam-Racing Pipeline (v9.0) ----
 * Sparrow2 streams continuous 8 KiB (0.53 ms!) FM-S8 chunks over USB 3.0 in ~41 ms warm epochs
 * (0 inter-field drain stalls, 0 command roundtrips inside an epoch, 0 CherryUSB deadlock risk).
 * USB thread writes every 2048 B (133 us!) async URB directly into a 1 MiB circular ring (g_bb_ring)
 * and wakes demod_worker_main at the EXACT packet completing each half-field (~10 ms PAL / ~8.3 ms NTSC).
 * ZERO 2-slot blocking FIFO -> ZERO stale queued fields -> ~25-35 ms glass-to-glass latency! */
#define FM_FIELD_PAL_B       315392u              /* 20.53 ms @ 15.36M (>>1 = 157,696 B @ 7.68M) */
#define FM_FIELD_NTSC_B      262144u              /* 17.07 ms @ 15.36M (>>1 = 131,072 B @ 7.68M) */
#define FM_FIELD_PAL_10M_B   212992u              /* 20.80 ms @ 10.24M = 26x8192 B = 325.0 PAL lines */
#define FM_FIELD_NTSC_10M_B  180224u              /* 17.60 ms @ 10.24M = 22x8192 B = 276.9 NTSC lines */
#define FM_EPOCH_PAL_B       1261568u             /* 82.13 ms @ 15.36M */
#define FM_EPOCH_NTSC_B      1048576u             /* 68.27 ms @ 15.36M */
#define FM_EPOCH_PAL_10M_B   843776u              /* 82.40 ms @ 10.24M = 103x8192 B (4 PAL fields, ovr=0!) */
#define FM_EPOCH_NTSC_10M_B  704512u              /* 68.80 ms @ 10.24M = 86x8192 B  (4 NTSC fields, ovr=0!) */
#define RAW_IQ8_FIELD_BYTES 614400u
#define BB_RING_SZ          1048576u              /* 1 MiB = 68.3 ms @ 15.36 MSPS (> 3.3 PAL fields) */
#define BB_RING_MASK        (BB_RING_SZ - 1u)

static u8             g_bb_ring[BB_RING_SZ]       __attribute__((aligned(64)));
static volatile u64   g_bb_wr             = 0ULL;
static volatile u64   g_bb_epoch_start_wr = 0ULL;
static volatile u64   g_bb_wake_target    = ~0ULL;
static volatile u32   g_bb_wake_seq       = 0u;
static volatile u32   g_bb_epoch          = 0u;
static volatile u32   g_bb_pk_iq          = 0u;
static volatile u32   g_bb_overruns       = 0u;
static volatile u32   g_bb_tx_diag        = 0u; /* bits 0..5=M7 start lag (0.25 ms), 6..8=tx_full_waits, 9=dup2 */
static u32            g_bb_late_ep        = 0u; /* epochs that began a whole ring late, their samples lost */
static volatile u32   g_bb_usb_ms         = 0u;
static volatile u32   g_bb_iq_pref        = 0u;
static volatile u32   g_pipe_click_x1000  = 0u;
static volatile u64   g_last_div_probe_us = 0ULL;
static volatile u64   g_probe_gap_us      = 2500000ULL; /* AUTO re-probe cooldown: doubles to max 10 s while the same chain keeps winning; reset to 2.5 s on lock loss or retune */
static volatile u32   g_bb_freq           = 5806u;
static volatile u32   g_bb_ant            = 0u;
static volatile u32   g_bb_chain          = 3u;
static volatile u32   g_bb_vmode          = 0u;
static volatile u32   g_bb_reset_epoch    = 0u;
static volatile int   g_bb_active         = 0;
static volatile int   g_bb_pause_req      = 0;
static volatile u32   g_bb_paused         = 1u;
static int            g_usb_2k_framing    = 0;

static volatile u32   g_pipe_frames       = 0u;
static volatile u32   g_shm_seq_counter   = 0u;
static volatile s32   g_pipe_dbm          = -105;
static volatile u32   g_pipe_hsync        = 0u;
static volatile u64   g_pipe_t_start      = 0ULL;
static volatile u32   g_last_pk_iq        = 0u;
static u8             g_worker_stack[65536u] __attribute__((aligned(16)));

static __attribute__((naked, noinline)) s64 spawn_worker_thread(void (*fn)(void), void *stack_top, u64 flags)
{
    __asm__ volatile(
        "sub x1, x1, #16\n\t"
        "str x0, [x1]\n\t"
        "mov x0, x2\n\t"
        "mov x2, #0\n\t"
        "mov x3, #0\n\t"
        "mov x4, #0\n\t"
        "mov x8, #220\n\t"
        "svc #0\n\t"
        "cbnz x0, 1f\n\t"
        "ldr x9, [sp]\n\t"
        "blr x9\n\t"
        "mov x0, #0\n\t"
        "mov x8, #93\n\t"
        "svc #0\n\t"
        "1:\n\t"
        "ret\n\t"
    );
}

/* ---- Adaptive 2/3-Core Zero-Livelock Futex Slice Pool for E3T Quad Cortex-A55 ----
 * Uses 2 threads (demod + 1 helper) on quarter-strips (<100 rows) so demod(2) + sdr-view(2)
 * fit cleanly in 4 Cortex-A55 cores with ZERO oversubscription, and 3 threads on full fields!
 * Futex completion barrier eliminates spin-wait livelock completely if a helper is preempted. */
static u8                       g_par_stack[2][65536u] __attribute__((aligned(16)));
static volatile u32             g_par_kick[2] = { 0u, 0u };
/* O08: helpers only spin-wait during a decode (back-to-back parfors). Cleared for the
 * render/blit parfor so they sleep before sdr-view's equal-priority upscale threads wake. */
static volatile u32             g_par_hot     = 0u;
static volatile u32             g_par_done[2] = { 0u, 0u };
static volatile u32             g_par_active  = 1u;
static volatile u32             g_par_waiter  = 0u;
static volatile int             g_par_rows    = 0;
static volatile cvbs_slice_fn g_par_fn     = NULL;
static void *volatile           g_par_ctx     = NULL;
static int                      g_par_ok      = 0;

static void futex_wait(volatile u32 *addr, u32 expected)
{
    sc6(SYS_futex, (u64)addr, (u64)FUTEX_WAIT_PRIVATE, (u64)expected, 0, 0, 0);
}

static void futex_wait_us(volatile u32 *addr, u32 expected, u64 us)
{
    struct { s64 sec, nsec; } ts = { (s64)(us / 1000000ULL), (s64)(us % 1000000ULL) * 1000 };
    sc6(SYS_futex, (u64)addr, (u64)FUTEX_WAIT_PRIVATE, (u64)expected, (u64)&ts, 0, 0);
}

static void futex_wake(volatile u32 *addr, u32 count)
{
    sc6(SYS_futex, (u64)addr, (u64)FUTEX_WAKE_PRIVATE, (u64)count, 0, 0, 0);
}

/* Debug capture ("bbdump <MiB>" in analog.cmd): the FM stream exactly as the decoder sees it,
 * plus one event per epoch header (ring position, M7 status word, time). Main thread only
 * (bb_ring_push and the epoch headers both run there); written to PATH_BBDUMP when full. */
#define PATH_BBDUMP ODJI_DIR "/bbdump.bin"
static u32  g_fail_stream = 0u; /* debug "failstream N": fail the next N epochs (tests recovery) */
static u8  *g_dump_buf = NULL;
static u64  g_dump_cap = 0ULL, g_dump_len = 0ULL, g_dump_wr0 = 0ULL;
static u32  g_dump_nev = 0u;
static u64  g_dump_ev[1024][3];

static void dump_note(u64 wr, u32 status)
{
    if (!g_dump_buf || g_dump_len >= g_dump_cap || g_dump_len == 0ULL || g_dump_nev >= 1024u) return;
    g_dump_ev[g_dump_nev][0] = wr;
    g_dump_ev[g_dump_nev][1] = status;
    g_dump_ev[g_dump_nev][2] = now_us();
    g_dump_nev++;
}

/* Gap fill (ported from djAI; analog.cmd: set-gapfill 0|1). With a signal on air the stock receiver
 * seizes the RX DMA for 6.000 ms (~17/s next to a VTX, see the hook's g_diag). The hook (FM flag 8192)
 * then emits marker bytes (+127 / -128 alternating) for the samples that never arrived, so the sample
 * timeline stays intact. bb_ring_push() replaces the marker by the blank level and records the hole; the
 * strip decoder leaves rows inside a hole to the concealment instead of losing the field. */
#define FM_FLAG_GAP_FILL 8192u
static volatile u32 g_gapfill = 1u;
/* Circle-fit DC for the CP offload (ported from djAI; analog.cmd: set-dcfit 0|1): the hook fits the
 * receiver's stepping DC offset per <= 512 samples instead of the CP's slow mean tracker. */
#define FM_FLAG_DC_FIT 16384u
static volatile u32 g_dcfit = 1u;  /* N3: on (640/640 clean strips measured with it on, 2026-12-14); OpenN3Display runs it off with their CP path */
/* The hook's ring holds 30.72 MSPS (second scan slot); it still emits 15.36 MSPS FM-S8. */
#define FM_FLAG_WIDE20  32768u
#define FM_FLAG_RING_LK 65536u   /* RXDFE ring in AP LK-SRAM 0x61100000 (512 KiB, 1 antenna) */
#define FM_FLAG_SEIZE_LIVE 131072u /* the seize fix (or zero-seize stub) is live: the CP may use the 9.30 ms ring */
#define FM_FLAG_DSP_OFFLOAD 262144u /* Sparrow2 CEVA-X PHY DSP 850 MHz vector CORDIC + 2-ant MRC offload */
static volatile int g_ring_lk = 1;      /* 1 = LK-SRAM ring (set-ringlk 0|1); default since 2026-12-12 */

/* The radio's search has two scan slots: the first passes 10 MHz, the second 20 MHz at 30.72 MSPS (N3 bench 2026-12-18,
 * docs/safety.md). The set-up script fixes it to the first. The word lives in the radio's RAM and goes with its reset. */
#define N3_SLOT_PICK 0x73029da4u  /* the slot the search wants: movs r0, #slot; nop */
#define N3_SLOT_NOW  0x7124c500u  /* the search's own notes: second byte = the slot it has set up */

/**
 * Moves the receiver to another scan slot: some 20 ms, and the tuner's 35 ms without samples. Sets g_slot2.
 * @param slot 0 = first (10 MHz), 1 = second (20 MHz)
 * @return 1 done, 0 not the set-up script's word (nothing written), -1 link lost or the slot did not change
 */
static int n3_scan_slot(int fd, u32 slot)
{
    struct odji_rsp rsp;
    u32 rb = 0u;
    if (s2_cmd(fd, CMD_R32, N3_SLOT_PICK, 1u, 0, 0, &rsp, &rb, 4u, 1000)) return -1;
    if ((rb & ~1u) != 0xbf002000u) {
        g_slot2 = 0;
        return 0;
    }
    g_n3_0900 = 1;
    g_slot2 = -1;
    if (s2_cmd(fd, CMD_W32, N3_SLOT_PICK, 0xbf002000u | slot, 0, 0, &rsp, &rb, 4u, 3000)) return -1;
    for (u32 i = 0u; i < 350u; i++) {
        if (i) sleep_ms(2u);
        if (s2_cmd(fd, CMD_R32, N3_SLOT_NOW, 1u, 0, 0, &rsp, &rb, 4u, 1000)) return -1;
        if (((rb >> 8) & 0xffu) != slot) continue;
        sleep_ms(35u);
        g_slot2 = (int)slot;
        return 1;
    }
    return -1;
}

/* 24 KiB USB TX requests in the hook (ported from djAI): 12x fewer USB transfers. */
#define FM_FLAG_BIGREQ 4096u
static volatile u32 g_bigreq = 1u;
static volatile u32 g_fill_byte;          /* raw int8 blank level, set once a strip has measured it */
/* Holes (marker runs) in absolute stream positions. Single writer: the stream thread. */
#define BB_HOLES 32u
static struct { u64 s, e; } g_bb_holes[BB_HOLES];
static volatile u32 g_bb_hole_n;          /* holes recorded so far (index = n % BB_HOLES) */
static volatile u64 g_bb_hole_open;       /* start + 1 of a hole that still runs at the ring head, else 0 */

static inline int bb_is_mark(u8 b) { return (b == 0x7fu || b == 0x80u) ? 1 : 0; }
static inline int bb_mark8(const u8 *p)
{
    if (!bb_is_mark(p[0]) || (u8)(p[0] ^ p[1]) != 0xffu) return 0;
    return (p[2] == p[0] && p[3] == p[1] && p[4] == p[0] && p[5] == p[1] && p[6] == p[0] && p[7] == p[1]) ? 1 : 0;
}
static void bb_hole_record(u64 s, u64 e)
{
    u32 n = g_bb_hole_n;
    g_bb_holes[n % BB_HOLES].s = s;
    g_bb_holes[n % BB_HOLES].e = e;
    __atomic_store_n(&g_bb_hole_n, n + 1u, __ATOMIC_RELEASE);
}
static void bb_ring_fill(u64 pos, u32 n, u8 v)
{
    for (u32 k = 0u; k < n; k++) g_bb_ring[(u32)((pos + k) & (u64)BB_RING_MASK)] = v;
}
/* Find marker runs (>= 256 B) in a chunk about to land at stream position wr; returns the ranges to blank */
static u32 bb_hole_scan(const u8 *src, u32 n, u64 wr, u32 pa[4], u32 pb[4])
{
    u32 np = 0u, i = 0u;
    u64 open = g_bb_hole_open;
    if (open) {
        while (i < n && bb_is_mark(src[i])) i++;
        pa[np] = 0u; pb[np] = i; np++;
        if (i >= n) return np;
        bb_hole_record(open - 1ULL, wr + i);
        __atomic_store_n(&g_bb_hole_open, 0ULL, __ATOMIC_RELEASE);
    }
    for (; i + 8u <= n && np < 4u; i += 64u) {
        if (!bb_mark8(src + i)) continue;
        u32 a = i, b = i + 8u;
        while (a > 0u && bb_is_mark(src[a - 1u])) a--;
        while (b < n && bb_is_mark(src[b])) b++;
        if (b < n && b - a < 256u) { i = b & ~63u; continue; }
        u64 hs = wr + a;
        if (a == 0u) {   /* the run may have started in the tail of the previous chunk */
            u32 back = 0u;
            while (back < 128u && hs > 0ULL && bb_is_mark(g_bb_ring[(u32)((hs - 1ULL) & (u64)BB_RING_MASK)])) { hs--; back++; }
            if (back) bb_ring_fill(hs, back, (u8)(g_fill_byte & 0xffu));
        }
        pa[np] = a; pb[np] = b; np++;
        if (b >= n) { __atomic_store_n(&g_bb_hole_open, hs + 1ULL, __ATOMIC_RELEASE); return np; }
        bb_hole_record(hs, wr + b);
        i = b & ~63u;
    }
    return np;
}

/* Arrival times of the stream: (write position after a push, CLOCK_MONOTONIC us), single writer (the stream
 * thread). The decode worker looks up when the samples that closed a field arrived ([perf] arr2buf_us). */
#define BB_PT_N 512u  /* keep >64 ms even at 2016 samples per CP piece */
static volatile u64 g_pt_wr[BB_PT_N], g_pt_us[BB_PT_N];
static volatile u32 g_pt_i;

/* When the stream first reached `pos` (0 if that push is no longer in the table). */
static u64 bb_arrival_us(u64 pos)
{
    const u32 n = __atomic_load_n(&g_pt_i, __ATOMIC_ACQUIRE);
    u64 t = 0ULL;
    for (u32 k = 1u; k <= BB_PT_N - 8u && k <= n; k++) {      /* newest first; stay clear of the slots being rewritten */
        const u32 j = (n - k) & (BB_PT_N - 1u);
        if (g_pt_wr[j] < pos) break;
        t = g_pt_us[j];
    }
    return t;
}

static void bb_ring_samples(const u8 *src, u32 n, int detect_holes, u64 arrival_us)
{
    if (n == 0u) return;
#ifdef N3_HDZERO_IQP
    if (g_hdz_fifo >= 0) { hdz_push((u8 *)src, n); return; }   /* always a read buffer of this program */
#endif
    u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_RELAXED);
    if (g_dump_buf && g_dump_len < g_dump_cap) {
        if (g_dump_len == 0ULL) g_dump_wr0 = wr;
        u64 k = g_dump_cap - g_dump_len;
        if (k > n) k = n;
        for (u64 i = 0u; i < k; i++) g_dump_buf[g_dump_len + i] = src[i];
        g_dump_len += k;
    }
    u32 hpa[4], hpb[4];
    const u32 hnp = detect_holes ? bb_hole_scan(src, n, wr, hpa, hpb) : 0u;
    if (!detect_holes) __atomic_store_n(&g_bb_hole_open, 0ULL, __ATOMIC_RELEASE);   /* set-gapfill 0 mid-hole */
    u32 off = (u32)(wr & (u64)BB_RING_MASK);
    u32 first = BB_RING_SZ - off;
    if (first > n) first = n;
    u8 *d0 = g_bb_ring + off;
    u32 k = 0u;
    if (((u64)d0 & 7u) == 0u && ((u64)src & 7u) == 0u) {
        for (; k + 8u <= first; k += 8u) *(u64 *)(d0 + k) = *(const u64 *)(src + k);
    }
    for (; k < first; k++) d0[k] = src[k];
    if (first < n) {
        u32 rem = n - first;
        const u8 *s1 = src + first;
        u8 *d1 = g_bb_ring;
        k = 0u;
        if (((u64)s1 & 7u) == 0u) {
            for (; k + 8u <= rem; k += 8u) *(u64 *)(d1 + k) = *(const u64 *)(s1 + k);
        }
        for (; k < rem; k++) d1[k] = s1[k];
    }
    for (u32 h = 0u; h < hnp; h++)
        if (hpb[h] > hpa[h]) bb_ring_fill(wr + hpa[h], hpb[h] - hpa[h], (u8)(g_fill_byte & 0xffu));
    u64 nwr = wr + (u64)n;
    __atomic_store_n(&g_bb_wr, nwr, __ATOMIC_RELEASE);
    {
        const u32 pi = g_pt_i;
        g_pt_us[pi & (BB_PT_N - 1u)] = arrival_us ? arrival_us : now_us();
        g_pt_wr[pi & (BB_PT_N - 1u)] = nwr;
        __atomic_store_n(&g_pt_i, pi + 1u, __ATOMIC_RELEASE);
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST); /* store-load: pairs with the fence in bb_wait_for_wr */
    u64 tgt = __atomic_load_n(&g_bb_wake_target, __ATOMIC_RELAXED);
    if (nwr >= tgt) {
        __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
        u32 ws = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&g_bb_wake_seq, ws, __ATOMIC_RELEASE);
        futex_wake(&g_bb_wake_seq, 1u);
    }
}

static void bb_ring_push(const u8 *src, u32 n)
{
    bb_ring_samples(src, n, g_gapfill, 0);
}


static void bb_signal_epoch(int reset_demod)
{
    if (reset_demod) {
        u32 re = __atomic_load_n(&g_bb_reset_epoch, __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&g_bb_reset_epoch, re, __ATOMIC_RELEASE);
    }
    u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE);
    dump_note(wr, 0xffffffffu); /* worker epoch reset marker */
    __atomic_store_n(&g_bb_epoch_start_wr, wr, __ATOMIC_RELEASE);
    u32 ep = __atomic_load_n(&g_bb_epoch, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&g_bb_epoch, ep, __ATOMIC_RELEASE);
    u32 ws = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&g_bb_wake_seq, ws, __ATOMIC_RELEASE);
    futex_wake(&g_bb_wake_seq, 1u);
}

static void bb_pause_worker(void)
{
    __atomic_store_n(&g_bb_pause_req, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_active, 0, __ATOMIC_RELEASE);
    u32 ws = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&g_bb_wake_seq, ws, __ATOMIC_RELEASE);
    futex_wake(&g_bb_wake_seq, 1u);
    for (int i = 0; i < 400; i++) {
        if (__atomic_load_n(&g_bb_paused, __ATOMIC_ACQUIRE) != 0u) break;
        sleep_ms(1);
    }
}

static void bb_resume_worker(void)
{
    __atomic_store_n(&g_bb_pause_req, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_active, 1, __ATOMIC_RELEASE);
    u32 ws = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&g_bb_wake_seq, ws, __ATOMIC_RELEASE);
    futex_wake(&g_bb_wake_seq, 1u);
}

/* N3 (fw 01.00.0900) 6 ms seize fix, owned by the daemon (s2_rf_switch.sh no longer applies it). One aligned
 * L1C2 word skips the DSP decode-request send (findings/sdr/n3-seize-dsp-send.md). It must go in only after
 * a tune has locked: while it is in place the stock search state machine never completes another tune, and
 * writing the stock word back does not revive it, so any retune first needs a radio reset (seize_reload).
 * Opt-in: ODJI_DIR/n3_seize_fix. The live word also identifies N3 0900, which disables AUTO gain steps
 * (CH1 r25 has no effect on N3 and every step costs holes and resyncs). */
/* SEIZE_ADDR / SEIZE_STOCK / SEIZE_PATCH / SEIZE_STUB defined near CP_CTRL_ADDR above. */

/**
 * Applies the seize fix after a locked tune, if the opt-in file exists.
 * @param fd   live Sparrow2 bulk fd
 * @param cur  current NF reported by CMD_TUNE_5G (tres[0])
 * @param nf   NF that was requested
 */
static void dsp_auto_boot_if_wanted(int fd, u32 cur, u32 nf)
{
    if (fd < 0 || cur != nf || __atomic_load_n(&g_dsp_ready, __ATOMIC_ACQUIRE)) return;
    int auto_dsp = __atomic_load_n(&g_dsp_want, __ATOMIC_ACQUIRE) ? 1 : 0;
    if (!auto_dsp) {
        s64 dfd = sys_open(ODJI_DIR "/n3_dsp_auto", O_RDONLY, 0);
        if (dfd >= 0) { sys_close((int)dfd); auto_dsp = 1; }
    }
    if (auto_dsp && dsp_boot_load(fd, 0) == 0) {
        __atomic_store_n(&g_dsp_want, 1u, __ATOMIC_RELEASE);
    }
}

static void seize_apply(int fd, u32 cur, u32 nf)
{
    struct odji_rsp rsp;
    u32 w = 0u, rb = 0u;
    if (fd < 0) return;
    if (g_seize_on || g_seize_stub) { dsp_auto_boot_if_wanted(fd, cur, nf); return; }
    if (s2_cmd(fd, CMD_R32, SEIZE_ADDR, 1u, 0, 0, &rsp, &w, 4u, 1000) != 0 || rsp.len < 4u) return;
    if (w == SEIZE_STOCK || w == SEIZE_PATCH || w == SEIZE_STUB) g_n3_0900 = 1;
    if (w == SEIZE_STUB) {
        if (!g_seize_stub) out_str("[seize] N3 zero-seize stub active (retunes stay instant)\n");
        g_seize_stub = 1;
        dsp_auto_boot_if_wanted(fd, cur, nf);
        return;
    }
    if (w == SEIZE_PATCH) { g_seize_on = 1; dsp_auto_boot_if_wanted(fd, cur, nf); return; }
    if (w != SEIZE_STOCK || cur != nf) return;
    s64 ffd = sys_open(ODJI_DIR "/n3_seize_fix", O_RDONLY, 0);
    if (ffd < 0) { dsp_auto_boot_if_wanted(fd, cur, nf); return; }
    sys_close((int)ffd);
    if (s2_cmd(fd, CMD_W32, SEIZE_ADDR, SEIZE_PATCH, 0, 0, &rsp, &rb, 4u, 2000) == 0 && rb == SEIZE_PATCH) {
        g_seize_on = 1;
        out_str("[seize] N3 DSP decode-request send suppressed (0x73052e1c)\n");
    } else {
        out_str("[seize] write failed, left stock\n");
    }
    dsp_auto_boot_if_wanted(fd, cur, nf);
}

/** N3 CH0 RFIC gain (feeds ANT2/ANT3): r25 << 8 | r2d. The stock tune leaves 0x48/0x47 (rf_nvram gain table
 *  index 20, coarse 2); 0x28/0x27 (coarse 1) gave ~+16 dB signal with the noise floor unchanged and a much
 *  longer range (flights 2026-12-12/13, re/gain/REPORT.md). 0 = leave stock. "set-ch0gain stock|<hex>". */
static u32 g_ch0_gain = 0x1211u;   /* idx 4: +1.5 dB over idx 8 at weak signal; the CH0 AGC backs off when strong */

/** CH0 gain table (rf_nvram band 4, highest gain first): r25 for index i, r2d takes index i + 1.
 *  Whoop-off floor vs gain (2026-12-13): flat ~2.5 counts (digital) down to idx 12 (0x0a), 4.1 at idx 8
 *  (0x0e), 9.4 at idx 4, 23 at idx 0. Signal-to-noise at a fixed whoop: idx 17 (0x28) 32 dB, idx 8 46 dB,
 *  idx 0 38 dB (overload). So idx 8 is the most sensitive; higher gain only overloads.
 *  At 20 MHz the noise of one antenna's samples falls until idx 19 (2026-12-25): 7.7 counts at idx 10,
 *  5.0 at 12, 2.3 at 16, 1.6 at 19, and stays between 1.2 and 1.6 from there on. */
static const u8 N3_CH0_TAB[46] = {
    0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x10, 0x0f, 0x0e, 0x0d, 0x0c, 0x0b, 0x0a, 0x09, 0x08, 0x07, 0x06,
    0x28, 0x27, 0x26, 0x48, 0x47, 0x46, 0x45, 0x44, 0x43, 0x6b, 0x6a, 0x69, 0x68, 0x67, 0x66,
    0x8b, 0x8a, 0x89, 0x88, 0x87, 0x86, 0x85, 0x84, 0x83, 0x82, 0x81, 0x80, 0x80, 0x08 };
#define CH0_AGC_MAX_IDX 31        /* least gain the Analog AGC uses (0x66, coarse 3): FM does not mind an overload */
#define CH0_MAX_IDX     43        /* least gain of the table (0x80, coarse 4), for HDZero's OFDM */
/** CH0 AGC: on (default) it steps r25/r2d down the table when the stream peak nears overload (close range)
 *  and back up to the g_ch0_gain index when the signal is weak. g_ch0_idx = current index, -1 = unknown. */
/** Retries left for the CH0 gain after a tune (CH0 still unprogrammed), and when the last one ran. */
static u32 g_ch0_retry = 0u;
static u64 g_ch0_try_us = 0ULL;
#define CH0_RETRY_N  20u          /* every 3 s: up to a minute per tune */
#define CH0_RETRY_US 3000000ULL
/** Hybrid antenna mode (set-antenna hybrid): DUAL (fade-proof, ~20 dB picture ceiling) while the CH0 AGC is near
 *  the top (weak / medium signal), the AUTO best single antenna (full quality) once the AGC has backed off to
 *  idx >= HYB_SINGLE_IDX for HYB_SINGLE_N epochs; back to DUAL at once when it climbs to idx <= HYB_DUAL_IDX. */
static int g_hyb_dual = 1;
static u32 g_hyb_n = 0u;
static u64 g_hyb_us = 0ULL;   /* last switch to single: stay at least 1.5 s */
#define HYB_SINGLE_IDX 9     /* AGC 10 dB below its top: ~40 dB SNR, a 20 dB fade still leaves a clean picture */
#define HYB_DUAL_IDX   6
#define HYB_SINGLE_N   12u

static int g_tpl_n = -1;               /* stock CH0 gain templates found this setup, -1 = not scanned (n3_tpl_scan) */
static s32 g_ch0_page = -1;            /* CH0 r7c as found at the last gain apply */
static u32 g_ch0_pending = 0u;         /* CH0 gain word for the next stream request, 0 = none */
static int g_ch0_agc = 1;
static int g_ch0_idx = -1, g_ch0_top = -1, g_ch0_max = CH0_AGC_MAX_IDX;
static int g_ch0_steady = 0;           /* 1 = the level is OFDM's, averaged and steady: no second reading needed */
static volatile s32 g_ch0_atten_db = 0;   /* N3 CH0 AGC attenuation (dB relative to ref idx 4) for RSSI */
static u32 g_ch0_hi = 0u, g_ch0_lo = 0u, g_ch0_hold = 0u;
static u32 g_ch0_agc_pk_hi = 620u, g_ch0_agc_pk_lo = 130u;
static void n3_ch0_update_atten(void);

static int n3_ch0_tab_idx(u32 r25)
{
    for (int i = 0; i <= CH0_AGC_MAX_IDX; i++)
        if (N3_CH0_TAB[i] == (r25 & 0xffu)) return i;
    return -1;
}
#define N3_CH0_SPI 0x52008800u
#define N3_CH0_TRG 0x00a42001u

/** One CH0 SPI register write, the sequence the hook's g3_rfic_spi_write uses. */
static int n3_ch0_spi_write(int fd, u32 reg, u32 val)
{
    struct odji_rsp rsp;
    u32 rb = 0u;
    const u32 w[4][2] = { { N3_CH0_SPI + 0x10u, 0x780u }, { N3_CH0_SPI + 0x14u, ((reg & 0x7fu) << 8) | (val & 0xffu) },
                          { N3_CH0_SPI + 0x1cu, N3_CH0_TRG }, { N3_CH0_SPI + 0x50u, 2u } };
    for (int i = 0; i < 4; i++)
        if (s2_cmd(fd, CMD_W32, w[i][0], w[i][1], 0, 0, &rsp, &rb, 4u, 2000) != 0) return -1;
    return 0;
}

/** One CH0 SPI register read; returns the low byte, or -1. */
static s32 n3_ch0_spi_read(int fd, u32 reg)
{
    struct odji_rsp rsp;
    u32 rb = 0u, v = 0u;
    const u32 w[3][2] = { { N3_CH0_SPI + 0x10u, 0x00c00781u }, { N3_CH0_SPI + 0x14u, 0x8000u | ((reg & 0x7fu) << 8) },
                          { N3_CH0_SPI + 0x1cu, N3_CH0_TRG } };
    for (int i = 0; i < 3; i++)
        if (s2_cmd(fd, CMD_W32, w[i][0], w[i][1], 0, 0, &rsp, &rb, 4u, 2000) != 0) return -1;
    int rc = s2_cmd(fd, CMD_R32, N3_CH0_SPI + 0x18u, 1u, 0, 0, &rsp, &v, 4u, 1000);
    s2_cmd(fd, CMD_W32, N3_CH0_SPI + 0x50u, 4u, 0, 0, &rsp, &rb, 4u, 2000);
    s2_cmd(fd, CMD_W32, N3_CH0_SPI + 0x10u, 0x780u, 0, 0, &rsp, &rb, 4u, 2000);
    return (rc == 0 && rsp.len >= 4u) ? (s32)(v & 0xffu) : -1;
}

/** CH0 r7c is its register page. The gain (r21..r2d) is on page 0, but some sessions leave r7c = 0x08 (seen
 *  2026-12-13: page 0 then reads r25/r2d = 0x48/0x47 while page 8 reads all zero, which looked like "CH0 not
 *  programmed"). Selects page 0 and returns the previous page (restore with n3_ch0_page_restore), or -1. */
static s32 n3_ch0_page0(int fd)
{
    const s32 pg = n3_ch0_spi_read(fd, 0x7cu);
    if (pg > 0) n3_ch0_spi_write(fd, 0x7cu, 0u);
    return pg;
}

static void n3_ch0_page_restore(int fd, s32 pg)
{
    if (pg > 0) n3_ch0_spi_write(fd, 0x7cu, (u32)pg);
}

/** The gain of table index i as an inline word: the hook sets it as the next epoch starts, without a USB stall. */
static u32 ch0_word(int i)
{
    return 0x20000000u | (g_ch0_page > 0 ? (u32)g_ch0_page << 16 : 0u) | (u32)N3_CH0_TAB[i] << 8 | N3_CH0_TAB[i + 1];
}

/** Sets CH0 r25/r2d to table index i (page 0, page restored), no readback. */
static void n3_ch0_set_idx(int fd, int i)
{
    const s32 pg = n3_ch0_page0(fd);
    n3_ch0_spi_write(fd, 0x25u, N3_CH0_TAB[i]);
    n3_ch0_spi_write(fd, 0x2du, N3_CH0_TAB[i + 1]);
    n3_ch0_page_restore(fd, pg);
    g_ch0_idx = i;
    n3_ch0_update_atten();
}

/* Learned gain-step size. The CH0 table is not uniform: around idx 4..8 one step is ~5-6 dB, elsewhere ~1.5 dB, so
 * a fixed 2 dB/step model overshoots (peak 600 -> 130) and the AGC then climbs back: a limit cycle heard/seen as
 * gain pumping. g_ch0_db10[j] = dB*10 the peak falls going from idx j to j+1 (gain down). It starts at 2 dB and is
 * refined from the peak before/after each real step. */
#define CH0_DB10_INIT 20
static s16 g_ch0_db10[CH0_MAX_IDX + 2];
static int g_ch0_db10_ready;
static u32 g_ch0_m_pk;                          /* peak before the last step (0 = nothing to learn) */
static int g_ch0_m_from, g_ch0_m_to;
/* Overload memory: the lowest idx (highest gain) that just overloaded. The table has a ~10 dB step (idx 5->6) wider than
 * the pk_lo..pk_hi window, so without this the AGC bounces hot/quiet forever. Never raise gain back to it for 60 s unless
 * the peak collapses (signal really dropped). */
static int g_ch0_hot = -1;
static u64 g_ch0_hot_us;
#define CH0_HOT_HOLD_US 60000000ULL
#define CH0_AGAIN_US     2000000ULL
#define CH0_AGAIN_MAX_US 64000000ULL
static u64 g_ch0_again_us, g_ch0_again_gap_us = CH0_AGAIN_US;
static u32 g_ch0_again_pk, g_ch0_again_n;

static void n3_ch0_db10_init(void)
{
    if (g_ch0_db10_ready) return;
    for (int j = 0; j < CH0_MAX_IDX + 2; j++) g_ch0_db10[j] = CH0_DB10_INIT;
    g_ch0_db10_ready = 1;
}

/** Publish total CH0 attenuation relative to ref idx 4 (0x12/0x11) for compute_rssi_dbm(). */
static void n3_ch0_update_atten(void)
{
    const int idx = g_ch0_idx;
    if (idx < 0) {
        __atomic_store_n(&g_ch0_atten_db, 0, __ATOMIC_RELAXED);
        return;
    }
    n3_ch0_db10_init();
    const int ref = 4;
    s32 db10 = 0;
    if (idx >= ref) {
        for (int j = ref; j < idx && j <= CH0_MAX_IDX; j++) db10 += g_ch0_db10[j];
    } else {
        for (int j = idx; j < ref; j++) db10 -= g_ch0_db10[j];
    }
    __atomic_store_n(&g_ch0_atten_db, (db10 + (db10 >= 0 ? 5 : -5)) / 10, __ATOMIC_RELAXED);
}

/** Learn the real step size from the first settled peak after a step. */
static void n3_ch0_learn(u32 pk)
{
    if (!g_ch0_m_pk) return;
    const u32 prev = g_ch0_m_pk;
    g_ch0_m_pk = 0u;
    const int lo = g_ch0_m_from < g_ch0_m_to ? g_ch0_m_from : g_ch0_m_to;
    const int hi = g_ch0_m_from < g_ch0_m_to ? g_ch0_m_to : g_ch0_m_from;
    const int n = hi - lo;
    if (n <= 0 || hi > CH0_MAX_IDX + 1 || pk < 20u || prev < 20u) return;  /* nothing usable measured */
    const s32 db10 = (approx_20log10(prev) - approx_20log10(pk)) * 10;
    const s32 tot = (g_ch0_m_from < g_ch0_m_to) ? db10 : -db10;               /* dB*10 the step range really moved */
    if (tot < 5 * n || tot > 80 * n) return;                                  /* outlier (fade/clip): ignore */
    s32 old = 0;
    for (int j = lo; j < hi; j++) old += g_ch0_db10[j];
    if (old < 1) old = 1;
    /* keep the learned shape, scale it so the range sums to what was measured (half-way, to smooth noise) */
    for (int j = lo; j < hi; j++) {
        s32 want = (g_ch0_db10[j] * tot) / old;
        if (want < 5) want = 5;
        if (want > 80) want = 80;
        g_ch0_db10[j] = (s16)((g_ch0_db10[j] + want + 1) / 2);
    }
    n3_ch0_update_atten();
}

/** CH0 AGC, once per stream epoch with the epoch's I/Q peak. In flight the peak swings ~40 dB in a fraction of
 *  a second (antenna nulls, reflections), so both directions jump straight to the aim in one move: down at once
 *  above pk_hi (overload), up after 2 epochs below pk_lo (a slow climb left the picture grey for seconds after
 *  a strong moment, flight 2026-12-13). Never above g_ch0_top. One settle epoch after each step. */
static void n3_ch0_agc(u32 pk)
{
    if (!g_ch0_agc || g_ch0_idx < 0 || g_ch0_top < 0 || g_ch0_retry != 0u) return;
    if (g_ch0_pending) return;                  /* step not sent yet */
    if (g_ch0_hold) { g_ch0_hold--; return; }   /* the last step lands one epoch later: skip its stale peaks */
    n3_ch0_db10_init();
    n3_ch0_learn(pk);
    if (g_ch0_again_n && g_ch0_again_n-- && pk >= g_ch0_again_pk * 8u) {   /* for the log: a re-send that helped */
        char b[96], *p = b;
        p = buf_str(p, "[ch0gain] sent again at pk "); p = buf_u64(p, g_ch0_again_pk);
        p = buf_str(p, ", now "); p = buf_u64(p, pk); p = buf_str(p, "\n"); *p = 0;
        out_str(b);
        g_ch0_again_n = 0u;
        g_ch0_again_gap_us = CH0_AGAIN_US;
    }
    /* One 256-sample snapshot per epoch is a noisy level reading (in flight 2026-12-14: 15, 520, 20, 864 at the
     * same gain, so the AGC swung across 15 indices). Decide on agreeing readings only: too hot = the last 2
     * both hot (acting on the smaller), too quiet = none of the last 4 reached pk_lo (acting on their max). */
    {
        static u32 h[4]; static u32 hn;
        static int h_idx = -1;
        if (h_idx != g_ch0_idx) { h_idx = g_ch0_idx; hn = 0u; }
        h[hn & 3u] = pk; hn++;
        const u32 a = pk, b = g_ch0_steady ? pk : (hn >= 2u) ? h[(hn - 2u) & 3u] : 0u;
        u32 mx = 0u;
        for (u32 i = 0; i < 4u && i < hn; i++) if (h[i] > mx) mx = h[i];
        if (a >= g_ch0_agc_pk_hi && b >= g_ch0_agc_pk_hi) pk = a < b ? a : b;
        else if (hn >= (g_ch0_steady ? 2u : 4u) && mx < g_ch0_agc_pk_lo) pk = mx;
        else { g_ch0_lo = 0u; return; }
        g_ch0_lo = 1u;   /* the quiet branch below then acts at once: the 4-reading window already agreed */
    }
    /* HDZero: as far from one limit as from the other, a fade goes either way. */
    const s32 aim_db10 = g_ch0_steady ? 5 * (approx_20log10(g_ch0_agc_pk_hi) + approx_20log10(g_ch0_agc_pk_lo))
                                      : approx_20log10((g_ch0_agc_pk_hi + g_ch0_agc_pk_lo) / 2u) * 10;
    const s32 pk_db10  = approx_20log10(pk ? pk : 1u) * 10;
    /* A clipped level hides how far the signal is above it: go 20 dB further, and teach the step sizes nothing. */
    const int clipped = g_ch0_steady && pk >= 2u * g_ch0_agc_pk_hi;
    int ni = g_ch0_idx;
    if (pk >= g_ch0_agc_pk_hi) {
        /* too hot: lower the gain by whole steps until the learned dB covers the gap to the aim */
        s32 need = pk_db10 - aim_db10 + 200 * clipped, acc = 0;
        int n = 0;
        while (ni + n < g_ch0_max && acc < need) {
            if (n >= 1 && acc + g_ch0_db10[ni + n] / 2 > need) break;   /* the next step would overshoot the aim */
            acc += g_ch0_db10[ni + n]; n++;
        }
        ni += (n < 1) ? 1 : n;
        g_ch0_hot = g_ch0_idx; g_ch0_hot_us = now_us();
        g_ch0_lo = 0u;
    } else if (pk < g_ch0_agc_pk_lo) {
        if (++g_ch0_lo >= 2u) {
            /* too quiet: raise by the steps that land nearest the aim, and never into the overload band */
            s32 need = aim_db10 - pk_db10, acc = 0;
            const s32 hi_db10 = approx_20log10(g_ch0_agc_pk_hi) * 10 - 10;
            int n = 0;
            int floor_idx = g_ch0_top;
            if (g_ch0_hot >= 0) {
                if (pk < g_ch0_agc_pk_lo / 4u || now_us() - g_ch0_hot_us > CH0_HOT_HOLD_US) g_ch0_hot = -1;
                else if (g_ch0_hot + 1 > floor_idx) floor_idx = g_ch0_hot + 1;   /* land one step below the idx that overloaded */
            }
            while (ni - n > floor_idx) {
                const s32 d = g_ch0_db10[ni - n - 1];
                if (acc + d / 2 > need) break;                   /* the next step would overshoot the aim */
                if (pk_db10 + acc + d > hi_db10) break;          /* ... or reach the overload band */
                acc += d; n++;
            }
            ni -= n;                                              /* n = 0: a single step would overshoot, hold */
            g_ch0_lo = 0u;
        }
    } else {
        g_ch0_lo = 0u;
    }
    if (ni > g_ch0_max) ni = g_ch0_max;
    if (ni < g_ch0_top) ni = g_ch0_top;
    if (ni == g_ch0_idx) {
        /* Quiet at the top index: nothing left to raise. That is also the normal state at range and on an empty
         * channel, where the receiver's own noise still reads 17 to 23 (4 to 6 in HDZero, whose limits are lower).
         * A lost gain reads below that: L1C puts its own CH0 gain back from a template the hook has not
         * patched yet, or when a tune locks late, and the chip then keeps it (same bench: r25 0x44 under idx 4,
         * -95 dBm for minutes, -65 once the same word was sent again; on an empty channel the level fell to 4
         * about every 17 s). Only then send it again: inline, no USB command. Each one makes the hook seed the
         * CP's DC and envelope afresh, so the gap doubles (2 s to 64 s) while sending changes nothing; a tune
         * starts it over. */
        const u64 t = now_us();
        if (ni == g_ch0_top && pk < g_ch0_agc_pk_lo / 16u && t - g_ch0_again_us >= g_ch0_again_gap_us) {
            g_ch0_again_us = t;
            if (g_ch0_again_gap_us < CH0_AGAIN_MAX_US) g_ch0_again_gap_us *= 2u;
            g_ch0_again_pk = pk ? pk : 1u;
            g_ch0_again_n = 4u;
            g_ch0_pending = ch0_word(ni);
        }
        return;
    }
    const int from = g_ch0_idx;
    g_ch0_m_pk = clipped ? 0u : pk; g_ch0_m_from = from; g_ch0_m_to = ni;
    g_ch0_pending = ch0_word(ni);
    g_ch0_idx = ni;
    char b[112], *p = b;
    p = buf_str(p, "[ch0agc] idx "); p = buf_u64(p, (u64)from); p = buf_str(p, "->"); p = buf_u64(p, (u64)ni);
    p = buf_str(p, " r25 "); p = buf_hex16(p, N3_CH0_TAB[ni]); p = buf_str(p, " pk "); p = buf_u64(p, pk);
    p = buf_str(p, "\n"); *p = 0;
    out_str(b);
}


/** After each N3 tune: CH0 gain to g_ch0_gain (the tune re-programs it to stock). Only on N3 0900, only
 *  while CH0 reads back programmed (a fresh setup whose first tune did not lock leaves it all zero: then
 *  it is retried from the stream loop, see n3_ch0_gain_retry), and logged. */
static void n3_ch0_gain_apply(int fd)
{
    g_ch0_retry = 0u;
    g_ch0_idx = -1;
    n3_ch0_update_atten();
    g_ch0_m_pk = 0u;
    g_ch0_again_gap_us = CH0_AGAIN_US;
    g_tpl_n = -1;   /* a tune may follow a fresh setup: find the stock gain templates again */
    if (fd < 0 || !g_n3_0900 || g_ch0_gain == 0u) return;
    const s32 pg = n3_ch0_page0(fd);
    g_ch0_page = pg;
    g_ch0_pending = 0u;
    const s32 cur = n3_ch0_spi_read(fd, 0x25u);
    char b[112], *p = b;
    p = buf_str(p, "[ch0gain] ");
    if (pg > 0) { p = buf_str(p, "page "); p = buf_hex16(p, (u32)pg); p = buf_str(p, "->0 "); }
    p = buf_str(p, "r25 ");
    if (cur < 0 || cur == 0) {   /* CH0 not answering (reads 0): do not write blind, try again later */
        n3_ch0_page_restore(fd, pg);
        p = buf_str(p, "unreadable, retrying every 3 s\n"); *p = 0; out_str(b);
        g_ch0_retry = CH0_RETRY_N;
        g_ch0_try_us = now_us();
        return;
    }
    p = buf_hex16(p, (u32)cur);
    if ((u32)cur != (g_ch0_gain >> 8)) {
        n3_ch0_spi_write(fd, 0x25u, g_ch0_gain >> 8);
        n3_ch0_spi_write(fd, 0x2du, g_ch0_gain & 0xffu);
    }
    const s32 a = n3_ch0_spi_read(fd, 0x25u), c = n3_ch0_spi_read(fd, 0x2du);
    n3_ch0_page_restore(fd, pg);
    g_ch0_top = n3_ch0_tab_idx(g_ch0_gain >> 8);
    g_ch0_idx = (a >= 0 && (u32)a == (g_ch0_gain >> 8)) ? g_ch0_top : -1;
    n3_ch0_update_atten();
    /* Hand the same gain to the hook inline (next stream command, no extra USB): the hook keeps the stock
     * L1C CH0 gain templates at this value from then on (n3_tpl_patch in s2_ap_hook.c). */
    if (g_ch0_idx >= 0)
        g_ch0_pending = 0x20000000u | ((u32)(pg > 0 ? pg : 0) << 16) | (g_ch0_gain & 0xffffu);
    g_ch0_hi = g_ch0_lo = 0u;
    p = buf_str(p, " -> r25/r2d ");
    p = buf_hex16(p, (u32)(a < 0 ? 0xffff : a)); p = buf_str(p, "/");
    p = buf_hex16(p, (u32)(c < 0 ? 0xffff : c)); p = buf_str(p, "\n"); *p = 0;
    out_str(b);
}

/** The stock L1C search rewrites CH0 r25/r2d with its own gain (0x26/0x25, ~25 dB less) whenever it reopens a receive
 *  window, long after our tune-time write: the signal then sits 25-30 dB low until the next tune (seen 2026-12-14, the
 *  "signal gets worse and worse"; a plain re-write of the same value brought it straight back). So read r25 back about
 *  every 700 ms and put the AGC's index back when it differs. */
/* Where the stock gain comes from (found 2026-12-14 by dumping L1C DTCM): L1C replays pre-built CH0 SPI sequences
 * from DTCM 0x71266000..0x71273fff, and three of them carry "0780 7c00 2526 2d47 0780 7c00 2001 217d" (page 0,
 * r25=0x26, r2d=0x47; at 0x71266d84, 0x712674cc and 0x71272310 on 0900), with the matching current-gain shadow at
 * 0x71273e20/24. OpenN3Display patches the G3 template layout (0x2515/0x2516), which does not occur on the N3.
 * Rewriting the r25/r2d words of these templates (and the shadow) makes the stock replays write OUR gain.
 * Found by pattern after each tune, originals kept, never written unless the pattern is still there. */
#define N3_TPL_LO 0x71266000u
#define N3_TPL_HI 0x71274000u
#define N3_TPL_MAX 8
#define N3_SHADOW_R25 0x71273e20u
static u32 g_tpl_addr[N3_TPL_MAX];
static u32 g_tpl_val = 0u;        /* r25<<8|r2d last written to the templates, 0 = stock */
static u32 g_tpl_buf[(N3_TPL_HI - N3_TPL_LO) / 4u];

static void n3_tpl_scan(int fd)
{
    struct odji_rsp rsp;
    g_tpl_n = 0; g_tpl_val = 0u;
    for (u32 off = 0u; off < N3_TPL_HI - N3_TPL_LO; off += 2048u)
        if (s2_cmd(fd, CMD_R32, N3_TPL_LO + off, 512u, 0, 0, &rsp, (u8 *)g_tpl_buf + off, 2048u, 2000) != 0 ||
            rsp.len != 2048u) { g_tpl_n = -1; out_str("[ch0tpl] DTCM read failed\n"); return; }
    const u32 nw = (N3_TPL_HI - N3_TPL_LO) / 4u;
    for (u32 i = 2u; i + 6u < nw && g_tpl_n < N3_TPL_MAX; i++) {
        const u32 *w = &g_tpl_buf[i];
        if ((w[0] >> 8) == 0x25u && (w[1] >> 8) == 0x2du && w[-2] == 0x780u && w[-1] == 0x7c00u &&
            w[2] == 0x780u && w[3] == 0x7c00u && w[4] == 0x2001u && w[5] == 0x217du)
            g_tpl_addr[g_tpl_n++] = N3_TPL_LO + 4u * i;
    }
    char b[96], *p = b;
    p = buf_str(p, "[ch0tpl] ");
    p = buf_u64(p, (u64)g_tpl_n);
    p = buf_str(p, " stock CH0 gain templates");
    if (g_tpl_n > 0) {
        const u32 v = g_tpl_buf[(g_tpl_addr[0] - N3_TPL_LO) / 4u];
        p = buf_str(p, " (r25 "); p = buf_hex16(p, v & 0xffu); p = buf_str(p, ")");
    }
    p = buf_str(p, "\n"); *p = 0;
    out_str(b);
}

/** Puts r25/r2d into every stock template (and the shadow) unless already there. */
static void n3_tpl_set(int fd, u32 r25, u32 r2d)
{
    struct odji_rsp rsp;
    u32 rb = 0u;
    const u32 v = ((r25 & 0xffu) << 8) | (r2d & 0xffu);
    if (g_tpl_n <= 0 || v == g_tpl_val) return;
    for (int k = 0; k < g_tpl_n; k++) {
        s2_cmd(fd, CMD_W32, g_tpl_addr[k], 0x2500u | (r25 & 0xffu), 0, 0, &rsp, &rb, 4u, 2000);
        s2_cmd(fd, CMD_W32, g_tpl_addr[k] + 4u, 0x2d00u | (r2d & 0xffu), 0, 0, &rsp, &rb, 4u, 2000);
    }
    s2_cmd(fd, CMD_W32, N3_SHADOW_R25, r25 & 0xffu, 0, 0, &rsp, &rb, 4u, 2000);
    s2_cmd(fd, CMD_W32, N3_SHADOW_R25 + 4u, r2d & 0xffu, 0, 0, &rsp, &rb, 4u, 2000);
    g_tpl_val = v;
}

static u64 g_ch0_guard_us;
static u32 g_ch0_guard_fix;
static int g_ch0_guard_on = 0;   /* host-side template/readback guard (USB, stalls the stream); "set-ch0guard 1" */
static void n3_ch0_gain_guard(int fd)
{
    if (!g_ch0_agc || g_ch0_idx < 0 || g_ch0_top < 0 || g_ch0_retry != 0u || g_ch0_pending) return;
    const u64 t = now_us();
    /* Every USB command here stalls the stream: the 700 ms SPI readback alone caused ~0.6/s "[desync] decoder
     * wanted samples ~740 ms ahead" re-acquires (2026-12-14; 0 with it off). With the stock templates rewritten the
     * revert has no source, so only push template changes (no USB unless the AGC index moved) and keep the SPI
     * readback as a slow fallback for when no template was found. */
    if (!g_ch0_guard_on) return;   /* default off: the hook patches the stock templates (n3_tpl_patch) */
    if (g_tpl_n < 0) n3_tpl_scan(fd);
    if (g_tpl_n > 0) { n3_tpl_set(fd, N3_CH0_TAB[g_ch0_idx], N3_CH0_TAB[g_ch0_idx + 1]); return; }
    if (t - g_ch0_guard_us < 5000000ULL) return;
    g_ch0_guard_us = t;
    const s32 pg = n3_ch0_page0(fd);
    const s32 cur = n3_ch0_spi_read(fd, 0x25u);
    n3_ch0_page_restore(fd, pg);
    if (cur > 0 && (u32)cur != N3_CH0_TAB[g_ch0_idx]) {
        n3_ch0_set_idx(fd, g_ch0_idx);
        g_ch0_hold = 1u;
        g_ch0_guard_fix++;
        char b[96], *p = b;
        p = buf_str(p, "[ch0guard] gain had reverted to r25 "); p = buf_hex16(p, (u32)cur);
        p = buf_str(p, ", rewritten (idx "); p = buf_u64(p, (u64)g_ch0_idx); p = buf_str(p, ", #"); p = buf_u64(p, g_ch0_guard_fix);
        p = buf_str(p, ")\n"); *p = 0;
        out_str(b);
    }
}

/** From the analog stream loop: one quiet CH0 retry every CH0_RETRY_US while one is pending. */
static void n3_ch0_gain_retry(int fd)
{
    if (g_ch0_retry == 0u || fd < 0) return;
    const u64 t = now_us();
    if (t - g_ch0_try_us < CH0_RETRY_US) return;
    g_ch0_try_us = t;
    const u32 left = g_ch0_retry - 1u;
    const s32 pg = n3_ch0_page0(fd);
    const s32 cur = n3_ch0_spi_read(fd, 0x25u);
    n3_ch0_page_restore(fd, pg);
    if (cur > 0) {
        n3_ch0_gain_apply(fd);           /* programmed now: set and log (clears the retry) */
    } else {
        g_ch0_retry = left;
        if (left == 0u) out_str("[ch0gain] CH0 never programmed, stock gain kept until the next tune\n");
    }
}


/**
 * Resets the radio to stock so the next tune works again: closes the link and reverts. The caller (fresh
 * set-mode path or the fd < 0 recovery loop) then runs the setup and tunes.
 * @param fdp  Sparrow2 bulk fd, set to -1
 */
static void seize_reload(int *fdp)
{
    if (!g_seize_on) return;
    out_str("[seize] retune needs a radio reset (stock search is parked)\n");
    if (__atomic_load_n(&g_bb_active, __ATOMIC_RELAXED)) bb_pause_worker();
    if (*fdp >= 0) {
        close_sparrow2_bulk10(*fdp);
        *fdp = -1;
    }
    run_rf_switch("revert");
    g_rf_hooked = 0;
    g_seize_on = 0; g_seize_stub = 0;
}

/* The gain word of the next stream request: a manual step, else the AGC's. It is spent when a request took it along,
 * as queueing one can be refused. The level of the epoch it starts settles first (g_ch0_hold). */
static u32 gain_word(void) { return g_gain_pending >= 0 ? 0x40000000u | (u32)g_gain_pending : g_ch0_pending; }
static void gain_sent(u32 word)
{
    if (word & 0x40000000u) g_gain_pending = -1;
    else if (word) { g_ch0_pending = 0u; g_ch0_hold = 1u; }
}

/* Stream exact `total` bytes directly from USB 3.0 Bulk IN into g_bb_ring as EVERY 2048 B
 * (133 us!) async URB completes! Remembers 2048 B CherryUSB framing after first transfer so
 * subsequent epochs skip the sync probe and launch all 16 async URBs immediately! */
static void spec_submit(int fd, const struct odji_req *next)
{
    if (!next || g_spec_disabled || g_spec_pending || g_spec_urb_live) return;
    g_spec_req = *next;
    g_spec_req.a2 = gain_word();
    g_spec_sent_ok = 0;
    mset(&g_spec_urb, 0, sizeof(g_spec_urb));
    g_spec_urb.type          = USBDEVFS_URB_TYPE_BULK;
    g_spec_urb.endpoint      = EP_OUT;
    g_spec_urb.buffer        = &g_spec_req;
    g_spec_urb.buffer_length = (s32)sizeof(g_spec_req);
    if (sys_ioctl(fd, USBDEVFS_SUBMITURB, &g_spec_urb) < 0) return;
    g_spec_pending  = 1;
    g_spec_urb_live = 1;
    gain_sent(g_spec_req.a2);
}

/* Finish the OUT URB: cancel it if the M7 has not taken it yet (no-op once it completed),
 * then reap it. Only called with no IN URB in flight, so the reap returns it. */
static void spec_reap_out(int fd)
{
    if (!g_spec_urb_live) return;
    sys_ioctl(fd, USBDEVFS_DISCARDURB, &g_spec_urb);
    while (g_spec_urb_live) {
        struct usbdevfs_urb *u = NULL;
        if (sys_ioctl(fd, USBDEVFS_REAPURB, &u) < 0) { g_spec_urb_live = 0; break; }
        spec_urb_reaped(u);
    }
}

/* Header of an epoch whose request was queued early. Resend only if the request provably
 * never left the host (OUT URB cancelled before completing); if the M7 has it, it is just
 * slow, and a second copy would put the protocol one reply out of step. */
static int spec_read_hdr(int fd, struct odji_rsp *rsp, u32 tmo)
{
    int rc = bulk_read_exact(fd, (u8 *)rsp, sizeof(*rsp), SPEC_HDR_TMO_MS);
    spec_reap_out(fd);
    if (rc == 0) return 0;
    if (g_spec_sent_ok) return bulk_read_exact(fd, (u8 *)rsp, sizeof(*rsp), tmo);
    g_spec_disabled = 1;
    err_str("s2_sdr_daemon: queued epoch request never reached the M7 -> pipelining off\n");
    if (bulk_xfer(fd, EP_OUT, &g_spec_req, sizeof(g_spec_req), 2000) != (s64)sizeof(g_spec_req)) return -1;
    return bulk_read_exact(fd, (u8 *)rsp, sizeof(*rsp), tmo);
}

/* `next` (may be NULL): request to pipeline behind this epoch. */
/* Why the last stream read failed (logged with "stream USB error"): site and rc/status. */
static u32 g_stream_err_site;
static s64 g_stream_err_rc;
static u32 g_stream_err_got, g_stream_err_total;
#define STREAM_FAIL(site, rc) (g_stream_err_site = (site), g_stream_err_rc = (s64)(rc))

static int bulk_read_stream_to_ring(int fd, u32 total, u32 timeout_ms, const struct odji_req *next)
{
    g_stream_err_total = total;
    u32 got = 0u;
    if (total >= 32768u && (total & 2047u) == 0u) {
        if (!g_usb_2k_framing) {
            s64 n0 = bulk_xfer(fd, EP_IN, g_async_buf[0], 65536u, timeout_ms);
            if (n0 < 0) { STREAM_FAIL(10u, n0); return -1; }
            if (n0 > 0) {
                u32 take = ((u32)n0 > total) ? total : (u32)n0;
                bb_ring_push(g_async_buf[0], take);
                got = take;
            }
            if (got >= total) return 0;
            if (n0 == 2048) g_usb_2k_framing = 1;
        }
        if (g_usb_2k_framing) {
            u32 rem_pkts = (total - got) >> 11;
            u32 pkts_sub = 0u, queued = 0u;
            int ok = 1;
            for (u32 i = 0u; i < ASYNC_URB_N && pkts_sub < rem_pkts; i++) {
                mset(&g_async_urbs[i], 0, sizeof(g_async_urbs[i]));
                g_async_urbs[i].type          = USBDEVFS_URB_TYPE_BULK;
                g_async_urbs[i].endpoint      = EP_IN;
                g_async_urbs[i].buffer        = g_async_buf[i];
                g_async_urbs[i].buffer_length = (s32)ASYNC_URB_LEN;
                s64 sr = sys_ioctl(fd, USBDEVFS_SUBMITURB, &g_async_urbs[i]);
                if (sr < 0) { STREAM_FAIL(11u, sr); ok = 0; break; }
                pkts_sub++;
                queued++;
            }
            if (ok && pkts_sub >= rem_pkts) spec_submit(fd, next);
            int stop_sub = !ok;
            while (queued > 0u) {
                struct usbdevfs_urb *reaped = NULL;
                s64 rr = sys_ioctl(fd, USBDEVFS_REAPURBNDELAY, &reaped);
                if (rr == -11) {
                    struct pollfd pfd = { fd, POLLOUT, 0 };
                    struct timespec ts = { (s64)(timeout_ms / 1000u), (s64)((timeout_ms % 1000u) * 1000000u) };
                    s64 pr = sc6(SYS_ppoll, (u64)&pfd, 1u, (u64)&ts, 0u, 8u, 0u);
                    if (pr == -4) continue;
                    if (pr <= 0 || (pfd.revents & (POLLERR | POLLHUP))) {
                        STREAM_FAIL(pr <= 0 ? 12u : 13u, pr <= 0 ? pr : (s64)pfd.revents);
                        ok = 0;
                        break;
                    }
                    continue;
                }
                if (rr < 0 || !reaped) { STREAM_FAIL(14u, rr); ok = 0; break; }
                if (spec_urb_reaped(reaped)) continue;
                queued--;
                if (reaped->status < 0) { STREAM_FAIL(15u, reaped->status); ok = 0; break; }
                u32 alen = (u32)reaped->actual_length;
                if (alen > total - got) alen = total - got;
                if (alen > 0u) {
                    bb_ring_push((const u8 *)reaped->buffer, alen);
                    got += alen;
                }
                if (alen != 2048u) {
                    stop_sub = 1;
                    if (alen > 2048u) g_usb_2k_framing = 0;
                }
                if (!stop_sub && pkts_sub < rem_pkts) {
                    reaped->status        = 0;
                    reaped->actual_length = 0;
                    reaped->buffer_length = (s32)ASYNC_URB_LEN;
                    if (sys_ioctl(fd, USBDEVFS_SUBMITURB, reaped) < 0) stop_sub = 1;
                    else { pkts_sub++; queued++; }
                    if (pkts_sub >= rem_pkts) spec_submit(fd, next);
                }
            }
            if (queued > 0u) {
                for (u32 i = 0u; i < ASYNC_URB_N; i++) sys_ioctl(fd, USBDEVFS_DISCARDURB, &g_async_urbs[i]);
                while (queued > 0u) {
                    struct usbdevfs_urb *reaped = NULL;
                    if (sys_ioctl(fd, USBDEVFS_REAPURB, &reaped) < 0) break;
                    if (spec_urb_reaped(reaped)) continue;
                    queued--;
                }
            }
            g_stream_err_got = got;
            if (!ok) return -1;
            if (got == total) return 0;
        }
    }
    /* Fallback for non-2048 B USB framing (e.g. N3): 1.07 ms live streaming reads, 16 KiB of FM */
#ifdef N3_HDZERO_IQP
    static u8 s_fb_chunk[32768u] __attribute__((aligned(64)));
    const u32 chunk_max = next && next->cmd == CMD_HDZ_IQP ? 32768u : 16384u;
#else
    static u8 s_fb_chunk[16384u] __attribute__((aligned(64)));
    const u32 chunk_max = 16384u;
#endif
    /* The radio goes on by itself for 14 to 28 ms inside an epoch, but at its end it waits for the next request with only
     * its ring to bridge the time: 4.65 ms at 20 MHz, 2.1 in HDZero. A request sent after the last byte came later than
     * that whenever this program was kept waiting, and the samples were lost without a mark (docs/safety.md, 2026-12-25).
     * So queue it as the epoch starts. */
    spec_submit(fd, next);
    u32 zlp_n = 0u;
    while (got < total) {
        u32 rem = total - got;
        u32 chunk = rem > chunk_max ? chunk_max : rem;
        s64 n = bulk_xfer(fd, EP_IN, s_fb_chunk, chunk, timeout_ms);
        if (n < 0) { STREAM_FAIL(16u, n); g_stream_err_got = got; return -1; }
        if (n == 0) { if (++zlp_n > 16u) { STREAM_FAIL(16u, 0); g_stream_err_got = got; return -1; } continue; }
        zlp_n = 0u;
        bb_ring_push(s_fb_chunk, (u32)n);
        got += (u32)n;
    }
    return 0;
}

/* What an epoch's header says: the level, the radio's lag and overruns. A gain step came with the epoch's request, so
 * from here on the level is the new gain's. */
static void bb_epoch_status(u32 status)
{
    n3_ch0_update_atten();
    __atomic_store_n(&g_bb_pk_iq,    status >> 16,          __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_tx_diag,  (status >> 6) & 0x3ffu, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_overruns, status & 0x3fu,         __ATOMIC_RELAXED);
    g_bb_late_ep += ((status >> 6) & 63u) >= (g_slot2 > 0 ? 18u : 37u);   /* the ring in 0.25 ms */
    dump_note(__atomic_load_n(&g_bb_wr, __ATOMIC_RELAXED), status);
}

static int s2_cmd_stream_to_ring(int fd, u32 cmd, u32 a0, u32 a1, u32 a3, struct odji_rsp *rsp, u32 tmo)
{
    struct odji_req req = { ODJI_MAGIC, cmd, a0, a1, 0u, a3 };
    g_stream_err_site = 0u;
    if (g_spec_pending && !req_eq(&g_spec_req, &req) && spec_consume(fd, tmo) != 0) {
        if (!g_stream_err_site) STREAM_FAIL(1u, 0);
        return -1;
    }
    if (g_spec_pending) {
        g_spec_pending = 0; /* this request is already queued at the M7 */
        if (spec_read_hdr(fd, rsp, tmo) != 0) { STREAM_FAIL(2u, 0); return -1; }
    } else {
        req.a2 = gain_word();
        s64 wr = bulk_xfer(fd, EP_OUT, &req, sizeof(req), 2000);
        if (wr != (s64)sizeof(req)) { STREAM_FAIL(3u, wr); return -1; }
        gain_sent(req.a2);
        if (bulk_read_exact(fd, (u8 *)rsp, sizeof(*rsp), tmo) != 0) { STREAM_FAIL(4u, 0); return -1; }
    }
    if (rsp->magic != ODJI_MAGIC || rsp->cmd != cmd || rsp->len == 0u) {
        STREAM_FAIL(5u, (s64)rsp->status);
        return -1;
    }
#ifdef N3_HDZERO_IQP
    if (cmd == CMD_HDZ_IQP) {
        if (g_hdz_fifo < 0 || rsp->len != HDZ_WIRE_TOTAL) return -1;
        for (u32 i = 0u; i < 4u; i++) g_hdz_why[i] += (rsp->status >> (4u * i)) & 15u;
        g_hdz_slept += (rsp->status >> 16) & 255u;
        g_hdz_fast = rsp->status >> 31;
        // A search tunes on after every epoch, and no queued one may be in its way.
        return bulk_read_stream_to_ring(fd, rsp->len, tmo, g_hdz_drop || g_hdz_probe ? NULL : &req);
    }
#endif
    bb_epoch_status(rsp->status);
    if (g_n3_0900) {
        /* The gain follows the level this epoch started with, so that a step goes out with the request queued
         * below. DUAL on the AP alone (no flag 64) reports 2.4x the single-antenna level at the same RMS
         * (2026-12-13), and an antenna change a few misleading ones. */
        static u32 s_agc_asel = 0xffu;
        const u32 pk = rsp->status >> 16;
        if (a1 != s_agc_asel) { s_agc_asel = a1; g_ch0_hold = 3u; g_ch0_lo = 0u; }
        n3_ch0_agc(a1 == 4u && !(a3 & 64u) ? pk * 5u / 12u : pk);
    }
    return bulk_read_stream_to_ring(fd, rsp->len, tmo, &req);
}

/* Read the queued epoch into the ring without queueing another (the next request differs). */
static int spec_consume(int fd, u32 tmo)
{
    struct odji_rsp rsp;
    g_spec_pending = 0;
    if (spec_read_hdr(fd, &rsp, tmo) != 0) return -1;
    if (rsp.magic != ODJI_MAGIC || rsp.cmd != g_spec_req.cmd || rsp.len == 0u) return -1;
    bb_epoch_status(rsp.status);
    return bulk_read_stream_to_ring(fd, rsp.len, tmo, NULL);
}

/* Read and drop the queued epoch (handle closing after a failure: its samples predate the reset). */
static void spec_discard(int fd)
{
    struct odji_rsp rsp;
    g_spec_pending = 0;
    if (spec_read_hdr(fd, &rsp, 300) != 0 || rsp.magic != ODJI_MAGIC || rsp.len == 0u) return;
    for (u32 left = rsp.len; left > 0u;) { /* stops at 300 ms idle */
        s64 n = bulk_xfer(fd, EP_IN, g_async_buf[0], 65536u, 300u);
        if (n <= 0) break;
        left = ((u64)n >= left) ? 0u : left - (u32)n;
    }
}

static void par_helper_loop(int id)
{
    /* SCHED_FIFO 2 under a CPU budget (rt_budget_tick); plain CFS made the render 15x slower. */
    struct rt_budget rb;
    rt_budget_init(&rb, 2);
    u32 seen = 0u;
    for (;;) {
        rt_budget_tick(&rb);
        u32 g = __atomic_load_n(&g_par_kick[id], __ATOMIC_ACQUIRE);
        if (g == seen) {
            /* stay hot ~100 us: the next parfor of the strip follows within that, so no futex sleep/wake per dispatch.
             * Not while SCHED_FIFO: an RT spin is never preempted by CFS, so two helpers spinning through every
             * decode held ~1 CPU from DJI's services; over ~15 min of CP DUAL page faults took 230 ms, dji_sys died
             * (SIGPIPE) and init killed its group with this daemon (t41 soak, 2026-12-15). An RT wake is fast anyway. */
            if (!rb.rt) {
                u64 f, t0, t;
                __asm__ volatile("mrs %0, cntfrq_el0\n\tmrs %1, cntvct_el0" : "=r"(f), "=r"(t0));
                do {
                    __asm__ volatile("yield\n\tmrs %0, cntvct_el0" : "=r"(t) :: "memory");
                    g = __atomic_load_n(&g_par_kick[id], __ATOMIC_ACQUIRE);
                } while (g == seen && __atomic_load_n(&g_par_hot, __ATOMIC_RELAXED) && t - t0 < f / 10000u);
            }
            if (g == seen) {
                futex_wait(&g_par_kick[id], seen);
                continue;
            }
        }
        seen = g;
        int total = g_par_rows;
        u32 nhelp = g_par_active;
        cvbs_slice_fn fn = g_par_fn;
        void *ctx = g_par_ctx;
        int y0, y1;
        if (nhelp <= 1u) {
            y0 = total / 2;
            y1 = total;
        } else {
            y0 = (id == 0) ? (total / 3) : ((total * 2) / 3);
            y1 = (id == 0) ? ((total * 2) / 3) : total;
        }
        if (fn && y1 > y0) fn(y0, y1, id + 1, ctx);
        __atomic_store_n(&g_par_done[id], seen, __ATOMIC_RELEASE);
        __asm__ volatile("dmb ish" ::: "memory");
        if (__atomic_load_n(&g_par_waiter, __ATOMIC_ACQUIRE) != 0u) {
            futex_wake(&g_par_done[id], 1u);
        }
    }
}

static void par_helper_0(void) { par_helper_loop(0); }
static void par_helper_1(void) { par_helper_loop(1); }

static u32 g_par_calls, g_par_disp;                 /* telemetry: parfor calls, of them run on helpers */

static void parfor_dispatch(int total_rows, cvbs_slice_fn fn, void *ctx)
{
    g_par_calls++;
    if (!g_par_ok || total_rows < 24) {
        fn(0, total_rows, 0, ctx);
        return;
    }
    u32 nhelp = (total_rows >= 45) ? 2u : 1u;
    g_par_disp++;
    g_par_rows   = total_rows;
    g_par_active = nhelp;
    g_par_fn     = fn;
    g_par_ctx    = ctx;
    __atomic_store_n(&g_par_waiter, 0u, __ATOMIC_RELAXED);
    u32 want[2] = { 0u, 0u };
    for (u32 i = 0u; i < nhelp; i++) {
        want[i] = __atomic_load_n(&g_par_kick[i], __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&g_par_kick[i], want[i], __ATOMIC_RELEASE);
        futex_wake(&g_par_kick[i], 1u);
    }
    fn(0, (nhelp <= 1u) ? (total_rows / 2) : (total_rows / 3), 0, ctx);
    for (u32 i = 0u; i < nhelp; i++) {
        u32 spin = 0u;
        while (__atomic_load_n(&g_par_done[i], __ATOMIC_ACQUIRE) != want[i]) {
            if (++spin < 200u) {
                __asm__ volatile("yield" ::: "memory");
            } else {
                __atomic_store_n(&g_par_waiter, 1u, __ATOMIC_RELEASE);
                __asm__ volatile("dmb ish" ::: "memory");
                u32 cur = __atomic_load_n(&g_par_done[i], __ATOMIC_ACQUIRE);
                if (cur != want[i]) futex_wait(&g_par_done[i], cur);
                __atomic_store_n(&g_par_waiter, 0u, __ATOMIC_RELAXED);
                spin = 0u;
            }
        }
    }
}

/* Wait with < 133 us precision until g_bb_wr >= target: 1; pause / new epoch: 0; deadline_us passed
 * (0 = none): 2 */
static int bb_wait_for_wr(u64 target, u32 expected_epoch, u64 deadline_us)
{
    for (;;) {
        if (__atomic_load_n(&g_bb_pause_req, __ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&g_bb_active, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&g_bb_epoch, __ATOMIC_ACQUIRE) != expected_epoch) {
            __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
            return 0;
        }
        u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE);
        if (wr >= target) {
            __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
            return 1;
        }
        u32 seq = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_bb_wake_target, target, __ATOMIC_RELEASE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        /* Re-check after arming wake_target to eliminate lost-wakeup race */
        if (__atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE) >= target) {
            __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
            return 1;
        }
        if (__atomic_load_n(&g_bb_pause_req, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&g_bb_epoch, __ATOMIC_ACQUIRE) != expected_epoch) {
            __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
            return 0;
        }
        if (deadline_us) {
            u64 t = now_us();
            if (t >= deadline_us) {
                __atomic_store_n(&g_bb_wake_target, ~0ULL, __ATOMIC_RELAXED);
                return 2;
            }
            futex_wait_us(&g_bb_wake_seq, seq, deadline_us - t);
        } else {
            futex_wait(&g_bb_wake_seq, seq);
        }
    }
}

/* Half-precision vector arithmetic (HWCAP_ASIMDHP in AT_HWCAP): the G3's Cortex-A55 has it, an A53 does not.
 * Read once from /proc/self/auxv (no libc). */
static int cpu_has_fp16(void)
{
    static int cached = -1;
    if (cached >= 0) return cached;
    cached = 0;
    s64 fd = sys_open("/proc/self/auxv", 0, 0);
    if (fd < 0) return 0;
    u64 av[64];
    s64 n = sys_read((int)fd, av, sizeof av);
    sys_close((int)fd);
    for (s64 i = 0; i + 1 < n / 8; i += 2)
        if (av[i] == 16u) { cached = (av[i + 1] & (1u << 10)) ? 1 : 0; break; }   /* AT_HWCAP, HWCAP_ASIMDHP */
    return cached;
}

static void demod_ensure_config(u32 vmode, int reset_demod, u32 ant_sel)
{
    u32 cp_on   = __atomic_load_n(&g_bb_cp, __ATOMIC_ACQUIRE) | __atomic_load_n(&g_bb_dsp, __ATOMIC_ACQUIRE);
    u32 want_fs = (vmode == 1u) ? 7680000u : (cp_on ? 15360000u : 10240000u);
    int deint   = __atomic_load_n(&g_deinterlace, __ATOMIC_RELAXED);
    cvbs_cfg_t c;
    c.fs         = want_fs;
    c.std        = (g_std_override == 1) ? CVBS_NTSC : (g_std_override == 2) ? CVBS_PAL : CVBS_AUTO;
    c.mode       = (vmode == 1u) ? CVBS_MODE_MONO : CVBS_MODE_COLOR;
    c.deint      = deint < 0 ? 0 : deint > 3 ? 3 : deint;
    c.invert     = g_invert_fm;
    c.ntsc_vsign = g_ntsc_vflip ? 1 : -1;
    c.parfor     = g_par_ok ? parfor_dispatch : NULL;
    c.no_tnr     = !__atomic_load_n(&g_temporal, __ATOMIC_RELAXED);
    c.no_nzhide  = !__atomic_load_n(&g_nzhide, __ATOMIC_RELAXED);
    c.sat_pct    = g_sat_pct;
    c.sharp_pct  = g_sharp_pct;
    c.fp16       = g_fp16_on && cpu_has_fp16();
    c.click_med  = __atomic_load_n(&g_click_med, __ATOMIC_RELAXED);
    c.cm_t3      = __atomic_load_n(&g_cm_t3, __ATOMIC_RELAXED);
    c.cm_t5      = __atomic_load_n(&g_cm_t5, __ATOMIC_RELAXED);
    if (__atomic_load_n(&g_bb_wide, __ATOMIC_ACQUIRE)) {
        /* 10 MHz cuts into the colour burst, so the decoder shows colours 1.2 times too strong there: same look.
         * 20 MHz has ten times the clicks at the same signal, and a median of 3 never pays (offline). */
        c.sat_pct = c.sat_pct * 6 / 5;
        c.cm_t3 *= 10;
        c.cm_t5 *= 3;
    }
    static int rescue;
    int fresh = reset_demod || !g_cv_inited || g_cv_fs != want_fs;
    if (fresh) rescue = 0;
    int preset = __atomic_load_n(&g_picture_preset, __ATOMIC_RELAXED);
    n3_picture(&c, preset, fresh || (preset != N3_AUTO && preset != N3_RESCUE) ? 0 : cvbs_stats(g_cv)->click_rate, &rescue);
    __atomic_store_n(&g_calm, !c.no_tnr, __ATOMIC_RELAXED);
    if (fresh) {
        cvbs_init(g_cv, &c);
        g_cv_inited = 1;
        g_cv_fs = want_fs;
        g_nolock_streak = 0u;
        g_poor_streak = 0u;
        if (reset_demod) {
            g_locked_ntsc = 0;
            g_pol_locked = 0;
            g_last_good_us = 0ULL;
            for (u32 i = 0u; i < 4u; i++) g_ant_scores[i] = -1000;
            g_ant_probe_idx = 0u;
            g_ant_probe_rem = (ant_sel == 0u) ? 1u : 0u; /* single 4 ms 4-antenna fast diversity probe! */
        }
    } else {
        cvbs_config(g_cv, &c);
    }
    /* Apply forced standard immediately so epochs/static match before the first clean lock. */
    if (g_std_override == 1)      g_locked_ntsc = 1;
    else if (g_std_override == 2) g_locked_ntsc = 0;
}

#define LINK_DBM (-88)   /* a signal: 8 dB above the noise at 20 MHz, 11 dB at 10 MHz */
static s32 compute_rssi_dbm(u32 pk_iq)
{
#ifdef N3_FOUR
    if (__atomic_load_n(&g_four_live, __ATOMIC_ACQUIRE)) {
        /* Upstream scan.c estimate with a 2047 full-scale peak (66 dB).
         * It is a composite estimate, not a calibrated per-antenna level. */
        s32 db = approx_20log10(pk_iq + 1u) - 96 - __atomic_load_n(&g_four_gain, __ATOMIC_RELAXED);
        return db < -115 ? -115 : db > -20 ? -20 : db;
    }
#endif
    s32 gain_atten_db = (g_rf_gain_idx >= 13) ? -5 : ((12 - g_rf_gain_idx) * 2);
    /* 17: with the front amplifier on, the noise of a 10 MHz channel would read -82 instead of about -99 dBm. */
    if (g_n3_0900) gain_atten_db += __atomic_load_n(&g_ch0_atten_db, __ATOMIC_RELAXED) - 17;
    s32 dbm = -112 + approx_20log10(pk_iq * 6u + 1u) - 10 + gain_atten_db;
    if (dbm < -115) dbm = -115;
    if (dbm > -20)  dbm = -20;
    return dbm;
}

/* The decoder's view of the ring: closed holes still in reach, plus one still open at the head. wr is read
 * first: the stream thread records a hole before it publishes the bytes after it, so every hole below wr is
 * seen (a close between the hole loads only shows it twice). */
static cvbs_span_t g_cv_holes[BB_HOLES + 1u];
static void bb_view(cvbs_view_t *v)
{
    const u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE);
    const u64 op = __atomic_load_n(&g_bb_hole_open, __ATOMIC_ACQUIRE);
    const u32 hn = __atomic_load_n(&g_bb_hole_n, __ATOMIC_ACQUIRE);
    u64 fl = __atomic_load_n(&g_bb_epoch_start_wr, __ATOMIC_ACQUIRE);
    const u64 keep = (u64)(BB_RING_SZ - 65536u);       /* margin against the writer lapping a read */
    if (wr > keep && wr - keep > fl) fl = wr - keep;
    int n = 0;
    for (u32 k = 0u; k < BB_HOLES && k < hn; k++) {
        const u32 h = (hn - 1u - k) % BB_HOLES;
        if (g_bb_holes[h].e <= fl) break;               /* older holes lie further back */
        g_cv_holes[n].s = g_bb_holes[h].s;
        g_cv_holes[n].e = g_bb_holes[h].e;
        n++;
    }
    if (op) { g_cv_holes[n].s = op - 1ULL; g_cv_holes[n].e = wr; n++; }
    v->buf = g_bb_ring;
    v->mask = BB_RING_SZ - 1u;
    v->wr = wr;
    v->floor = fl;
    v->holes = g_cv_holes;
    v->n_holes = n;
}

/* A field still open when its next strip is this late (past the time its last sample was due) closes now, its
 * missing rows concealed: a radio seize stalls the stream for 6 ms, and waiting would show it a field later. */
#define FIELD_LATE_US 2500ULL
/** Static frame interval while the stream is stopped or the link is down (~25 FPS). */
#define NOLINK_FRAME_US 40000ULL
/** No new samples for this long between fields: the stream stalled, show static meanwhile. */
#define STALL_US 150000ULL

/* Decode worker: strips as the stream arrives (cvbs_need / cvbs_step), staged rows to SHM3 as they finish,
 * each field presented when it closes. No lock: static after 120 ms (the last field holds until then). */
static void demod_worker_main(void)
{
    u32 seen_epoch = 0xffffffffu, seen_reset_epoch = 0u, last_vmode = 0xffffffffu;
    int field_rows = 0;           /* rows of the open field already finished */
    int field_poor = 0;           /* its strips that coasted on the grid or slipped */
    u32 conc_seen = 0u;
    u64 epoch_us = 0ULL, snow_us = 0ULL;
    u32 snow_n = 0u;
    int stall_logged = 0;
    /* [perf], over 128 fields */
    u32 p_fields = 0u, p_steps = 0u, p_late = 0u, p_conc = 0u, p_err[8] = { 0u };
    u64 p_dec_us = 0ULL, p_ren_us = 0ULL, p_arr_us = 0ULL;
    u32 p_arr_n = 0u;
    u64 p_q_us = 0ULL;   /* stream ahead of the decoder when it starts the closing step */
    u64 step_need = 0ULL;

    /* SCHED_FIFO 2 below the USB3 reaper (3), under a CPU budget: see rt_budget_tick */
    struct rt_budget rb;
    rt_budget_init(&rb, 2);

    for (;;) {
        rt_budget_tick(&rb);
        if (__atomic_load_n(&g_bb_pause_req, __ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&g_bb_active, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_bb_paused, 1u, __ATOMIC_RELEASE);
            g_stage_open = 0;
            field_rows = 0;
            u32 wseq = __atomic_load_n(&g_bb_wake_seq, __ATOMIC_ACQUIRE);
            if (__atomic_load_n(&g_bb_pause_req, __ATOMIC_ACQUIRE) ||
                !__atomic_load_n(&g_bb_active, __ATOMIC_ACQUIRE)) {
                if (__atomic_load_n(&g_bb_nolink, __ATOMIC_ACQUIRE)) {
                    /* radio link down: ~25 FPS static from the stale ring (offset moves with seq) */
                    futex_wait_us(&g_bb_wake_seq, wseq, NOLINK_FRAME_US);
                    if (__atomic_load_n(&g_bb_nolink, __ATOMIC_ACQUIRE) &&
                        __atomic_load_n(&g_bb_pause_req, __ATOMIC_ACQUIRE)) {
                        const u64 tn = now_us();
                        if (tn - snow_us >= NOLINK_FRAME_US) {
                            snow_us = tn;
                            g_pipe_dbm = -110;
                            g_pipe_hsync = 0u;
                            u32 fnum = ++g_pipe_frames;
                            render_live_video_band(__atomic_load_n(&g_bb_freq, __ATOMIC_RELAXED),
                                                   BAND_NAMES[__atomic_load_n(&g_bb_band, __ATOMIC_RELAXED) % 11u],
                                                   __atomic_load_n(&g_bb_ch, __ATOMIC_RELAXED), -110,
                                                   __atomic_load_n(&g_bb_ant, __ATOMIC_RELAXED), 0u,
                                                   ++g_shm_seq_counter, 0, (const s8 *)g_bb_ring, BB_RING_SZ);
                            if ((++snow_n & 15u) == 1u)
                                write_analog_status(0, -110, fnum, (u32)((tn - g_pipe_t_start) / 1000000ULL));
                        }
                    }
                } else {
                    futex_wait(&g_bb_wake_seq, wseq);
                }
            }
            continue;
        }
        __atomic_store_n(&g_bb_paused, 0u, __ATOMIC_RELEASE);

        u32 cur_epoch = __atomic_load_n(&g_bb_epoch, __ATOMIC_ACQUIRE);
        u32 cur_vmode = __atomic_load_n(&g_bb_vmode, __ATOMIC_ACQUIRE);
        u32 cur_ant   = __atomic_load_n(&g_bb_ant,   __ATOMIC_RELAXED);
        u32 cur_chain = __atomic_load_n(&g_bb_chain, __ATOMIC_RELAXED);
        u32 cur_freq  = __atomic_load_n(&g_bb_freq,  __ATOMIC_RELAXED);
        u32 cur_band  = __atomic_load_n(&g_bb_band,  __ATOMIC_RELAXED);
        u32 cur_ch    = __atomic_load_n(&g_bb_ch,    __ATOMIC_RELAXED);
        u32 cur_pk    = __atomic_load_n(&g_bb_pk_iq, __ATOMIC_RELAXED);
        u32 cur_reset_ep = __atomic_load_n(&g_bb_reset_epoch, __ATOMIC_ACQUIRE);
        int do_reset     = (cur_reset_ep != seen_reset_epoch) ? 1 : 0;
        if (do_reset) seen_reset_epoch = cur_reset_ep;
        (void)cur_chain;

        if (cur_epoch != seen_epoch || cur_vmode != last_vmode || do_reset) {
            if (do_reset) {
                /* Never attribute fields from the old backend to the new one. */
                p_fields = p_steps = p_late = p_conc = p_arr_n = 0u;
                for (int i = 0; i < 8; i++) p_err[i] = 0u;
                p_dec_us = p_ren_us = p_arr_us = p_q_us = 0ULL;
                __atomic_store_n(&g_st_valid, 0u, __ATOMIC_RELEASE);
            }
            /* new stream epoch (retune, antenna, mode): positions before it are another signal */
            seen_epoch = cur_epoch;
            last_vmode = cur_vmode;
            g_stage_open = 0;
            field_rows = 0;
            field_poor = 0;
            epoch_us = now_us();
            demod_ensure_config(cur_vmode, do_reset, cur_ant);
            cvbs_reset(g_cv);
            conc_seen = 0u;
        } else {
            demod_ensure_config(cur_vmode, 0, cur_ant);
        }

        int late = 0;
        const u64 need = cvbs_need(g_cv);
        step_need = need;
        if (need) {
            const u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE);
            if (need > wr + (u64)g_cv_fs / 4u) {
                /* the decoder asks for samples > 250 ms ahead (normal: <= ~50 ms): its grid jumped on noise.
                 * Waiting froze the picture for 90 s (2026-12-12): re-acquire instead. */
                char db[96], *dp = db;
                dp = buf_str(dp, "[desync] decoder wanted samples ");
                dp = buf_u64(dp, (need - wr) * 1000ULL / g_cv_fs);
                dp = buf_str(dp, " ms ahead, re-acquiring\n");
                *dp = 0;
                out_str(db);
                {   /* which number jumped: grid origin/period, line counter, or the stream position */
                    double gi[6];
                    cvbs_grid_info(g_cv, gi);
                    const cvbs_stats_t *ds = cvbs_stats(g_cv);
                    char d2[200], *q = d2;
                    q = buf_str(q, "[desync] wr "); q = buf_u64(q, wr);
                    q = buf_str(q, " ga "); q = buf_u64(q, gi[0] > 0 ? (u64)gi[0] : 0ULL);
                    q = buf_str(q, " gb*1000 "); q = buf_u64(q, gi[1] > 0 ? (u64)(gi[1] * 1000.0) : 0ULL);
                    q = buf_str(q, " gl "); q = buf_u64(q, gi[2] > 0 ? (u64)gi[2] : 0ULL);
                    q = buf_str(q, " lam0 "); q = buf_u64(q, gi[3] > 0 ? (u64)gi[3] : 0ULL);
                    q = buf_str(q, " strip "); q = buf_u64(q, (u64)gi[4]);
                    q = buf_str(q, " vsfix "); q = buf_u64(q, ds->vsync_fix);
                    q = buf_str(q, " gridrej "); q = buf_u64(q, ds->grid_rej);
                    q = buf_str(q, "\n"); *q = 0;
                    out_str(d2);
                }
                cvbs_reset(g_cv);
                conc_seen = 0u;
                field_rows = 0;
                g_stage_open = 0;
                continue;
            }
            if (wr < need) {
                const u64 tw = now_us();
                u64 dl = tw + (need - wr) * 1000000ULL / g_cv_fs + FIELD_LATE_US;
                if (field_rows == 0) dl += STALL_US;   /* between fields nothing is late, but samples stopped */
                int w = bb_wait_for_wr(need, seen_epoch, dl);
                if (w == 0) continue;
                if (w == 2 && field_rows == 0) {
                    /* no samples for STALL_US (USB stall before an error is declared): static, then wait on */
                    const u64 tn = now_us();
                    if (tn - snow_us >= NOLINK_FRAME_US && tn - g_last_render_us >= STALL_US) {
                        if (!stall_logged) { out_str("[stall] stream stopped, showing static\n"); stall_logged = 1; }
                        snow_us = tn;
                        g_pipe_dbm = -110;
                        g_pipe_hsync = 0u;
                        ++g_pipe_frames;
                        render_live_video_band(cur_freq, BAND_NAMES[cur_band], cur_ch, -110, cur_ant, 0u,
                                               ++g_shm_seq_counter, 0, (const s8 *)g_bb_ring, BB_RING_SZ);
                    }
                    continue;
                }
                stall_logged = 0;
                late = (w == 2);
            }
        }

        cvbs_out_t o;
        const u64 t0 = now_us();
        const u64 wr_at_step = __atomic_load_n(&g_bb_wr, __ATOMIC_ACQUIRE);
        if (late) {
            cvbs_close_field(g_cv, &o);
            p_late++;
        } else {
            cvbs_view_t v;
            bb_view(&v);
            __atomic_store_n(&g_par_hot, 1u, __ATOMIC_RELAXED);
            cvbs_step(g_cv, &v, &o);
            __atomic_store_n(&g_par_hot, 0u, __ATOMIC_RELAXED);
        }
        const u64 t1 = now_us();
        p_dec_us += t1 - t0;
        p_steps++;
        p_err[o.err & 7]++;
        if (o.err == CVBS_E_WEAK || o.err == CVBS_E_SLIP) field_poor++;
        const cvbs_stats_t *st = cvbs_stats(g_cv);

        if (o.locked) {
            g_fill_byte = (u32)cvbs_fill_byte(g_cv);
            g_locked_ntsc = (st->std == CVBS_NTSC && g_std_override != 2) ? 1 : 0;
            g_last_good_us = t1;
            g_nolock_streak = 0u;
            g_pol_locked = 1;
        }

        if (o.field_done) {
            int rows = 0;
            cvbs_field(g_cv, &rows, NULL);
            const u32 conc = (st->rows_concealed >= conc_seen) ? (st->rows_concealed - conc_seen) : 0u;
            conc_seen = st->rows_concealed;
            p_conc += conc;
            const u32 hs = (rows > 0 && conc < (u32)rows) ? 100u - 100u * conc / (u32)rows : 0u;
            const s32 dbm = compute_rssi_dbm(cur_pk);
            const u32 clk = (u32)(st->click_rate * 1000.0f);
            g_pipe_dbm = dbm;
            g_pipe_hsync = hs;
            g_last_pk_iq = cur_pk;
            __atomic_store_n(&g_pipe_click_x1000, clk, __ATOMIC_RELAXED);
            g_on_time_ref = !late;
            const u32 fnum = ++g_pipe_frames;
            const u64 r0 = now_us();
            render_live_video_canvas(cur_freq, BAND_NAMES[cur_band], cur_ch, dbm, cur_ant, hs,
                                     ++g_shm_seq_counter, 1, NULL, 0u);
            const u64 r1 = now_us();
            p_ren_us += r1 - r0;
            const u64 arr = (!late && step_need) ? bb_arrival_us(step_need) : 0ULL;   /* field's last samples in */
            if (arr && r1 >= arr && r1 - arr < 200000ULL) {
                p_arr_us += r1 - arr; p_arr_n++;
                if (wr_at_step > step_need) p_q_us += (wr_at_step - step_need) * 1000000ULL / g_cv_fs;
            }
            g_field_seq++;
            g_stage_open = 0;
            if (fnum == 1u || (fnum & 15u) == 0u)
                write_analog_status(1, dbm, fnum, (u32)((r1 - g_pipe_t_start) / 1000000ULL));

            /* AUTO diversity: a run of poor fields (coasted / slipped strips, or clicks) asks the stream thread
             * for a 4 ms probe of all chains */
            const int bad = field_poor > 0 || clk >= 35u;
            if (cur_ant == 0u && g_ant_probe_rem == 0u && bad && cur_pk >= 15u && cur_pk < 850u) {
                if (++g_poor_streak >= 10u) {
                    u64 last_p = __atomic_load_n(&g_last_div_probe_us, __ATOMIC_RELAXED);
                    if (last_p == 0ULL || r1 - last_p >= __atomic_load_n(&g_probe_gap_us, __ATOMIC_RELAXED)) {
                        g_poor_streak = 0u;
                        __atomic_store_n(&g_last_div_probe_us, r1, __ATOMIC_RELAXED);
                        g_ant_probe_rem = 1u;
                    } else {
                        g_poor_streak = 5u;
                    }
                }
            } else if (!bad) {
                g_poor_streak = 0u;
            }
            field_rows = 0;
            field_poor = 0;

            if (++p_fields >= 128u) {
                char pb[512], *pp = pb;
                __atomic_store_n(&g_st_dec_us, (u32)(p_dec_us / p_fields), __ATOMIC_RELAXED);
                __atomic_store_n(&g_st_conc_pct, (u32)((u64)p_conc * 100u / ((u64)p_fields * (u64)(rows > 0 ? rows : 1))), __ATOMIC_RELAXED);
                __atomic_store_n(&g_st_fp16, (u32)(g_fp16_on && cpu_has_fp16()), __ATOMIC_RELAXED);
                __atomic_store_n(&g_st_chain, cur_chain, __ATOMIC_RELAXED);
                __atomic_store_n(&g_st_dual_fb, (u32)(g_dual_fallback ? 1 : 0), __ATOMIC_RELAXED);
                __atomic_store_n(&g_st_valid, 1u, __ATOMIC_RELAXED);
                pp = buf_str(pp, "[perf] mode=V10 vm="); pp = buf_u64(pp, (u64)cur_vmode); pp = buf_str(pp, " fp16="); pp = buf_u64(pp, (u64)(g_fp16_on && cpu_has_fp16()));
                pp = buf_str(pp, " std="); pp = buf_str(pp, st->std == CVBS_PAL ? "PAL" : "NTSC");
                pp = buf_str(pp, " il="); pp = buf_u64(pp, (u64)st->interlaced);
                pp = buf_str(pp, " clr="); pp = buf_u64(pp, (u64)st->color);
                pp = buf_str(pp, " di="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_deinterlace, __ATOMIC_RELAXED));
                pp = buf_str(pp, " ant="); pp = buf_str(pp, ant_chain_name(cur_chain));
                pp = buf_str(pp, " fps="); pp = buf_u64(pp, (u64)g_live_fps);
                pp = buf_str(pp, " dec_us="); pp = buf_u64(pp, p_dec_us / p_fields);
                pp = buf_str(pp, " rtdrop="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_rt_budget_drops, __ATOMIC_RELAXED));
                pp = buf_str(pp, " steps="); pp = buf_u64(pp, (u64)p_steps);
                pp = buf_str(pp, " par="); pp = buf_u64(pp, (u64)g_par_calls); pp = buf_str(pp, "/"); pp = buf_u64(pp, (u64)g_par_disp);
                pp = buf_str(pp, "/"); pp = buf_u64(pp, (u64)g_par_ok);
                pp = buf_str(pp, " ren_us="); pp = buf_u64(pp, p_ren_us / p_fields);
                pp = buf_str(pp, " arr2buf_us="); pp = buf_u64(pp, p_arr_n ? p_arr_us / p_arr_n : 0ULL);
                pp = buf_str(pp, " q_us="); pp = buf_u64(pp, p_arr_n ? p_q_us / p_arr_n : 0ULL);
                pp = buf_str(pp, " late="); pp = buf_u64(pp, (u64)p_late);
                pp = buf_str(pp, " conc%="); pp = buf_u64(pp, (u64)p_conc * 100u / ((u64)p_fields * (u64)(rows > 0 ? rows : 1)));
                pp = buf_str(pp, " err=");
                for (int i = 0; i < 8; i++) { if (i) *pp++ = ','; pp = buf_u64(pp, (u64)p_err[i]); }
                pp = buf_str(pp, " clk="); pp = buf_u64(pp, (u64)clk);
                pp = buf_str(pp, " burst%="); pp = buf_u64(pp, (u64)(st->burst * 100.0f));
                pp = buf_str(pp, " L="); pp = buf_u64(pp, (u64)(st->line_len * 1000.0));
                pp = buf_str(pp, " reacq="); pp = buf_u64(pp, (u64)st->reacq);
                pp = buf_str(pp, " slips="); pp = buf_u64(pp, (u64)st->slips);
                pp = buf_str(pp, " holes="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_hole_n, __ATOMIC_RELAXED));
                pp = buf_str(pp, " ovr="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_overruns, __ATOMIC_RELAXED));
                u32 txd = __atomic_load_n(&g_bb_tx_diag, __ATOMIC_RELAXED);
                pp = buf_str(pp, " dup="); pp = buf_u64(pp, (u64)((txd >> 9) & 1u));
                pp = buf_str(pp, " txw="); pp = buf_u64(pp, (u64)((txd >> 6) & 7u));
                pp = buf_str(pp, " m7lag_us="); pp = buf_u64(pp, (u64)(txd & 63u) * 250u);
                pp = buf_str(pp, " lost_ep="); pp = buf_u64(pp, (u64)g_bb_late_ep);
                pp = buf_str(pp, " pf="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_iq_pref, __ATOMIC_RELAXED));
                pp = buf_str(pp, " cp="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_cp, __ATOMIC_RELAXED));
                pp = buf_str(pp, " dsp="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_dsp, __ATOMIC_RELAXED));
                pp = buf_str(pp, " usb_ms="); pp = buf_u64(pp, (u64)__atomic_load_n(&g_bb_usb_ms, __ATOMIC_RELAXED));
                pp = buf_str(pp, " mhz="); pp = buf_s64(pp, (s64)__atomic_load_n(&g_cpu_mhz, __ATOMIC_RELAXED));
                *pp++ = '\n';
                sys_write(1, pb, (size_t)(pp - pb));
                p_fields = p_steps = p_late = p_conc = 0u;
                for (int i = 0; i < 8; i++) p_err[i] = 0u;
                p_dec_us = p_ren_us = p_arr_us = 0ULL;
                p_arr_n = 0u;
                p_q_us = 0ULL;
            }
        } else if (o.rows_to > o.rows_from) {
            field_rows = o.rows_to;
            video_stage_rows(o.rows_to);
        }

        if (!o.locked) {
            /* no lock for a while: static, AUTO diversity probe, I/Q pre-filter (g_nolock_streak ~ fields) */
            const u64 since = g_last_good_us > epoch_us ? g_last_good_us : epoch_us;
            const u64 lost_us = t1 > since ? t1 - since : 0ULL;
            const u32 nl = lost_us >= 20000000ULL ? 1000u : (u32)(lost_us / 20000ULL);
            const s32 dbm = compute_rssi_dbm(cur_pk);
            g_pipe_dbm = dbm;
            g_pipe_hsync = 0u;
            if (cur_pk >= 15u && cur_pk < 850u) {
                if (nl >= 8u && g_nolock_streak < 8u)   /* lock just lost: re-probe in 2.5 s, not up to 10 s */
                    __atomic_store_n(&g_probe_gap_us, 2500000ULL, __ATOMIC_RELAXED);
                g_nolock_streak = nl;
                if (cur_ant == 0u && g_ant_probe_rem == 0u && nl >= 8u) {
                    u64 last_p = __atomic_load_n(&g_last_div_probe_us, __ATOMIC_RELAXED);
                    if (last_p == 0ULL || t1 - last_p >= __atomic_load_n(&g_probe_gap_us, __ATOMIC_RELAXED)) {
                        __atomic_store_n(&g_last_div_probe_us, t1, __ATOMIC_RELAXED);
                        g_ant_probe_rem = 1u;
                    }
                }
            }
            if (lost_us > 120000ULL && t1 - snow_us >= 33000ULL) {   /* ~30 FPS static keeps the E3T cool */
                snow_us = t1;
                u32 fnum = ++g_pipe_frames;
                render_live_video_band(cur_freq, BAND_NAMES[cur_band], cur_ch, dbm, cur_ant, 0u,
                                       ++g_shm_seq_counter, 0, (const s8 *)g_bb_ring, BB_RING_SZ);
                if ((++snow_n & 15u) == 1u)
                    write_analog_status(dbm > LINK_DBM ? 1 : 0, dbm, fnum, (u32)((t1 - g_pipe_t_start) / 1000000ULL));
            }
        }
    }
}

static void pipe_drain(void)
{
    bb_pause_worker();
}

static void dvr_write_all(int fd, const void *buf, size_t len)
{
    const u8 *p = (const u8 *)buf;
    size_t rem = len;
    while (rem > 0u) {
        s64 n = sys_write(fd, p, rem);
        if (n <= 0) break;
        p += (size_t)n;
        rem -= (size_t)n;
    }
}

static int dir_exists(const char *path)
{
    s64 fd = sys_open(path, O_RDONLY, 0);
    if (fd >= 0) { sys_close((int)fd); return 1; }
    return 0;
}

static int dvr_open_clip(char path_out[128])
{
    const char *roots[4];
    int n_roots = 0;
    if (dir_exists("/mnt/media_rw/sdcard0")) {
        sys_mkdir("/mnt/media_rw/sdcard0/DCIM", 0775);
        sys_mkdir("/mnt/media_rw/sdcard0/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/mnt/media_rw/sdcard0/DCIM/AnalG3N";
    }
    if (dir_exists("/sdcard/DCIM")) {
        sys_mkdir("/sdcard/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/sdcard/DCIM/AnalG3N";
    }
    if (dir_exists("/mnt/media_rw/emulated/DCIM")) {
        sys_mkdir("/mnt/media_rw/emulated/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/mnt/media_rw/emulated/DCIM/AnalG3N";
    }
    sys_mkdir(ODJI_DIR "/dvr", 0775);
    roots[n_roots++] = ODJI_DIR "/dvr";

    for (int ri = 0; ri < n_roots; ri++) {
        for (u32 num = 1u; num <= 9999u; num++) {
            char *p = path_out;
            p = buf_str(p, roots[ri]);
            p = buf_str(p, "/AnalG3N_");
            *p++ = (char)('0' + ((num / 1000u) % 10u));
            *p++ = (char)('0' + ((num / 100u)  % 10u));
            *p++ = (char)('0' + ((num / 10u)   % 10u));
            *p++ = (char)('0' + (num % 10u));
            p = buf_str(p, ".avi");
            s64 fd = sys_open(path_out, O_WRONLY | O_CREAT | O_EXCL, 0664);
            if (fd >= 0) {
                dvr_u8 hdr[DVR_AVI_HDR_SIZE];
                dvr_build_avi_header(hdr, CANVAS_W, CANVAS_H, 38u, 0u, 0u, 0u);
                dvr_write_all((int)fd, hdr, sizeof(hdr));
                return (int)fd;
            }
            /* If root itself is missing/unwritable (ENOENT=-2, EROFS=-30, EACCES=-13), try fallback */
            if (fd == -2 || fd == -13 || fd == -30) break;
        }
    }
    return -1;
}

static void dvr_flush_clip(int fd, u32 nframes, u32 movi_bytes, u64 start_us, int write_idx1)
{
    if (fd < 0) return;
    u64 dt_us = (now_us() > start_us) ? (now_us() - start_us) : 1000000ULL;
    u32 fps = (nframes > 4u && dt_us > 250000ULL)
                  ? (u32)(((u64)nframes * 1000000ULL + (dt_us >> 1)) / dt_us)
                  : 38u;
    if (fps < 10u) fps = 10u;
    if (fps > 60u) fps = 60u;

    u32 idx1_total = 0u;
    if (write_idx1 && nframes > 0u) {
        u32 idx_payload = nframes * 16u;
        dvr_u8 ih[8];
        dvr_fourcc(ih, 'i','d','x','1');
        dvr_le32(ih + 4, idx_payload);
        sys_lseek(fd, 0, SEEK_END);
        dvr_write_all(fd, ih, 8u);
        for (u32 i = 0u; i < nframes; i++) {
            dvr_u8 e[16];
            dvr_fourcc(e, '0','0','d','c');
            dvr_le32(e + 4, 0x10u); /* AVIIF_KEYFRAME */
            dvr_le32(e + 8, g_dvr_idx[i].offset);
            dvr_le32(e + 12, g_dvr_idx[i].size);
            dvr_write_all(fd, e, 16u);
        }
        idx1_total = 8u + idx_payload;
    }

    dvr_u8 hdr[DVR_AVI_HDR_SIZE];
    dvr_build_avi_header(hdr, CANVAS_W, CANVAS_H, fps, nframes, movi_bytes, idx1_total);
    sys_lseek(fd, 0, SEEK_SET);
    dvr_write_all(fd, hdr, sizeof(hdr));
    sys_lseek(fd, 0, SEEK_END);
}

/* ---- Hardware H.264 VENC DVR helpers (N3 /system/bin/e3t_venc_test -> 640x480@60fps MP4) ---- */
#define DVR_HW_VENC_BIN  "/system/bin/e3t_venc_test"
#define DVR_HW_FIFO_PATH ODJI_DIR "/dvr/hw_fifo.nv12"
#define DVR_HW_H264_PATH ODJI_DIR "/dvr/hw_live.h264"
#define DVR_HW_CFG_PATH  ODJI_DIR "/dvr/hw_venc.json"
#define DVR_HW_LOG_PATH  ODJI_DIR "/dvr/hw_venc.log"

static int ignore_signal(int sig)
{
    /* struct kernel_sigaction on aarch64: { void *sa_handler; u64 sa_flags; void *sa_restorer; u64 sa_mask; } */
    u64 sa[4] = { 1ULL /* SIG_IGN */, 0ULL, 0ULL, 0ULL };
    return (int)sc6(SYS_rt_sigaction, (u64)sig, (u64)sa, 0, 8u, 0, 0);
}

static int dvr_mp4_read_cb(void *ctx, dvr_u8 *buf, dvr_u32 len)
{
    s64 r = sys_read(*(int *)ctx, buf, len);
    return (r > 0) ? (int)r : 0;
}

static int dvr_mp4_write_cb(void *ctx, const dvr_u8 *buf, dvr_u32 len)
{
    int fd = *(int *)ctx;
    dvr_u32 off = 0u;
    while (off < len) {
        s64 r = sys_write(fd, buf + off, len - off);
        if (r <= 0) return -1;
        off += (dvr_u32)r;
    }
    return (int)len;
}

static int dvr_mp4_seek_cb(void *ctx, dvr_u32 off, int from_end)
{
    return (sys_lseek(*(int *)ctx, (s64)off, from_end ? SEEK_END : SEEK_SET) < 0) ? -1 : 0;
}

static int dvr_open_mp4_clip(char path_out[128])
{
    const char *roots[4];
    int n_roots = 0;
    if (dir_exists("/mnt/media_rw/sdcard0")) {
        sys_mkdir("/mnt/media_rw/sdcard0/DCIM", 0775);
        sys_mkdir("/mnt/media_rw/sdcard0/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/mnt/media_rw/sdcard0/DCIM/AnalG3N";
    }
    if (dir_exists("/sdcard/DCIM")) {
        sys_mkdir("/sdcard/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/sdcard/DCIM/AnalG3N";
    }
    if (dir_exists("/mnt/media_rw/emulated/DCIM")) {
        sys_mkdir("/mnt/media_rw/emulated/DCIM/AnalG3N", 0775);
        roots[n_roots++] = "/mnt/media_rw/emulated/DCIM/AnalG3N";
    }
    sys_mkdir(ODJI_DIR "/dvr", 0775);
    roots[n_roots++] = ODJI_DIR "/dvr";

    for (int ri = 0; ri < n_roots; ri++) {
        for (u32 num = 1u; num <= 9999u; num++) {
            char *p = path_out;
            p = buf_str(p, roots[ri]);
            p = buf_str(p, "/AnalG3N_");
            *p++ = (char)('0' + ((num / 1000u) % 10u));
            *p++ = (char)('0' + ((num / 100u)  % 10u));
            *p++ = (char)('0' + ((num / 10u)   % 10u));
            *p++ = (char)('0' + (num % 10u));
            p = buf_str(p, ".mp4");
            *p = 0;
            s64 fd = sys_open(path_out, O_WRONLY | O_CREAT | O_EXCL, 0664);
            if (fd >= 0) return (int)fd;
            if (fd == -2 || fd == -13 || fd == -30) break;
        }
    }
    return -1;
}

/* Spawn /system/bin/e3t_venc_test -b feeding 640x480@60fps NV12 -> hardware H.264 8 Mbps.
 * Returns FIFO write fd >= 0 and child pid in *out_pid, or -1 (caller falls back to MJPEG). */
static int dvr_hw_start(s64 *out_pid)
{
    *out_pid = -1;
    s64 chk = sys_open(DVR_HW_VENC_BIN, O_RDONLY, 0);
    if (chk < 0) return -1;
    sys_close((int)chk);

    sys_mkdir(ODJI_DIR "/dvr", 0775);
    sys_unlink(DVR_HW_FIFO_PATH);
    sys_unlink(DVR_HW_H264_PATH);
    if (sc6(SYS_mknodat, (u64)AT_FDCWD, (u64)DVR_HW_FIFO_PATH, (u64)(S_IFIFO | 0666), 0, 0, 0) < 0)
        return -1;

    static const char cfg_json[] =
        "{\"venc\":{\"instance_active_num\":1,\"instances\":[{\"total_enc\":100000,"
        "\"input_width\":640,\"input_height\":480,\"input_pix_fmt\":\"NV12\","
        "\"frame_rate\":60,\"idr_interval\":60,\"bitrate\":8000000,\"codec_type\":\"h264\","
        "\"enc_mode\":\"storage\",\"config_num\":1,\"hw_core_num\":1,\"sync\":0,"
        "\"fps_ctrl\":0,\"preload_num\":0,"
        "\"in_file\":\"" DVR_HW_FIFO_PATH "\",\"out_file\":\"" DVR_HW_H264_PATH "\"}]}}\n";
    s64 cfd = sys_open(DVR_HW_CFG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (cfd < 0) { sys_unlink(DVR_HW_FIFO_PATH); return -1; }
    dvr_write_all((int)cfd, cfg_json, sizeof(cfg_json) - 1u);
    sys_close((int)cfd);

    s64 pid = sc6(SYS_clone, (u64)SIGCHLD, 0, 0, 0, 0, 0);
    if (pid < 0) { sys_unlink(DVR_HW_FIFO_PATH); return -1; }
    if (pid == 0) {
        s64 lfd = sys_open(DVR_HW_LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0664);
        if (lfd >= 0) {
            sc6(SYS_dup3, (u64)lfd, 1u, 0, 0, 0, 0);
            sc6(SYS_dup3, (u64)lfd, 2u, 0, 0, 0, 0);
            if (lfd > 2) sys_close((int)lfd);
        }
        const char *argv[4] = { DVR_HW_VENC_BIN, "-b", DVR_HW_CFG_PATH, NULL };
        const char *envp[2] = { "PATH=/system/bin:/vendor/bin", NULL };
        sc6(SYS_execve, (u64)argv[0], (u64)argv, (u64)envp, 0, 0, 0);
        sc6(SYS_exit_group, 127, 0, 0, 0, 0, 0);
    }

    /* Wait up to 1.5 s for e3t_venc_test to init /dev/venc and open the FIFO reader end */
    int ffd = -1;
    for (int i = 0; i < 150; i++) {
        s64 r = sys_open(DVR_HW_FIFO_PATH, O_WRONLY | O_NONBLOCK, 0);
        if (r >= 0) { ffd = (int)r; break; }
        int st = 0;
        if (sc6(SYS_wait4, (u64)pid, (u64)&st, (u64)WNOHANG, 0, 0, 0) > 0) {
            pid = -1;
            break;
        }
        sleep_ms(10);
    }
    if (ffd < 0) {
        if (pid > 0) {
            sc6(SYS_kill, (u64)pid, (u64)SIGKILL, 0, 0, 0, 0);
            int st = 0;
            sc6(SYS_wait4, (u64)pid, (u64)&st, 0, 0, 0, 0);
        }
        sys_unlink(DVR_HW_FIFO_PATH);
        return -1;
    }
    *out_pid = pid;
    return ffd;
}

/* Non-blocking write of one 460,800 B NV12 frame into the hardware VENC FIFO (200 ms timeout) */
static int dvr_hw_write_frame(int ffd, const dvr_u8 *nv12, u32 len)
{
    u32 off = 0u;
    int retries = 0;
    while (off < len) {
        s64 r = sys_write(ffd, nv12 + off, len - off);
        if (r > 0) {
            off += (u32)r;
            retries = 0;
        } else if (r == -11 /* EAGAIN */ || r == -4 /* EINTR */) {
            if (++retries > 2000) return -1;
            sleep_ms(1);
        } else {
            return -1; /* EPIPE / error */
        }
    }
    return 0;
}

static u32 dvr_hw_stop_and_mux(int ffd, s64 pid, u32 nframes, u64 start_us, char mp4_path[128], u32 *out_fps)
{
    if (ffd >= 0) sys_close(ffd);
    if (pid > 0) {
        sleep_ms(220); /* let hardware VENC flush final 1-2 buffered frames to hw_live.h264 */
        sc6(SYS_kill, (u64)pid, (u64)SIGTERM, 0, 0, 0, 0);
        int st = 0, reaped = 0;
        for (int i = 0; i < 60; i++) {
            if (sc6(SYS_wait4, (u64)pid, (u64)&st, (u64)WNOHANG, 0, 0, 0) > 0) { reaped = 1; break; }
            sleep_ms(10);
        }
        if (!reaped) {
            sc6(SYS_kill, (u64)pid, (u64)SIGKILL, 0, 0, 0, 0);
            sc6(SYS_wait4, (u64)pid, (u64)&st, 0, 0, 0, 0);
        }
    }
    sys_unlink(DVR_HW_FIFO_PATH);

    u64 dt_us = (now_us() > start_us) ? (now_us() - start_us) : 1000000ULL;
    u32 fps = (nframes > 4u && dt_us > 250000ULL)
                  ? (u32)(((u64)nframes * 1000000ULL + (dt_us >> 1)) / dt_us)
                  : 60u;
    if (fps < 15u) fps = 15u;
    if (fps > 60u) fps = 60u;
    if (out_fps) *out_fps = fps;

    u32 muxed = 0u;
    s64 ifd = sys_open(DVR_HW_H264_PATH, O_RDONLY, 0);
    if (ifd >= 0) {
        int ofd = dvr_open_mp4_clip(mp4_path);
        if (ofd >= 0) {
            int in_fd = (int)ifd, out_fd = ofd;
            dvr_mp4_io_t i_in  = { dvr_mp4_read_cb, NULL, NULL, &in_fd };
            dvr_mp4_io_t i_out = { NULL, dvr_mp4_write_cb, dvr_mp4_seek_cb, &out_fd };
            muxed = dvr_mux_h264_to_mp4_vfr(&i_in, &i_out, 640u, 480u, fps,
                                            g_dvr_dt_ms, nframes,
                                            g_dvr_jpg, DVR_JPEG_CAP, g_dvr_idx, DVR_MAX_FRAMES);
            sys_close(ofd);
        }
        sys_close((int)ifd);
    }
    if (muxed > 0u) sys_unlink(DVR_HW_H264_PATH);
    return muxed;
}

static inline u32 dvr_avg2_argb(u32 a, u32 b)
{
    return 0xff000000u | ((((a & 0xfefefeu) >> 1) + ((b & 0xfefefeu) >> 1)) & 0xffffffu);
}

/* Background-thread smooth scale 640 x src_h -> 640 x 360 (fallback MJPEG path) */
static void dvr_scale_to_canvas(const u32 *src, u32 src_h, int aspect_16_9, u32 *dst)
{
    if (aspect_16_9) {
        for (u32 dy = 0u; dy < CANVAS_H; dy++) {
            u32 sy = (dy * src_h) / CANVAS_H;
            if (sy >= src_h) sy = src_h - 1u;
            const u64 *s64 = (const u64 *)(src + sy * CANVAS_W);
            u64 *d64 = (u64 *)(dst + dy * CANVAS_W);
            for (u32 x = 0u; x < (CANVAS_W >> 1); x++) d64[x] = s64[x];
        }
        return;
    }
    /* 4:3 pillarbox: 80px black left/right, 480px centered with 2-tap anti-aliased 4->3 downsample */
    for (u32 dy = 0u; dy < CANVAS_H; dy++) {
        u32 sy = (dy * src_h) / CANVAS_H;
        if (sy >= src_h) sy = src_h - 1u;
        const u32 *srow = src + sy * CANVAS_W;
        u32 *drow = dst + dy * CANVAS_W;
        for (u32 x = 0u; x < 80u; x++) drow[x] = 0xff000000u;
        u32 *dp = drow + 80u;
        for (u32 g = 0u; g < 160u; g++) {
            const u32 *sp = srow + g * 4u;
            dp[0] = sp[0];
            dp[1] = dvr_avg2_argb(sp[1], sp[2]);
            dp[2] = sp[3];
            dp += 3;
        }
        for (u32 x = 560u; x < CANVAS_W; x++) drow[x] = 0xff000000u;
    }
}

static void dvr_worker_main(void)
{
    ignore_signal(SIGPIPE);
    /* Run at nice 0 (demod/par threads run SCHED_FIFO so nice 0 never delays live FPV) */
    sc6(SYS_setpriority, 0, 0, 0, 0, 0, 0);
    int dfd = -1;
    int hw_mode = 0;
    s64 hw_pid = -1;
    u32 nframes = 0u;
    u32 movi_bytes = 0u;
    u64 clip_start = 0ULL;
    u64 prev_ts_us = 0ULL;
    char clip_path[128];
    clip_path[0] = 0;

    for (;;) {
        int want = __atomic_load_n(&g_dvr_want, __ATOMIC_ACQUIRE);
        if (want && dfd < 0) {
            hw_mode = 0;
            hw_pid = -1;
            dfd = dvr_hw_start(&hw_pid);
            if (dfd >= 0) {
                hw_mode = 1;
                nframes = 0u;
                movi_bytes = 0u;
                clip_start = now_us();
                prev_ts_us = 0ULL;
                g_dvr_start_us = clip_start;
                g_dvr_frames = 0u;
                __atomic_store_n(&g_dvr_rd, __atomic_load_n(&g_dvr_wr, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
                __atomic_store_n(&g_dvr_recording, 1, __ATOMIC_RELEASE);
                out_str("[dvr] HW H.264 640x480@60fps recording started\n");
            } else {
                out_str("[dvr] HW VENC unavailable, falling back to MJPEG\n");
                dfd = dvr_open_clip(clip_path);
                if (dfd >= 0) {
                    nframes = 0u;
                    movi_bytes = 0u;
                    clip_start = now_us();
                    g_dvr_start_us = clip_start;
                    g_dvr_frames = 0u;
                    __atomic_store_n(&g_dvr_rd, __atomic_load_n(&g_dvr_wr, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
                    __atomic_store_n(&g_dvr_recording, 1, __ATOMIC_RELEASE);
                    char m[180], *mp = m;
                    mp = buf_str(mp, "[dvr] MJPEG recording started: ");
                    mp = buf_str(mp, clip_path); *mp++ = '\n';
                    sys_write(1, m, (size_t)(mp - m));
                } else {
                    __atomic_store_n(&g_dvr_want, 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_dvr_recording, 0, __ATOMIC_RELEASE);
                    err_str("[dvr] failed to open recording clip\n");
                }
            }
        } else if (!want && dfd >= 0) {
            __atomic_store_n(&g_dvr_recording, 0, __ATOMIC_RELEASE);
            if (hw_mode) {
                u32 fps = 60u;
                clip_path[0] = 0;
                u32 muxed = dvr_hw_stop_and_mux(dfd, hw_pid, nframes, clip_start, clip_path, &fps);
                dfd = -1; hw_pid = -1; hw_mode = 0;
                char m[220], *mp = m;
                mp = buf_str(mp, "[dvr] HW H.264 MP4 saved: ");
                mp = buf_str(mp, clip_path[0] ? clip_path : "(mux failed)");
                mp = buf_str(mp, " frames="); mp = buf_u64(mp, muxed);
                mp = buf_str(mp, " fps="); mp = buf_u64(mp, fps); *mp++ = '\n';
                sys_write(1, m, (size_t)(mp - m));
            } else {
                dvr_flush_clip(dfd, nframes, movi_bytes, clip_start, 1);
                sys_close(dfd);
                dfd = -1;
                char m[180], *mp = m;
                mp = buf_str(mp, "[dvr] recording saved: ");
                mp = buf_str(mp, clip_path);
                mp = buf_str(mp, " frames="); mp = buf_u64(mp, nframes); *mp++ = '\n';
                sys_write(1, m, (size_t)(mp - m));
            }
        }

        if (dfd < 0) {
            sleep_ms(50);
            continue;
        }

        u32 rd = __atomic_load_n(&g_dvr_rd, __ATOMIC_RELAXED);
        u32 wr = __atomic_load_n(&g_dvr_wr, __ATOMIC_ACQUIRE);
        if (rd == wr) {
            struct timespec ts = { 0, 50000000LL }; /* 50 ms futex wait: instant wake on frame */
            sc6(SYS_futex, (u64)&g_dvr_wr, (u64)FUTEX_WAIT_PRIVATE, (u64)wr, (u64)&ts, 0, 0);
            continue;
        }

        u32 slot = rd & (DVR_RING_SLOTS - 1u);
        dvr_job_meta_t m = g_dvr_meta[slot];
        if (hw_mode) {
            dvr_argb_to_nv12_640x480(g_dvr_ring[slot], m.src_h, g_dvr_nv12);
            __atomic_store_n(&g_dvr_rd, rd + 1u, __ATOMIC_RELEASE);
            if (dvr_hw_write_frame(dfd, g_dvr_nv12, sizeof(g_dvr_nv12)) == 0) {
                if (nframes < DVR_MAX_FRAMES) {
                    if (nframes > 0u && prev_ts_us != 0ULL && m.ts_us > prev_ts_us) {
                        u64 dt = (m.ts_us - prev_ts_us + 500ULL) / 1000ULL;
                        if (dt < 8ULL) dt = 8ULL;
                        if (dt > 500ULL) dt = 500ULL;
                        g_dvr_dt_ms[nframes - 1u] = (dvr_u16)dt;
                    }
                    g_dvr_dt_ms[nframes] = (nframes > 0u) ? g_dvr_dt_ms[nframes - 1u] : 17u;
                }
                prev_ts_us = m.ts_us;
                nframes++;
                g_dvr_frames = nframes;
                if (nframes >= DVR_MAX_FRAMES) {
                    /* Auto-rotate at 10 min @ 60 fps */
                    u32 fps = 60u;
                    clip_path[0] = 0;
                    dvr_hw_stop_and_mux(dfd, hw_pid, nframes, clip_start, clip_path, &fps);
                    dfd = -1; hw_pid = -1; hw_mode = 0;
                }
            } else {
                /* Hardware encoder pipe broke: finalize whatever frames were encoded and stop */
                u32 fps = 60u;
                clip_path[0] = 0;
                dvr_hw_stop_and_mux(dfd, hw_pid, nframes, clip_start, clip_path, &fps);
                dfd = -1; hw_pid = -1; hw_mode = 0;
                __atomic_store_n(&g_dvr_want, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_dvr_recording, 0, __ATOMIC_RELEASE);
                err_str("[dvr] HW VENC pipe closed unexpectedly\n");
            }
            continue;
        }

        dvr_scale_to_canvas(g_dvr_ring[slot], m.src_h, m.aspect_16_9, g_dvr_canvas);
        __atomic_store_n(&g_dvr_rd, rd + 1u, __ATOMIC_RELEASE);
        if (m.show_banner || m.rec_pill) {
            draw_osd_640(g_dvr_canvas, m.cvbs_ok, m.band_lbl, m.ch_num, m.freq_mhz, m.sig_db,
                         m.ant_sel, m.show_banner, m.rec_pill, m.dvr_sec);
        }

        dvr_u32 jsz = dvr_encode_jpeg_argb(g_dvr_canvas, CANVAS_W, CANVAS_H,
                                           g_dvr_jpg + 8u, DVR_JPEG_CAP);
        if (jsz > 0u) {
            dvr_fourcc(g_dvr_jpg, '0','0','d','c');
            dvr_le32(g_dvr_jpg + 4u, jsz);
            if (nframes < DVR_MAX_FRAMES) {
                g_dvr_idx[nframes].offset = 4u + movi_bytes;
                g_dvr_idx[nframes].size   = jsz;
            }
            u32 pad_jsz = (jsz + 1u) & ~1u;
            if (jsz & 1u) g_dvr_jpg[8u + jsz] = 0u;
            dvr_write_all(dfd, g_dvr_jpg, 8u + pad_jsz); /* single contiguous write per frame */
            movi_bytes += 8u + pad_jsz;
            nframes++;
            g_dvr_frames = nframes;

            if ((nframes % 300u) == 0u) {
                dvr_flush_clip(dfd, nframes, movi_bytes, clip_start, 0);
            }
            if (nframes >= DVR_MAX_FRAMES || movi_bytes >= (1u << 30)) {
                /* Auto-rotate to the next clip at ~15 min or 1 GB (u32 AVI offsets, FAT32) */
                dvr_flush_clip(dfd, nframes, movi_bytes, clip_start, 1);
                sys_close(dfd);
                dfd = -1;
            }
        }
    }
}

#ifdef N3_HDZERO_IQP
#include "s2_hdzero.h"
#endif

/* ---- Main entry point ---- */
#ifdef N3_FOUR
/* The API owns USB until close joins its reader. Never pass its handle to
 * legacy commands. Serialize radio restarts with the existing switch script. */
static void four_unlock(void)
{
    sys_unlink(N3_RF_LOCK "/pid");
    sc6(SYS_unlinkat, (u64)AT_FDCWD, (u64)N3_RF_LOCK, 0x200 /* AT_REMOVEDIR */, 0, 0, 0);
}

static int four_lock(void)
{
    if (sys_mkdir(N3_RF_LOCK, 0755) < 0) return -1;
    char pid[32];
    char *end = buf_u64(pid, sc6(172 /* getpid */, 0, 0, 0, 0, 0, 0));
    *end++ = '\n';
    int fd = (int)sys_open(N3_RF_LOCK "/pid", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = fd >= 0 && sys_write(fd, pid, end - pid) == end - pid;
    if (fd >= 0) sys_close(fd);
    if (!ok) four_unlock();
    return ok ? 0 : -1;
}

static void four_samples(const unsigned char *src, unsigned n, unsigned peak, int gain, unsigned long long arrival_us)
{
    /* A new library reader thread is started on every tune. Budget the
     * whole reader, including FIR and FM, like the other TWGlass workers. */
    static _Thread_local struct rt_budget reader;
    if (!reader.prio) rt_budget_init(&reader, 3);
    else if (arrival_us >= reader.last_chk + 50000ULL) rt_budget_tick(&reader);
    __atomic_store_n(&g_bb_pk_iq, peak, __ATOMIC_RELAXED);
    __atomic_store_n(&g_four_gain, gain, __ATOMIC_RELAXED);
    if (!src) {     /* lost on the way: as the hook's holes, blank level that keeps the picture's timing */
        static u8 blank[2048];
        const u64 wr = __atomic_load_n(&g_bb_wr, __ATOMIC_RELAXED);
        mset(blank, (int)(g_fill_byte & 0xffu), sizeof blank);
        bb_hole_record(wr, wr + n);
        for (unsigned k; n; n -= k) bb_ring_samples(blank, k = n < sizeof blank ? n : (unsigned)sizeof blank, 0, arrival_us);
        return;
    }
    /* The IQ header reports gaps. Legacy FM hole markers can be valid video. */
    bb_ring_samples(src, n, 0, arrival_us);
}

static void four_pause(int show_static)
{
    sys_unlink(N3_RF_LOCK "/live");
    __atomic_store_n(&g_four_live, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_nolink, show_static, __ATOMIC_RELEASE);
    pipe_drain();
    __atomic_store_n(&g_st_valid, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rf_hooked, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_ant, 0u, __ATOMIC_RELAXED);
}

static int four_leave(int show_static)
{
    if (!four_owned) return 0;
    four_pause(show_static);
    int rc = n3_four_close();
    four_unlock();
    four_owned = 0;
    __atomic_store_n(&g_four_restarts, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_cp, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_wide, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_chain, 0u, __ATOMIC_RELAXED);
    return rc;
}

static int four_start(int *fd, u32 mhz, int wide)
{
    /* Hold the lock until stock is restored, including on startup failure.
     * A live marker lets status readers distinguish streaming from switching. */
    if (!four_owned && four_lock() < 0) return -1;
    four_pause(1);
    int rc;
    if (four_owned) {
        rc = n3_four_retune(mhz, wide);
    } else {
        close_sparrow2_bulk10(*fd); /* discard pending epoch and clear CP/DSP state */
        *fd = -1;
        g_seize_on = g_seize_stub = g_slot2 = g_usb_2k_framing = 0;
        g_dual_fallback = 0;
        four_owned = 1;
        rc = n3_four_open(mhz, wide, four_samples);
    }
    return rc;
}

static void four_publish(u32 mhz, u32 band, u32 ch, int wide)
{
    __atomic_store_n(&g_bb_freq, mhz, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_band, band, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_ch, ch, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_ant, 9u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_chain, 9u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bb_cp, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_wide, wide, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_dsp, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_vmode, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_rf_hooked, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_four_live, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bb_tx_diag, 0u, __ATOMIC_RELAXED);
    bb_signal_epoch(1);
    bb_resume_worker();
    int live = (int)sys_open(N3_RF_LOCK "/live", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (live >= 0) sys_close(live);
}
#endif

#ifdef N3_AVATAR
#include "s2_avatar.h"
#endif

int c_main(int argc, char **argv)
{
    /* DJI's kernel asks the busiest real-time thread of an overloaded core for a stack dump with signal 37. Its own
     * programs have a handler; without one it ends the process (docs/safety.md, 2026-12-25). */
    ignore_signal(37);
    sys_mkdir(ODJI_DIR, 0777);
    load_saved_scan_results();

    int mode_scan_once = 0;
    int scan_all = 0;
    const char *ppm_out = NULL;

    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "--scan-once")) {
            mode_scan_once = 1;
            if (i + 1 < argc && streq(argv[i + 1], "all")) { scan_all = 1; i++; }
            else if (i + 1 < argc && streq(argv[i + 1], "common")) { scan_all = 0; i++; }
        } else if (streq(argv[i], "--invert") && i + 1 < argc) {
            g_invert_fm = parse_dec(argv[++i]) ? 1 : 0;
        } else if (streq(argv[i], "--aspect") && i + 1 < argc) {
            const char *a = argv[++i];
            g_aspect_16_9 = (starts_with(a, "16")) ? 1 : 0;
        } else if (streq(argv[i], "--ppm") && i + 1 < argc) {
            ppm_out = argv[++i];
        } else if (streq(argv[i], "--version")) {
            out_str("AnalG3N v" ANALG3N_VERSION "\n");
            return 0;
        } else if (streq(argv[i], "--help") || streq(argv[i], "-h")) {
            out_str("Usage: s2_sdr_daemon [--daemon | --scan-once [common|all]] [--aspect 4:3|16:9] [--invert 0|1] [--ppm file] [--version]\n");
            return 0;
        }
    }
    out_str("[sdr] AnalG3N v" ANALG3N_VERSION " s2_sdr_daemon\n");

    /* Snapshot current analog.cmd EOF BEFORE any USB probe so commands arriving during startup are never lost */
    sdr_cmd_cursor cmd_cur = { 0, 0 };
    {
        s64 cfd = sys_open(PATH_ANALOG_CMD, O_RDONLY, 0);
        if (cfd >= 0) {
            sdr_cmd_tail((int)cfd, &cmd_cur);
            sys_close((int)cfd);
        }
    }

    int fd = -1;
    struct odji_rsp rsp;
    if (mode_scan_once) {
        if (ensure_analog_rf(&fd) != 0) {
            err_str("ERROR: Sparrow2 volatile Analog RF not available\n");
            return 1;
        }
    } else {
        /* Daemon mode starts cleanly in DIGITAL standby even on stock unhooked Sparrow2! */
        if (probe_hook_live(&fd, 300u)) g_slot2 = -1;   /* an earlier daemon left it running */
    }

    u64 t_start = now_us();

    /* Mode 1: One-shot live 5 GHz hardware channel scan + canvas snapshot */
    if (mode_scan_once) {
        u32 bb = 4, bc = 4; s32 bdb = -100;
        run_live_scan(fd, scan_all, &bb, &bc, &bdb);
        /* Tune to best channel and capture 1 live spectrum frame */
        u32 nf = mhz_to_nf(BAND_FREQ[bb][bc]);
        u32 tres[2] = {0};
        s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
        u32 hsync = 0;
        int cvbs_ok = 0;
        if (s2_cmd(fd, CMD_IQ_CAPTURE, 0x00103100u, SCAN_BYTES, 0x0cu, 0xffffu,
                   &rsp, g_iq_buf, sizeof(g_iq_buf), 4000) == 0) {
            bdb = process_iq_frame(g_iq_buf, rsp.len, 0u, 0, &hsync, &cvbs_ok);
        }
        render_canvas(1u, BAND_FREQ[bb][bc], BAND_NAMES[bb], bc + 1u, bdb, 0u, hsync, 1u);
        if (ppm_out) save_canvas_ppm(ppm_out);
        write_analog_status(bdb > -80 ? 1 : 0, bdb, 1u, (u32)((now_us() - t_start) / 1000000ULL));
        close_sparrow2_bulk10(fd);
        return 0;
    }

    /* Mode 3: Full continuous background daemon bridging menu.cmd + analog.cmd <-> Sparrow2 */
    sc6(SYS_setpriority, 0, 0, (u64)(s64)-16, 0, 0, 0); /* top USB3 URB reaper priority -> zero Sparrow2 SHARERAM overruns! */
    set_rt_fifo(3); /* short bursts only (<5% CPU): keeps URBs and M7 TX ring flowing above dji_glasses (2) */
    /* The N3 has 450 MB and no swap: short of memory it dropped this program's code, and reading that back from flash
     * took 100 to 500 ms at a time (2026-12-25). Only what is used gets locked: 8 MB of 8.7 GB of address space. */
    if (sc6(SYS_mlockall, 7u /* MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT */, 0, 0, 0, 0, 0))
        err_str("s2_sdr_daemon: memory not locked\n");
    out_str("s2_sdr_daemon online (standalone Analog Source <-> stock DJI O4 Digital)\n");
    int cur_mode = 0;      /* 0=digital, 1=analog */
    u32 cur_freq = 5806u;
    u32 cur_band = 4u;
    u32 cur_ch   = 5u;
    u32 cur_ant  = 0u;  /* N3: AUTO best single chain; MRC/DUAL tore the picture (ANT2 alone 2 errors/40 s vs DUAL 45) */
    u32 last_tuned_nf = 0u;
    s32 cur_dbm  = -105;
    u32 frames   = 0u;
    u32 hsync    = 0u;
    load_analog_conf(&cur_band, &cur_ch, &cur_freq, &cur_ant);
    PUBLISH_TUNED_CH();
    write_analog_status(0, cur_dbm, 0u, 0u);
    g_pipe_t_start = t_start;
    int pipe_pending_reset = 0;
#ifdef N3_FOUR
    u32 four_mhz = 0;
    u64 four_retry_us = 0ULL;
    int four_wide = 0;
#endif
    u64 last_recov_us = 0ULL;
    u32 recov_fast_tries = 0u;
    u32 dead_streak = 0u; /* stream failures since the last good epoch (radio alive but not streaming) */
    u32 dup_streak = 0u;
    u32 dup_fix_tries = 0u;
    u32 dup_rerolls = 0u;     /* CP DUAL: radio resets spent re-rolling the DMA format (dup=1 -> 0) */
    int dup_reroll_now = 0;
    u32 wide_trouble = 0u;   /* 20 MHz epochs in a row that were not clean, weighted */
    u32 lock_rerolls = 0u;   /* bring-ups repeated because the tune did not lock (N3) */
    u32 lock_tries = 0u;     /* > 0: the tune has not locked yet, retried from the stream loop */
    u64 lock_try_us = 0ULL;
    u64 last_dup_fix_us = 0ULL;
    int p0_ok = (spawn_worker_thread(par_helper_0, g_par_stack[0] + sizeof(g_par_stack[0]), CLONE_THREAD_FLAGS) > 0);
    int p1_ok = (spawn_worker_thread(par_helper_1, g_par_stack[1] + sizeof(g_par_stack[1]), CLONE_THREAD_FLAGS) > 0);
    g_par_ok = (p0_ok && p1_ok) ? 1 : 0;
    int worker_ok = (spawn_worker_thread(demod_worker_main, g_worker_stack + sizeof(g_worker_stack), CLONE_THREAD_FLAGS) > 0);
    if (!worker_ok) err_str("s2_sdr_daemon: decode worker thread failed to start, analog shows static only\n");
    g_dvr_thread_ok = (spawn_worker_thread(dvr_worker_main, g_dvr_stack + sizeof(g_dvr_stack), CLONE_THREAD_FLAGS) > 0);
    __atomic_store_n(&g_aux_ok,
                     spawn_worker_thread(aux_worker_main, g_aux_stack + sizeof(g_aux_stack), CLONE_THREAD_FLAGS) > 0,
                     __ATOMIC_RELEASE);

    for (;;) {
        if (cur_mode != 1 || fd >= 0) __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
        /* 1. Check /data/local/tmp/odji/menu.cmd (from native "ODJI" sidebar entry via mod_menu_inject) */
        {
            char mbuf[64];
            s64 mfd = sys_open(PATH_MENU_CMD, O_RDONLY, 0);
            if (mfd >= 0) {
                s64 mn = sys_read((int)mfd, mbuf, sizeof(mbuf) - 1);
                sys_close((int)mfd);
                sys_unlink(PATH_MENU_CMD);
                if (mn > 0) {
                    mbuf[mn] = 0;
                    if (starts_with(mbuf, "analog") || starts_with(mbuf, "open")) {
                        s64 tfd = sys_open(PATH_ANALOG_ON, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                        if (tfd >= 0) sys_close((int)tfd);
                    } else if (starts_with(mbuf, "close")) {
                        sys_unlink(PATH_ANALOG_ON);
                    } else if (starts_with(mbuf, "status")) {
                        write_analog_status(cur_mode && cur_dbm > LINK_DBM, cur_dbm, frames,
                                            (u32)((now_us() - t_start) / 1000000ULL));
                    }
                }
            }
        }

        if (g_dump_buf && g_dump_len >= g_dump_cap) {
            /* Full: header {"BBD1", ver, data_len, ring pos of byte 0, n_events, vmode, ntsc, 0},
             * then n_events x {ring pos, M7 status (0xffffffff = worker epoch reset), t_us}, then data. */
            u32 hdr[10] = { 0x31444242u, 1u, (u32)g_dump_len, (u32)(g_dump_len >> 32),
                            (u32)g_dump_wr0, (u32)(g_dump_wr0 >> 32), g_dump_nev,
                            (u32)g_video_mode, (u32)g_locked_ntsc, 0u };
            s64 dfd = sys_open(PATH_BBDUMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (dfd >= 0) {
                dvr_write_all((int)dfd, hdr, sizeof(hdr));
                dvr_write_all((int)dfd, g_dump_ev, (size_t)g_dump_nev * 24u);
                dvr_write_all((int)dfd, g_dump_buf, (size_t)g_dump_len);
                sys_close((int)dfd);
            }
            sys_munmap(g_dump_buf, (size_t)g_dump_cap);
            g_dump_buf = NULL;
            out_str(dfd >= 0 ? "[bbdump] saved " PATH_BBDUMP "\n" : "[bbdump] open failed\n");
        }

        /* 2. Check /data/local/tmp/odji/analog.cmd for new complete lines (sdr_command_reader.h) */
        {
            static char cbuf[16384];
            s64 cfd = sys_open(PATH_ANALOG_CMD, O_RDONLY, 0);
            if (cfd >= 0) {
                s64 cn = sdr_cmd_read((int)cfd, &cmd_cur, cbuf, sizeof(cbuf));
                sys_close((int)cfd);
                if (cn > 0) {
                    char *line = cbuf;
                    while (*line) {
                        char *nl = line;
                        while (*nl && *nl != '\n' && *nl != '\r') nl++;
                        char saved = *nl;
                        *nl = 0;
#ifdef N3_FOUR
                        /* Avoid a settings-induced receiver restart during an active clip. */
                        if (four_owned && (g_dvr_want || g_dvr_recording) &&
                            (starts_with(line, "set-gain ") || starts_with(line, "set-finetune ") ||
                             starts_with(line, "set-vmode ") || starts_with(line, "set-rxbw ") ||
                             starts_with(line, "set-cp ") || starts_with(line, "set-mode analog")))
                            goto next_command;
#endif
#ifdef N3_AVATAR
                        if (g_avatar < 0) goto next_command;
                        if (streq(line, "avatar-start")) {
                            if (!cur_mode && fd < 0 && line == cbuf && saved && !nl[1])
                                avatar_session(&cmd_cur, t_start, frames);
                        } else
#endif
#ifdef N3_HDZERO_IQP
                        if (streq(line, "hdzero-live") || streq(line, "hdzero-continuous") || streq(line, "hdzero-start")) {
                            if (cur_mode == 0 && fd < 0 && line == cbuf && saved && !nl[1])
                                hdz_live(&cmd_cur, t_start, frames, !streq(line, "hdzero-live"), streq(line, "hdzero-start"));
                        } else
#endif
                        if (starts_with(line, "set-mode analog")) {
                            /* Parse "set-mode analog [band X ch N freq FFFF] [nf 0xXXXX]" */
                            int had_freq = 0;
                            const u32 old_band = cur_band, old_ch = cur_ch, old_freq = cur_freq;
                            const char *fp = line;
                            while (*fp && !starts_with(fp, "freq ")) fp++;
                            if (starts_with(fp, "freq ")) { cur_freq = (u32)parse_dec(fp + 5); had_freq = 1; }
                            const char *bp = line;
                            while (*bp && !starts_with(bp, "band ")) bp++;
                            if (starts_with(bp, "band ")) {
                                for (u32 bi = 0; bi < 11u; bi++)
                                    if (BAND_NAMES[bi][0] == bp[5]) cur_band = bi;
                            }
                            const char *cp = line;
                            while (*cp && !starts_with(cp, "ch ")) cp++;
                            if (starts_with(cp, "ch ")) cur_ch = (u32)parse_dec(cp + 3);
                            const char *np = line;
                            while (*np && !starts_with(np, "nf ")) np++;
                            g_nf_override = starts_with(np, "nf ") ? parse_hex(np + 3) : 0u;
                            if (!had_freq && !g_nf_override) {
                                /* Reload saved band/channel/aspect/antenna from analog.conf (e.g. Switch Aircraft) */
                                load_analog_conf(&cur_band, &cur_ch, &cur_freq, &cur_ant);
                            }

                            /* Untunable channel (mhz_to_nf == 0): keep the previous one */
                            if (!g_nf_override && !mhz_to_nf(cur_freq)) { cur_band = old_band; cur_ch = old_ch; cur_freq = old_freq; }
                            PUBLISH_TUNED_CH();  /* status/menu reflect the requested channel even during recovery */
#ifdef N3_FOUR
                            /* Process the whole command batch before choosing the USB owner. */
                            if (four_owned || (cur_ant == 9u && !__atomic_load_n(&g_four_fallback, __ATOMIC_ACQUIRE))) {
                                if (!cur_mode) sys_unlink(PATH_ANALOG_ON);
                                cur_mode = 1;
                                goto next_command;
                            }
#endif
                            if (g_seize_on && cur_mode == 1 && fd >= 0) {
                                /* The seize fix parks the stock search: a new channel needs a radio reset. */
                                u32 want = g_nf_override ? g_nf_override : mhz_to_nf(cur_freq);
                                if (want && !g_nf_override && g_finetune_nf != 0) {
                                    u32 fw = (u32)((s32)want + g_finetune_nf);
                                    if (fw >= 0x08ecu && fw <= 0x0adfu) want = fw;
                                }
                                if (want != last_tuned_nf) seize_reload(&fd);
                            }
                            int was_analog = (cur_mode == 1);
                            int fresh = !was_analog || fd < 0; /* radio not yet set up for this mode */
                            g_start_us = fresh ? now_us() : 0ULL;
                            g_start_frames = g_pipe_frames;
                            /* Already analog with a live fd (menu Apply): skip the probe, its 100 ms drain
                             * laps the warm ring. The stream loop detects a dead link. */
                            if (!fresh || ensure_analog_rf(&fd) == 0) {
                                u32 rb = 0, tres[2] = {0};
                                /* Already analog (menu apply re-sends this line): SET_BW stops the
                                 * warm DMA on the M7, a sample gap the worker is never told about. */
                                if (fresh) rx_bw_apply(fd);
                                (void)rb;
                                /* On fresh Switch-Aircraft / Analog entry without explicit freq,
                                 * check if current channel has carrier; if empty, auto-lock R1-R8 (~0.35s)! */
                                if (!was_analog && !had_freq && !g_nf_override) {
                                    const u32 cur_nf = mhz_to_nf(cur_freq);
                                    if (!cur_nf || scan_level(fd, cur_nf) < 1000u) {
                                        quick_scan_raceband(fd, &cur_band, &cur_ch, &cur_freq);
                                        PUBLISH_TUNED_CH();
                                    }
                                }
                                u32 nf = g_nf_override ? g_nf_override : mhz_to_nf(cur_freq);
                                if (nf && !g_nf_override && g_finetune_nf != 0) {
                                    u32 fnf = (u32)((s32)nf + g_finetune_nf);
                                    if (fnf >= 0x08ecu && fnf <= 0x0adfu) nf = fnf;
                                }
                                if (nf) {
                                    if (fresh || nf != last_tuned_nf) {
                                        if (!was_analog) g_wide_bad = 0u;
                                        int trc = s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                        if (fresh) {
                                            dup_streak = 0u;
                                            dup_fix_tries = 0u;
                                            dup_rerolls = 0u;
                                            dead_streak = 0u;
                                            g_dual_fallback = g_dual_crashed;
                                            if (g_rf_gain_mode != 0 && g_rf_gain_idx >= 0 && g_rf_gain_idx <= 13 && g_rf_gain_idx != 12) {
                                                apply_rf_gain_idx(fd, g_rf_gain_idx);
                                            }
                                        }
                                        last_tuned_nf = nf;
                                        if (trc == 0) seize_apply(fd, tres[0], nf);
                                        /* Zero-seize stub: the stock search is NOT parked, so the first tune after a
                                         * setup can miss (CUR_NF stays 0x0a00; stream then starts in the dup=1 /
                                         * single-antenna fallback at ~-95 dB). A plain retune locks it (what a channel
                                         * hop does), so repeat it, now that the stub is known to be active. */
                                        if (fresh && trc == 0 && g_seize_stub && tres[0] != nf) {
                                            /* A tune to the frequency it already reports is ignored, so go to a channel
                                             * ~37 MHz away and come back, as a channel hop does. */
                                            const u32 alt = (nf >= 0x0910u) ? nf - 37u : nf + 37u;
                                            for (u32 rt = 0u; rt < 3u && trc == 0 && tres[0] != nf; rt++) {
                                                sleep_ms(250u);
                                                trc = s2_cmd(fd, CMD_TUNE_5G, alt, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                                sleep_ms(250u);
                                                if (trc == 0) trc = s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                            }
                                            out_str(tres[0] == nf ? "[seize] stub: retune after setup locked\n"
                                                                  : "[seize] stub: retune after setup did not lock\n");
                                        }
                                        /* N3: after about every second bring-up none of the tunes above takes (CUR_NF stays
                                         * 0x0a00, 88 MHz off R1: -95 dBm and a snowy picture; bench 2026-12-17, 6 of 11).
                                         * The stream loop tries again (lock_tries). */
                                        if (fresh) lock_rerolls = 0u;
                                        lock_tries = (fresh && trc == 0 && g_n3_0900 && tres[0] != nf) ? 1u : 0u;
                                        lock_try_us = now_us();
                                        start_mark("tuned");
                                        n3_ch0_gain_apply(fd);
                                        if (trc != 0) {
                                            /* Not sent (s2_cmd first reads a queued epoch; that read
                                             * failed): the link state is unknown. Recovery re-opens
                                             * and tunes to last_tuned_nf. */
                                            close_sparrow2_bulk10(fd);
                                            fd = -1;
                                            g_usb_2k_framing = 0;
                                        }
                                        pipe_pending_reset = 1;
                                        g_ant_probe_idx = 0u;
                                        g_ant_probe_rem = (cur_ant == 0u) ? 1u : 0u;
                                        g_probe_gap_us = 2500000ULL;
                                        mset(g_psd_peak, 0, sizeof(g_psd_peak));
                                    }
                                    cur_mode = 1;
                                    /* Only auto-close menu on fresh Digital -> Analog transition; keep open when tuning! */
                                    if (!was_analog) {
                                        sys_unlink(PATH_ANALOG_ON);
                                    }
                                    write_analog_status(0, cur_dbm, frames, (u32)((now_us() - t_start) / 1000000ULL));
                                    char smsg[96], *sp = smsg;
                                    sp = buf_str(sp, "s2_sdr_daemon: analog RX streaming active on ");
                                    sp = buf_str(sp, BAND_NAMES[cur_band]); sp = buf_u64(sp, cur_ch);
                                    sp = buf_str(sp, " "); sp = buf_u64(sp, cur_freq);
                                    sp = buf_str(sp, "MHz (nf=0x"); sp = buf_hex16(sp, nf);
                                    sp = buf_str(sp, ")\n");
                                    out_str(smsg);
                                }
                            } else {
                                cur_mode = 0;
                                __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
                                write_analog_status(0, -110, frames, (u32)((now_us() - t_start) / 1000000ULL));
                            }
                        } else if (starts_with(line, "set-mode digital")) {
                            __atomic_store_n(&g_dvr_want, 0, __ATOMIC_RELEASE);
                            for (int dw = 0; dw < 30 && __atomic_load_n(&g_dvr_recording, __ATOMIC_ACQUIRE); dw++)
                                sleep_ms(20);
                            int was_active = (cur_mode != 0 || g_rf_hooked != 0);
                            cur_mode = 0;
                            __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
                            last_tuned_nf = 0u;
                            dup_streak = 0u;
                            dup_fix_tries = 0u;
                            dup_rerolls = 0u;
                            dead_streak = 0u;
                            g_dual_fallback = g_dual_crashed;
                            pipe_drain();
                            g_cv_inited = 0;
                            g_nf_override = 0u;
                            g_rf_gain_idx = 12;
                            g_agc_hi_streak = 0u;
                            g_agc_low_streak = 0u;
#ifdef N3_FOUR
                            if (four_owned) {
                                sys_unlink(PATH_ANALOG_ON);
                                if (four_leave(0) == 0) was_active = 0; /* already back on stock */
                                __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
                            }
                            __atomic_store_n(&g_four_fallback, 0u, __ATOMIC_RELEASE);
                            __atomic_store_n(&g_st_valid, 0u, __ATOMIC_RELEASE);
#endif
                            if (was_active) {
                                revert_to_stock_digital(&fd);
                            } else {
                                shm_close_digital();
                            }
                            write_analog_status(0, -110, frames, (u32)((now_us() - t_start) / 1000000ULL));
                        } else if (scan_allowed(line, cur_mode)) {
#ifdef N3_FOUR
                            if (four_owned) {
                                if (g_dvr_recording || g_dvr_want) goto next_command;
                                four_leave(0);
                                last_tuned_nf = 0;
                                pipe_pending_reset = 1;
                            }
#endif
                            const int spectrum = starts_with(line, "spectrum ");
                            const int starting = starts_with(line, "find-start ");
                            if (starting) load_analog_conf(&cur_band, &cur_ch, &cur_freq, &cur_ant);
                            seize_reload(&fd); /* a band scan retunes: needs the stock search back */
                            if (ensure_analog_rf(&fd) == 0) {
                                if (g_slot2) n3_scan_slot(fd, 0u);   /* the scan judges levels at 10 MHz */
                                pipe_drain();
                                if (g_rf_gain_mode == 0 && g_rf_gain_idx != 12) {
                                    apply_rf_gain_idx(fd, 12); /* full sensitivity during band scan */
                                }
                                sys_unlink(PATH_ANALOG_ON);
                                int do_all = starts_with(line + (spectrum ? 9 : starting ? 11 : 7), "all");
                                u32 bb = cur_band, bc = cur_ch > 0 ? cur_ch - 1u : 0u;
                                u32 found = 0;
                                if (!saved || !sdr_cmd_has_digital(nl + 1)) {
                                    if (spectrum) run_spectrum(fd, do_all, cmd_cur.offset);
                                    else found = run_live_scan(fd, do_all, &bb, &bc, &cur_dbm);
                                }
                                /* Flush stale stick presses queued during scan, while honoring any
                                 * set-mode digital request that arrived before or during the scan. */
                                int want_digital = (saved && sdr_cmd_has_digital(nl + 1)) ? 1 : 0;
                                s64 ffd = sys_open(PATH_ANALOG_CMD, O_RDONLY, 0);
                                if (ffd >= 0) {
                                    char fbuf[4096];
                                    for (int fk = 0; fk < 8; fk++) {
                                        s64 fn = sdr_cmd_read((int)ffd, &cmd_cur, fbuf, sizeof(fbuf));
                                        if (fn <= 0) break;
                                        if (sdr_cmd_has_digital(fbuf)) want_digital = 1;
                                    }
                                    sdr_cmd_tail((int)ffd, &cmd_cur);
                                    sys_close((int)ffd);
                                }
                                if (want_digital) {
                                    __atomic_store_n(&g_dvr_want, 0, __ATOMIC_RELEASE);
                                    cur_mode = 0;
                                    __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
                                    last_tuned_nf = 0u;
                                    dup_streak = 0u;
                                    dup_fix_tries = 0u;
                                    dup_rerolls = 0u;
                                    dead_streak = 0u;
                                    g_dual_fallback = g_dual_crashed;
                                    pipe_drain();
                                    g_cv_inited = 0;
                                    g_nf_override = 0u;
                                    g_rf_gain_idx = 12;
                                    g_agc_hi_streak = 0u;
                                    g_agc_low_streak = 0u;
                                    revert_to_stock_digital(&fd);
                                    write_analog_status(0, -110, frames, (u32)((now_us() - t_start) / 1000000ULL));
                                    break;
                                }
                                if (found) { cur_band = bb; cur_ch = bc + 1u; cur_freq = BAND_FREQ[bb][bc]; }
                                PUBLISH_TUNED_CH();
                                if (!spectrum) {
                                    g_nf_override = 0u;
                                    g_finetune_nf = 0;
                                }
                                /* A sweep must return even to a manually fine-tuned channel. */
                                u32 nf = spectrum && last_tuned_nf ? last_tuned_nf : mhz_to_nf(cur_freq);
                                if (nf) {
                                    u32 tres[2] = {0};
                                    s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                    rx_bw_apply(fd);
                                    s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                    last_tuned_nf = nf;
                                    seize_apply(fd, tres[0], nf);
                                    n3_ch0_gain_apply(fd);
                                    dup_streak = 0u;
                                    dup_fix_tries = 0u;
                                    dup_rerolls = 0u;
                                    g_dual_fallback = g_dual_crashed;
                                    pipe_pending_reset = 1;
                                    g_ant_probe_idx = 0u;
                                    g_ant_probe_rem = (cur_ant == 0u) ? 1u : 0u;
                                    g_probe_gap_us = 2500000ULL;
                                }
                                cur_mode = 1;
                                break;
                            }
                        } else if (starts_with(line, "set-antenna ")) {
                            const char *av = line + 12;
                            const u32 prev_ant = cur_ant;
#ifdef N3_FOUR
                            if (streq(av, "four") || streq(av, "9")) {
                                if (prev_ant != 9u && (g_dvr_want || g_dvr_recording || read_soc_temp_c() >= N3_HOT_C))
                                    goto next_command;
                                cur_ant = 9u;
                                __atomic_store_n(&g_cp_want, 1u, __ATOMIC_RELEASE);
                            } else
#endif
                            if (starts_with(av, "auto"))        cur_ant = 0u;
                            else if (starts_with(av, "ant2"))   cur_ant = 1u;
                            else if (starts_with(av, "ant3"))   cur_ant = 2u;
                            else if (starts_with(av, "rx0"))    cur_ant = 3u;
                            else if (starts_with(av, "rx1"))    cur_ant = 4u;
                            else if (starts_with(av, "dual")) {
                                __atomic_store_n(&g_cp_want, 1u, __ATOMIC_RELEASE);
                                cur_ant = 5u; /* clean 0x0c ANT2+ANT3 MRC on CP */
                            }
                            else if (starts_with(av, "hybrid")) cur_ant = 6u; /* DUAL when weak, best single when strong */
                            else {
                                s32 v = parse_dec(av);
                                if (v == 5) {   /* menu "DUAL": DUAL 2+3 needs the CP (the M7 cannot keep up), so it turns the CP on */
                                    __atomic_store_n(&g_cp_want, 1u, __ATOMIC_RELEASE);
                                    cur_ant = 5u;
                                } else if (v >= 0 && v <= 8) cur_ant = (v >= 5) ? 0u : (u32)v;
                            }
                            /* The menu re-sends this on every apply: only an actual change may
                             * clear the DUAL fallback or re-arm the AUTO probe (a cold DMA restart). */
                            if (cur_ant != prev_ant) {
#ifdef N3_FOUR
                                if (prev_ant == 9u && four_owned && (g_dvr_want || g_dvr_recording)) {
                                    cur_ant = prev_ant;
                                    goto next_command;
                                }
                                __atomic_store_n(&g_four_fallback, 0u, __ATOMIC_RELEASE);
#endif
                                g_dual_fallback = 0;
                                g_dual_crashed = 0;
                                g_wide_bad = 0u;
                                if (cur_ant == 0u) {
                                    g_ant_probe_idx = 0u;
                                    g_ant_probe_rem = 1u;
                                }
                            }
                        } else if (starts_with(line, "set-gain ")) {
                            int gidx = -1;
                            if (sdr_gain_parse(line + 9, &gidx)) {
                                if (gidx < 0) {
                                    g_rf_gain_mode = 0;
                                    g_agc_hi_streak = 0u;
                                    g_agc_low_streak = 0u;
                                } else {
                                    g_rf_gain_mode = 100 + gidx;
#ifdef N3_FOUR
                                    if (cur_ant == 9u) four_fall_back("manual gain");
#endif
                                    /* Menu Apply re-sends this: an unchanged gain must not reseed DC/envelope. */
                                    if (g_rf_gain_idx != gidx) request_rf_gain_idx(fd, gidx, cur_mode == 1 && fd >= 0);
                                }
                            }
                        } else if (starts_with(line, "set-finetune ")) {
                            s32 ft = parse_dec(line + 13);
                            if (ft < -3) ft = -3; /* the menu's range, 1 nf = 1 MHz */
                            if (ft >  3) ft =  3;
                            g_finetune_nf = ft;
#ifdef N3_FOUR
                            if (cur_ant == 9u && ft) four_fall_back("fine tuning");
#endif
                            if (cur_mode == 1 && fd >= 0 && !g_nf_override) {
                                u32 nf = mhz_to_nf(cur_freq);
                                u32 fnf = (u32)((s32)nf + g_finetune_nf);
                                if (fnf >= 0x08ecu && fnf <= 0x0adfu && fnf != last_tuned_nf && g_seize_on) {
                                    /* Seize fix parks the stock search: reset; recovery tunes fnf. */
                                    last_tuned_nf = fnf;
                                    pipe_pending_reset = 1;
                                    seize_reload(&fd);
                                } else if (fnf >= 0x08ecu && fnf <= 0x0adfu && fnf != last_tuned_nf) {
                                    u32 tres[2] = {0};
                                    int trc = s2_cmd(fd, CMD_TUNE_5G, fnf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                    last_tuned_nf = fnf;
                                    pipe_pending_reset = 1;
                                    if (trc != 0) { /* link state unknown: recovery re-tunes to last_tuned_nf */
                                        close_sparrow2_bulk10(fd);
                                        fd = -1;
                                        g_usb_2k_framing = 0;
                                    }
                                }
                            }
                        } else if (starts_with(line, "set-aspect ")) {
                            const char *av = line + 11;
                            if (starts_with(av, "16")) g_aspect_16_9 = 1;
                            else if (starts_with(av, "4")) g_aspect_16_9 = 0;
                            else {
                                int v = parse_dec(av);
                                g_aspect_16_9 = (v == 1 || v == 2) ? 1 : 0;
                            }
                        } else if (starts_with(line, "set-banner ")) {
                            const char *bv = line + 11;
                            int on;
                            if (starts_with(bv, "off") || starts_with(bv, "hide")) on = 0;
                            else if (starts_with(bv, "on") || starts_with(bv, "show")) on = 1;
                            else on = parse_dec(bv) ? 1 : 0;
                            __atomic_store_n(&g_show_banner, on, __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-hud-cfg ")) {
                            const char *p = line + 12;
                            int vals[5] = { 1, 0, 0, 1, 0 };
                            for (int k = 0; k < 5; k++) {
                                while (*p == ' ') p++;
                                if (!*p) break;
                                vals[k] = parse_dec(p);
                                while (*p && *p != ' ') p++;
                            }
                            if (vals[0] < 0 || vals[0] > 2) vals[0] = 1;
                            vals[1] = vals[1] ? 1 : 0;
                            if (vals[2] < 0 || vals[2] > 3) vals[2] = 0;
                            if (vals[3] < 0 || vals[3] > 3) vals[3] = 1;
                            if (vals[4] < 0 || vals[4] > 7) vals[4] = 0;
                            __atomic_store_n(&g_hud_side,   vals[0], __ATOMIC_RELAXED);
                            __atomic_store_n(&g_hud_layout, vals[1], __ATOMIC_RELAXED);
                            __atomic_store_n(&g_hud_font,   vals[2], __ATOMIC_RELAXED);
                            __atomic_store_n(&g_hud_size,   vals[3], __ATOMIC_RELAXED);
                            __atomic_store_n(&g_hud_color,  vals[4], __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-ant-hud ")) {
                            const char *hv = line + 12;
                            if (starts_with(hv, "off")) {
                                __atomic_store_n(&g_hud_side, 0, __ATOMIC_RELAXED);
                            } else if (starts_with(hv, "bottom") || starts_with(hv, "g3")) {
                                __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED);
                                __atomic_store_n(&g_hud_layout, 0, __ATOMIC_RELAXED);
                            } else if (starts_with(hv, "left")) {
                                __atomic_store_n(&g_hud_side, 2, __ATOMIC_RELAXED);
                                __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED);
                            } else if (starts_with(hv, "right")) {
                                __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED);
                                __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED);
                            } else {
                                int h = parse_dec(hv);
                                if (h == 0)      { __atomic_store_n(&g_hud_side, 0, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 0, __ATOMIC_RELAXED); }
                                else if (h == 1) { __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 0, __ATOMIC_RELAXED); }
                                else if (h == 2) { __atomic_store_n(&g_hud_side, 2, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED); }
                                else if (h == 3) { __atomic_store_n(&g_hud_side, 1, __ATOMIC_RELAXED); __atomic_store_n(&g_hud_layout, 1, __ATOMIC_RELAXED); }
                            }
                        } else if (starts_with(line, "set-standard ")) {
                            g_std_override = parse_dec(line + 13);
                        } else if (starts_with(line, "set-vmode ")) {
                            const char *vv = line + 10;
                            if (starts_with(vv, "fast") || starts_with(vv, "bw")) g_video_mode = 1;
                            else if (starts_with(vv, "raw")) g_video_mode = 0;   /* v9 RAW CLR = QUALITY in v10 */
                            else if (starts_with(vv, "quality")) g_video_mode = 0;
                            else {
                                s32 vm = parse_dec(vv);
                                if (vm >= 0 && vm <= 2) g_video_mode = (vm == 1) ? 1 : 0;   /* 2 = v9 RAW CLR */
                            }
#ifdef N3_FOUR
                            if (cur_ant == 9u && g_video_mode == 1) four_fall_back("black and white");
#endif
                        } else if (starts_with(line, "set-deinterlace ")) {
                            const char *dv = line + 16;
                            if (starts_with(dv, "bob")) __atomic_store_n(&g_deinterlace, 0, __ATOMIC_RELAXED);
                            else if (starts_with(dv, "ela")) __atomic_store_n(&g_deinterlace, 1, __ATOMIC_RELAXED);
                            else if (starts_with(dv, "weave")) __atomic_store_n(&g_deinterlace, 2, __ATOMIC_RELAXED);
                            else if (starts_with(dv, "adaptive") || starts_with(dv, "auto") || starts_with(dv, "yadif")) __atomic_store_n(&g_deinterlace, 3, __ATOMIC_RELAXED);
                            else {
                                s32 dm = parse_dec(dv);
                                if (dm >= 0 && dm <= 3) __atomic_store_n(&g_deinterlace, dm, __ATOMIC_RELAXED);
                            }
                        } else if (starts_with(line, "set-nf ")) {
                            g_nf_override = parse_hex(line + 7);
                            if (cur_mode == 1 && fd >= 0 && g_nf_override && g_seize_on &&
                                g_nf_override != last_tuned_nf) {
                                last_tuned_nf = g_nf_override; /* recovery after the reset tunes it */
                                g_cv_inited = 0;
                                seize_reload(&fd);
                            } else if (cur_mode == 1 && fd >= 0 && g_nf_override) {
                                u32 tres[2] = {0};
                                s2_cmd(fd, CMD_TUNE_5G, g_nf_override, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                                g_cv_inited = 0;
                            }
                        } else if (starts_with(line, "set-invert ")) {
                            g_invert_fm = parse_dec(line + 11) ? 1 : 0;
                        } else if (starts_with(line, "set-scale ")) {
                            const char *sv = line + 10;
                            s32 sn = starts_with(sv, "full") ? 0 : (starts_with(sv, "native") ? 1 : (parse_dec(sv) ? 1 : 0));
                            __atomic_store_n(&g_scale_native, sn, __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-inlinegain ")) {
                            g_inline_gain = (parse_dec(line + 15) != 0) ? 1u : 0u;   /* A/B the gain-step stutter fix */
                        } else if (starts_with(line, "set-gapfill ")) {
                            g_gapfill = (parse_dec(line + 12) != 0) ? 1u : 0u;   /* next stream request */
                        } else if (starts_with(line, "set-rxbw ")) {
                            g_rx_bw20 = (parse_dec(line + 9) == 20) ? 1 : 0;   /* the stream loop changes the slot */
                            g_wide_bad = 0u;
                        } else if (starts_with(line, "set-ringlk ")) {
                            g_ring_lk = (parse_dec(line + 11) != 0) ? 1 : 0;   /* next stream request */
                        } else if (starts_with(line, "set-cp ")) {
                            u32 w = (parse_dec(line + 7) != 0) ? 1u : 0u;
                            if (w != __atomic_load_n(&g_cp_want, __ATOMIC_RELAXED)) {
                                __atomic_store_n(&g_cp_want, w, __ATOMIC_RELEASE);
                                pipe_pending_reset = 1;
                            }
                            char cb[96], *q = cb;
                            q = buf_str(q, "[cp] want=");   q = buf_u64(q, (u64)w);
                            q = buf_str(q, " ready=");      q = buf_u64(q, (u64)__atomic_load_n(&g_cp_ready, __ATOMIC_ACQUIRE));
                            q = buf_str(q, " active=");     q = buf_u64(q, (u64)cp_offload_active());
                            *q++ = '\n'; *q = 0;
                            out_str(cb);
                        } else if (starts_with(line, "set-cpdup ")) {
                            g_cp_dup_ok = (parse_dec(line + 10) != 0) ? 1u : 0u;
                        } else if (starts_with(line, "set-dsp ")) {
                            const char *dp = line + 8;
                            int rc_d = 0;
                            if (starts_with(dp, "reload")) {
                                if (fd >= 0 && g_rf_hooked) rc_d = dsp_boot_load(fd, 1);
                                pipe_pending_reset = 1;
                            } else {
                                u32 w = (parse_dec(dp) != 0) ? 1u : 0u;
                                if (w && fd >= 0 && g_rf_hooked && !__atomic_load_n(&g_dsp_ready, __ATOMIC_ACQUIRE))
                                    rc_d = dsp_boot_load(fd, 0);
                                if (w != __atomic_load_n(&g_dsp_want, __ATOMIC_RELAXED)) {
                                    __atomic_store_n(&g_dsp_want, w, __ATOMIC_RELEASE);
                                    pipe_pending_reset = 1;
                                }
                            }
                            char db[128], *q = db;
                            q = buf_str(q, "[dsp] want=");   q = buf_u64(q, (u64)__atomic_load_n(&g_dsp_want, __ATOMIC_ACQUIRE));
                            q = buf_str(q, " ready=");       q = buf_u64(q, (u64)__atomic_load_n(&g_dsp_ready, __ATOMIC_ACQUIRE));
                            q = buf_str(q, " active=");      q = buf_u64(q, (u64)dsp_offload_active());
                            q = buf_str(q, " rc=");          if (rc_d < 0) { *q++ = '-'; q = buf_u64(q, (u64)(-rc_d)); } else q = buf_u64(q, (u64)rc_d);
                            *q++ = '\n'; *q = 0;
                            out_str(db);
                        } else if (starts_with(line, "dsp-stat")) {
                            u32 ds[16] = {0};
                            if (fd >= 0 && g_rf_hooked &&
                                s2_cmd(fd, CMD_R32, DSP_CTRL_ADDR, 16u, 0, 0, &rsp, ds, sizeof(ds), 1000) == 0 && rsp.len >= 64u) {
                                char db[256], *q = db;
                                q = buf_str(q, "[dsp-stat] magic=0x"); q = buf_hex16(q, ds[0] >> 16); q = buf_hex16(q, ds[0]);
                                q = buf_str(q, " bld=0x"); q = buf_hex16(q, ds[1] >> 16); q = buf_hex16(q, ds[1]);
                                q = buf_str(q, " hb=");    q = buf_u64(q, (u64)ds[2]);
                                q = buf_str(q, " req=");   q = buf_u64(q, (u64)ds[3]);
                                q = buf_str(q, " done=");  q = buf_u64(q, (u64)ds[4]);
                                q = buf_str(q, " jobs=");  q = buf_u64(q, (u64)ds[14]);
                                q = buf_str(q, " stat=0x"); q = buf_hex16(q, ds[15] >> 16); q = buf_hex16(q, ds[15]);
                                *q++ = '\n'; *q = 0;
                                out_str(db);
                            }
                        } else if (starts_with(line, "set-dcfit ")) {
                            g_dcfit = (parse_dec(line + 10) != 0) ? 1u : 0u;   /* next stream request */
                        } else if (starts_with(line, "set-ntsc-vflip ")) {
                            g_ntsc_vflip = parse_dec(line + 15) ? 1 : 0;
                        } else if (starts_with(line, "set-fp16 ")) {
                            g_fp16_on = parse_dec(line + 9) ? 1 : 0;
                        } else if (starts_with(line, "set-preset ")) {
                            int p = parse_dec(line + 11);
                            if (p >= N3_CUSTOM && p <= N3_RESCUE)
                                __atomic_store_n(&g_picture_preset, p, __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-tnr ")) {
                            __atomic_store_n(&g_temporal, parse_dec(line + 8) != 0, __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-clickmed ")) {
                            const char *cp = line + 13;
                            int width;
                            if (starts_with(cp, "off")) width = 0;
                            else if (starts_with(cp, "auto")) {
                                width = -1;
                                cp += 4;
                                while (*cp == ' ') cp++;
                                if (*cp >= '0' && *cp <= '9') {
                                    __atomic_store_n(&g_cm_t3, parse_dec(cp), __ATOMIC_RELAXED);
                                    while (*cp >= '0' && *cp <= '9') cp++;
                                    while (*cp == ' ') cp++;
                                    if (*cp >= '0' && *cp <= '9') __atomic_store_n(&g_cm_t5, parse_dec(cp), __ATOMIC_RELAXED);
                                }
                            } else {
                                s32 m = parse_dec(cp);
                                width = (m == 3 || m == 5) ? m : 0;
                            }
                            __atomic_store_n(&g_click_med, width, __ATOMIC_RELAXED);
                            char cb[96], *q = cb;
                            q = buf_str(q, "[clickmed] mode=");
                            if (g_click_med < 0) q = buf_str(q, "auto");
                            else q = buf_u64(q, (u64)g_click_med);
                            q = buf_str(q, " t3="); q = buf_u64(q, (u64)g_cm_t3);
                            q = buf_str(q, " t5="); q = buf_u64(q, (u64)g_cm_t5);
                            q = buf_str(q, "\n"); *q = 0;
                            out_str(cb);
                        } else if (starts_with(line, "set-sharp ")) {
                            s32 sp = parse_dec(line + 10);
                            g_sharp_pct = sp < 0 ? 0 : sp > 200 ? 200 : sp;
                            if (g_cv_inited) cvbs_set_sharp(g_cv, g_sharp_pct);
                        } else if (starts_with(line, "set-nzhide ")) {
                            __atomic_store_n(&g_nzhide, parse_dec(line + 11) != 0, __ATOMIC_RELAXED);
                        } else if (starts_with(line, "set-sat ")) {
                            s32 sp = parse_dec(line + 8);
                            g_sat_pct = sp < 0 ? 0 : sp > 200 ? 200 : sp;
                        } else if (starts_with(line, "record-toggle")) {
                            int nw = __atomic_load_n(&g_dvr_want, __ATOMIC_ACQUIRE) ? 0 : 1;
                            if (nw && cur_mode != 1) nw = 0; /* only record active analog feed */
                            __atomic_store_n(&g_dvr_want, nw, __ATOMIC_RELEASE);
                            write_analog_status(cur_mode && cur_dbm > LINK_DBM, cur_dbm, frames,
                                                (u32)((now_us() - t_start) / 1000000ULL));
                        } else if (starts_with(line, "record-start")) {
                            if (cur_mode == 1) __atomic_store_n(&g_dvr_want, 1, __ATOMIC_RELEASE);
                        } else if (starts_with(line, "record-stop")) {
                            __atomic_store_n(&g_dvr_want, 0, __ATOMIC_RELEASE);
                        } else if (starts_with(line, "bbdump ")) {
#ifdef N3_FOUR
                            if (four_owned || cur_ant == 9u) goto next_command;
#endif
                            u64 mib = (u64)parse_dec(line + 7);
                            if (!g_dump_buf && mib >= 1u && mib <= 64u) {
                                void *m = sys_mmap(NULL, (size_t)(mib << 20), PROT_READ | PROT_WRITE,
                                                   0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
                                if (m != (void *)-1) {
                                    g_dump_nev = 0u;
                                    g_dump_len = 0ULL;
                                    g_dump_cap = mib << 20;
                                    g_dump_buf = (u8 *)m;
                                    out_str("[bbdump] capturing\n");
                                }
                            }
                        } else if (starts_with(line, "failstream ")) {
                            s32 nf2 = parse_dec(line + 11);
                            g_fail_stream = (nf2 > 0 && nf2 < 100) ? (u32)nf2 : 0u;
                        } else if (starts_with(line, "set-ch0gain ")) {
                            /* "set-ch0gain stock" (0x48/0x47, as tuned) or "set-ch0gain 2827" (r25 r2d, hex) */
                            const char *ap = line + 12;
                            g_ch0_gain = starts_with(ap, "stock") ? 0x4847u : (parse_hex(ap) & 0xffffu);
                            if (cur_mode == 1) n3_ch0_gain_apply(fd);
                        } else if (starts_with(line, "set-ch0guard ")) {
                            g_ch0_guard_on = (parse_dec(line + 13) != 0) ? 1 : 0;
                            g_tpl_n = -1;
                        } else if (starts_with(line, "set-ch0agc ")) {
                            /* "set-ch0agc on|off [pk_hi pk_lo]" (decimal) */
                            const char *ap = line + 11;
                            g_ch0_agc = starts_with(ap, "on") ? 1 : 0;
                            while (*ap && *ap != ' ') ap++;
                            while (*ap == ' ') ap++;
                            if (*ap) {
                                s32 h = parse_dec(ap);
                                while (*ap && *ap != ' ') ap++;
                                while (*ap == ' ') ap++;
                                s32 l = *ap ? parse_dec(ap) : -1;
                                if (h > 0 && l > 0 && l < h) { g_ch0_agc_pk_hi = (u32)h; g_ch0_agc_pk_lo = (u32)l; }
                            }
                            if (!g_ch0_agc && g_ch0_top >= 0 && cur_mode == 1 && fd >= 0) n3_ch0_set_idx(fd, g_ch0_top);
                            char b[96], *q = b;
                            q = buf_str(q, "[ch0agc] "); q = buf_str(q, g_ch0_agc ? "on" : "off");
                            q = buf_str(q, " hi "); q = buf_u64(q, g_ch0_agc_pk_hi);
                            q = buf_str(q, " lo "); q = buf_u64(q, g_ch0_agc_pk_lo); q = buf_str(q, "\n"); *q = 0;
                            out_str(b);
                        } else if (starts_with(line, "w32 ")) {
                            /* Debug: "w32 <hexaddr> <hexval>" (live radio patch experiments) */
                            const char *ap = line + 4;
                            u32 waddr = parse_hex(ap), wrb = 0u;
                            while (*ap && *ap != ' ') ap++;
                            while (*ap == ' ') ap++;
                            u32 wval = parse_hex(ap);
                            int wrc = (fd >= 0) ? s2_cmd(fd, CMD_W32, waddr, wval, 0, 0, &rsp, &wrb, 4u, 2000) : -1;
                            char wb[96], *wp = wb;
                            wp = buf_str(wp, "[w32] 0x"); wp = buf_hex16(wp, waddr >> 16); wp = buf_hex16(wp, waddr);
                            wp = buf_str(wp, " <- 0x");   wp = buf_hex16(wp, wval >> 16);  wp = buf_hex16(wp, wval);
                            wp = buf_str(wp, wrc == 0 ? " rb=0x" : " FAILED rb=0x");
                            wp = buf_hex16(wp, wrb >> 16); wp = buf_hex16(wp, wrb);
                            wp = buf_str(wp, "\n"); *wp = 0;
                            out_str(wb);
                        } else if (starts_with(line, "readmem ")) {
                            /* Debug: "readmem <hexaddr> <hexlen>" -> ODJI_DIR/mem_<hexaddr>.bin (radio address space).
                             * M7 CPU loads (CMD_R32, 2 KiB per command), so peripheral registers work too.
                             * Never the L1C ITCM (0x71000000): neither the CPU nor the USB DMA can reach it
                             * while L1C runs, and the radio dies (use sdr/sparrow2_lk_dump.py instead). */
                            const char *ap = line + 8;
                            u32 maddr = parse_hex(ap);
                            while (*ap && *ap != ' ') ap++;
                            while (*ap == ' ') ap++;
                            u32 mlen = (parse_hex(ap) + 3u) & ~3u, mdone = 0u;
                            if (maddr < 0x71200000u && maddr + mlen > 0x71000000u) mlen = 0u; /* L1C ITCM: kills the radio */
                            char mpath[96], *mp = mpath;
                            mp = buf_str(mp, ODJI_DIR "/mem_");
                            mp = buf_hex16(mp, maddr >> 16); mp = buf_hex16(mp, maddr);
                            mp = buf_str(mp, ".bin");
                            s64 mfd = (fd >= 0 && mlen > 0u && mlen <= 0x01000000u)
                                          ? sys_open(mpath, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
                            while (mfd >= 0 && mdone < mlen) {
                                u32 mc = mlen - mdone;
                                if (mc > 2048u) mc = 2048u;
                                if (s2_cmd(fd, CMD_R32, maddr + mdone, mc / 4u, 0, 0, &rsp, g_iq_buf, 2048u, 2000) != 0 ||
                                    rsp.len != mc) break;
                                dvr_write_all((int)mfd, g_iq_buf, mc);
                                mdone += mc;
                            }
                            if (mfd >= 0) sys_close((int)mfd);
                            char rb2[128], *rp = rb2;
                            rp = buf_str(rp, "[readmem] "); rp = buf_str(rp, mpath);
                            rp = buf_str(rp, " bytes="); rp = buf_u64(rp, mdone);
                            *rp++ = '\n';
                            sys_write(1, rb2, (size_t)(rp - rb2));
                        } else if (starts_with(line, "stalllog")) {
                            /* The hook's DMA stall log (g_diag, pinned at 0x61180000 by s2_ap_hook.ld) */
                            static u32 sl[8 + 16 * 16];
                            if (fd >= 0 && s2_cmd(fd, CMD_READ_MEM, 0x61180000u, sizeof(sl), 0, 0,
                                                  &rsp, sl, sizeof(sl), 3000) == 0 && rsp.len >= sizeof(sl)) {
                                char lb[256], *lp = lb;
                                lp = buf_str(lp, "[stall] events=");  lp = buf_u64(lp, sl[0]);
                                lp = buf_str(lp, " ctl_undone=");     lp = buf_u64(lp, sl[1]);
                                lp = buf_str(lp, " last_ctl=0x");     lp = buf_hex16(lp, sl[2] >> 16); lp = buf_hex16(lp, sl[2]);
                                lp = buf_str(lp, " progress_tick=");  lp = buf_u64(lp, sl[3]);
                                lp = buf_str(lp, " fills=");          lp = buf_u64(lp, sl[5]);
                                lp = buf_str(lp, " fill_out=");       lp = buf_u64(lp, sl[6]);
                                lp = buf_str(lp, " rate_q20=");       lp = buf_u64(lp, sl[7]);
                                *lp++ = '\n';
                                sys_write(1, lb, (size_t)(lp - lb));
                                for (u32 i = (sl[0] > 16u) ? sl[0] - 16u : 0u; i < sl[0]; i++) {
                                    const u32 *e = &sl[8u + (i & 15u) * 16u];
                                    static const char *const nm[3] = { " rxst=0x", " nf=0x", " ctl=0x" };
                                    lp = lb;
                                    lp = buf_str(lp, "[stall] tick=");  lp = buf_u64(lp, e[0]);
                                    lp = buf_str(lp, " ms=");           lp = buf_u64(lp, e[1]);
                                    for (u32 k = 0u; k < 3u; k++) {
                                        lp = buf_str(lp, nm[k]);
                                        lp = buf_hex16(lp, e[2u + k] >> 16); lp = buf_hex16(lp, e[2u + k]);
                                    }
                                    *lp++ = '\n';
                                    sys_write(1, lb, (size_t)(lp - lb));
                                }
                            }
                        } else if (starts_with(line, "capture")) {
                            u32 cmask = (line[7] == ' ') ? (parse_hex(line + 8) & 0x0fu) : 0x0cu;
                            if (cmask == 0u) cmask = 0x0cu;
                            if (fd >= 0 && s2_cmd(fd, CMD_IQ_CAPTURE, 0x00103100u, 0x000f0000u, cmask, 0xffffu,
                                       &rsp, g_iq_buf, sizeof(g_iq_buf), 5000) == 0) {
                                char cpath[96], *cp = cpath;
                                cp = buf_str(cp, ODJI_DIR "/capture_");
                                cp = buf_u64(cp, cur_freq);
                                cp = buf_str(cp, "MHz.iq");
                                write_file_atomic(ODJI_DIR "/capture.tmp", cpath, g_iq_buf, rsp.len);
                            }
                        }
#ifdef N3_FOUR
next_command:
#endif
                        if (!saved) break;
                        line = nl + 1;
                        while (*line == '\n' || *line == '\r') line++;
                    }
                }
            }
        }

#ifdef N3_FOUR
        if (cur_mode == 1 && (four_owned || (cur_ant == 9u && !__atomic_load_n(&g_four_fallback, __ATOMIC_ACQUIRE)))) {
            /* NULL: nothing in All four's way */
            const char *why = !worker_ok || g_dump_buf || g_nf_override ? "not possible now" :
                              cur_freq < N3_FOUR_MIN_MHZ || cur_freq > N3_FOUR_MAX_MHZ ? "channel out of range" :
                              !__atomic_load_n(&g_cp_want, __ATOMIC_ACQUIRE) ? "CP off" :
                              __atomic_load_n(&g_four_hot, __ATOMIC_ACQUIRE) ? "too hot" : NULL;
            int want = cur_ant == 9u && !__atomic_load_n(&g_four_fallback, __ATOMIC_ACQUIRE) && !why;
            if (want && (!four_owned || four_mhz != cur_freq || four_wide != g_rx_bw20)) {
                if (!four_owned && (g_dvr_want || g_dvr_recording)) why = "recording";
                else if (read_soc_temp_c() >= N3_HOT_C) why = "too hot";
                else {
                    four_mhz = cur_freq;
                    four_wide = g_rx_bw20;
                    __atomic_store_n(&g_four_restarts, 0u, __ATOMIC_RELAXED);
                    if (four_start(&fd, four_mhz, four_wide) < 0) why = n3_four_error();
                }
                want = !why;
            }
            int ready = want ? n3_four_poll() : -1;
            if (ready < 0 && want) {
                why = n3_four_error();
                /* One failure does not end All four: a stream that ran is started again, but not twice in 10 s. */
                if (__atomic_load_n(&g_four_live, __ATOMIC_ACQUIRE) && (!four_retry_us || now_us() - four_retry_us > 10000000ULL)) {
                    err_str("[four] "); err_str(why); err_str(", starting the stream again\n");
                    four_retry_us = now_us();
                    __atomic_fetch_add(&g_four_restarts, 1u, __ATOMIC_RELAXED);
                    ready = four_start(&fd, four_mhz, four_wide) == 0 ? n3_four_poll() : -1;
                    if (ready < 0) why = n3_four_error();
                }
            }
            if (ready >= 0) {
                if (ready && !__atomic_load_n(&g_four_live, __ATOMIC_ACQUIRE))
                    four_publish(cur_freq, cur_band, cur_ch, four_wide);
                frames = g_pipe_frames;
                cur_dbm = g_pipe_dbm;
                /* The reader feeds the worker directly. This is only the command poll. */
                sleep_ms(5);
                continue;
            }
            if (cur_ant == 9u) {
                if (!__atomic_load_n(&g_four_fallback, __ATOMIC_ACQUIRE)) four_fall_back(why);
                err_str("[four] "); err_str(g_four_why); err_str(", returning to the legacy receiver\n");
            }
            /* A deferred tune can also fail before open (frequency outside
             * the four-input range). Never relabel the previous live channel. */
            if (four_owned || (fd >= 0 && last_tuned_nf != mhz_to_nf(cur_freq))) {
                if (!four_owned) {
                    pipe_drain();
                    close_sparrow2_bulk10(fd);
                    fd = -1;
                    g_rf_hooked = 0;
                }
                if (four_leave(1) < 0) err_str("[four] stock restart failed, requesting full recovery\n");
                last_tuned_nf = g_nf_override ? g_nf_override : mhz_to_nf(cur_freq);
                if (last_tuned_nf && !g_nf_override && g_finetune_nf) {
                    u32 nf = (u32)((s32)last_tuned_nf + g_finetune_nf);
                    if (nf >= 0x08ecu && nf <= 0x0adfu) last_tuned_nf = nf;
                }
                /* Force a full legacy setup. No legacy probe against the other protocol. */
                last_recov_us = 0;
                recov_fast_tries = 2;
                dead_streak = dup_streak = dup_fix_tries = lock_tries = 0;
                pipe_pending_reset = 1;
            }
        }
#endif

        /* 3. If in ANALOG mode, stream continuous 8 KiB (0.53 ms!) FM-S8 chunks via CMD_IQ_FIELD_FM
         * directly into our 1 MiB lock-free circular ring (g_bb_ring) with ZERO blocking FIFO!
         * Demod worker beam-races half-fields live (~10 ms PAL / ~8.3 ms NTSC) with <133 us wake! */
        if (cur_mode == 1 && fd >= 0) {
            n3_ch0_gain_retry(fd);
            n3_ch0_gain_guard(fd);
            int is_probe = 0;
            u32 asel;
            const u32 eff_ant = (cur_ant == 9u) ? 5u : (cur_ant == 6u) ? (g_hyb_dual ? 5u : 0u) : cur_ant;
            const u32 sel_ant = (eff_ant >= 5u && g_dual_fallback) ? 0u : eff_ant;
            if (sel_ant >= 1u && sel_ant <= 4u) {
                asel = sel_ant - 1u; /* 1=ANT2(0), 2=ANT3(1), 3=RX0(2), 4=RX1(3) */
            } else if (sel_ant >= 5u) {
                asel = 4u;           /* DUAL MRC ANT2+ANT3 (0x0c, 100% clean continuous 8 B/samp MRC!) */
            } else if (sel_ant == 0u && g_ant_probe_rem > 0u &&
                       !(g_rf_gain_mode == 0 && g_last_pk_iq >= 750u && g_rf_gain_idx > 0)) {
                asel = g_ant_probe_idx & 3u;
                g_ant_probe_idx = (g_ant_probe_idx + 1u) & 3u;
                is_probe = 1;
            } else {
                asel = g_auto_ant_idx & 3u;
            }
            int cur_vmode = g_video_mode;
            u32 dsp_on = dsp_offload_active();
            u32 cp_on  = dsp_on ? 0u : cp_offload_active();
            u32 fast_on = dsp_on | cp_on;
            /* 20 MHz: both antennas on the CP, tuned, and the stub (only with it the search still runs and can change
             * the slot). Not in the hybrid antenna mode: each of its switches would cost a slot change. */
            const int want_wide = g_rx_bw20 && g_wide_bad < WIDE_TRIES && g_seize_stub && !lock_tries &&
                                  cp_on && asel == 4u && (cur_ant == 5u || cur_ant == 9u) && cur_vmode != 1;
            if (want_wide != g_slot2) {
                if (g_spec_pending) spec_consume(fd, 3000); /* decode the queued epoch before pausing */
                bb_pause_worker();
                const int rc = n3_scan_slot(fd, (u32)want_wide);
                if (rc < 0) {
                    out_str("[bw20] the slot did not change -> radio reset\n");
                    g_wide_bad++;
                    close_sparrow2_bulk10(fd);
                    fd = -1;
                    g_usb_2k_framing = 0;
                    dead_streak = 3u;
                    recov_fast_tries = 2u;
                    last_recov_us = 0ULL;
                    continue;
                }
                if (!rc) g_wide_bad = WIDE_TRIES;
                wide_trouble = 0u;
                out_str(!rc ? "[bw20] unknown radio program, staying at 10 MHz\n"
                            : g_slot2 ? "[bw20] second scan slot, 20 MHz\n" : "[bw20] first scan slot, 10 MHz\n");
                n3_ch0_gain_apply(fd);
                pipe_pending_reset = 1;
            }
            const u32 fs15 = fast_on; /* 15.36 MSPS output: CEVA-X DSP or CP offload */
            u32 probe_bytes = fs15 ? (g_locked_ntsc ? FM_FIELD_NTSC_B : FM_FIELD_PAL_B)
                                   : (g_locked_ntsc ? FM_FIELD_NTSC_10M_B : FM_FIELD_PAL_10M_B);
            u32 epoch_bytes = fs15 ? (g_locked_ntsc ? FM_EPOCH_NTSC_B : FM_EPOCH_PAL_B)
                                   : (g_locked_ntsc ? FM_EPOCH_NTSC_10M_B : FM_EPOCH_PAL_10M_B);
            u32 fm_flags = is_probe ? 0u : (4u | 8u); /* v9.0 async TX ring + warm DMA! */
            if (cur_vmode == 1) {
                probe_bytes = (g_locked_ntsc ? FM_FIELD_NTSC_B : FM_FIELD_PAL_B) >> 1;
                epoch_bytes = g_locked_ntsc ? 524288u : 622592u; /* 4 fields, exact 8192 B multiple @ 7.68M */
                fm_flags |= 2u;   /* 2:1 decimator (1-ant AA / 2-ant 360-MRC @ 7.68 MSPS) */
                if (cp_on || (dsp_on && __atomic_load_n(&g_cp_ready, __ATOMIC_ACQUIRE))) fm_flags |= 64u;
            } else {
                /* CEVA-X DSP offload (flag 262144) or CP offload (flag 64): full 15.36 MSPS + 360-MRC; AP fallback: 10.24M 3:2 */
                if (dsp_on) {
                    fm_flags |= FM_FLAG_DSP_OFFLOAD;
                    if (__atomic_load_n(&g_cp_ready, __ATOMIC_ACQUIRE)) fm_flags |= 64u; /* seamless dup=1 fallback */
                } else {
                    fm_flags |= cp_on ? 64u : 32u;
                }
                if (g_slot2) fm_flags |= FM_FLAG_WIDE20;
            }
            if (g_ring_lk && !fast_on && asel < 4u) fm_flags |= FM_FLAG_RING_LK;
            if (fast_on && (g_seize_on || g_seize_stub)) fm_flags |= FM_FLAG_SEIZE_LIVE;
            if (!is_probe && g_gapfill) fm_flags |= FM_FLAG_GAP_FILL;
            /* Circle-fit DC (s2_dcf.h, set-dcfit 0|1, default 1): essential on N3, whose radio moves its offset by
             * up to the carrier's radius once a millisecond. */
            if (!is_probe && g_dcfit) fm_flags |= FM_FLAG_DC_FIT;
            if (g_bigreq)               fm_flags |= FM_FLAG_BIGREQ;
            if (worker_ok && is_probe) {
                /* Ultra-fast 4 ms 4-antenna simultaneous RF+FM-SNR diversity blitz probe!
                 * Uses CMD_SCAN_CH(a0=0) to capture 0x0c (ANT2+ANT3) & 0x03 (RX0+RX1) for ~1.5 ms each
                 * WITHOUT retuning or 100 ms video freeze! Selects best single chain AND best MRC pair! */
                if (g_spec_pending) spec_consume(fd, 3000); /* decode the queued epoch before pausing */
                bb_pause_worker();
                u32 p_res[8];
                mset(p_res, 0, sizeof(p_res));
                if (s2_cmd(fd, CMD_SCAN_CH, 0u, SCAN_BYTES, 0u, 0u,
                           &rsp, p_res, sizeof(p_res), 2000) == 0 && rsp.len >= 16u) {
                    u32 best_i = g_auto_ant_idx & 3u;
                    s32 best_s = -20000;
                    s32 raw_sc[4];
                    for (u32 i = 0u; i < 4u; i++) {
                        u32 rms = p_res[i * 2u + 0u];
                        u32 cm  = p_res[i * 2u + 1u];
                        s32 sc  = -10000;
                        if (rms > 0u) {
                            u32 rms_c = (rms > 80000u) ? 80000u : rms;
                            s32 snr_b = (cm > 1130u) ? (s32)(cm - 1130u) * 6 : 0;
                            sc = (s32)(rms_c / 25u) + snr_b;
                        }
                        raw_sc[i] = sc;
                        s32 hsc = (rms > 0u && i == (g_auto_ant_idx & 3u)) ? (sc + 80) : sc;
                        g_ant_scores[i] = sc;
                        if (hsc > best_s) { best_s = hsc; best_i = i; }
                    }
                    u64 gap = __atomic_load_n(&g_probe_gap_us, __ATOMIC_RELAXED);
                    __atomic_store_n(&g_probe_gap_us, best_i != (g_auto_ant_idx & 3u) ? 2500000ULL : (gap < 10000000ULL ? gap * 2u : 10000000ULL), __ATOMIC_RELAXED);
                    g_auto_ant_idx = best_i;
                    g_ant_probe_rem = 0u;
                    g_poor_streak = 0u;
                    __atomic_store_n(&g_last_div_probe_us, now_us(), __ATOMIC_RELAXED);
                    {
                        char lb[160], *lp = lb;
                        lp = buf_str(lp, "[div] 4ms blitz -> "); lp = buf_str(lp, ant_chain_name(best_i));
                        lp = buf_str(lp, " scores=");
                        for (u32 i = 0u; i < 4u; i++) {
                            if (i > 0u) *lp++ = ',';
                            lp = buf_s64(lp, g_ant_scores[i]);
                        }
                        *lp++ = '\n';
                        sys_write(1, lb, (size_t)(lp - lb));
                    }
                    bb_signal_epoch(pipe_pending_reset);
                    pipe_pending_reset = 0;
                } else {
                    g_ant_probe_rem = 0u;
                    err_str("s2_sdr_daemon: fast diversity probe USB error — reconnecting Sparrow2...\n");
                    close_sparrow2_bulk10(fd);
                    fd = -1;
                    g_usb_2k_framing = 0;
                    recov_fast_tries = 0u;
                    last_recov_us = 0ULL;
                }
            } else if (worker_ok) {
                /* Hysteresis Auto-Range-Assist: enable M7 [1,1]/2 complex I/Q pre-filter (-3.01 dB
                 * pre-detection noise -> +3 dB FM threshold extension!) automatically on weak/noisy signals,
                 * while staying OFF on strong close-up video for full 36.3 dB color crispness! */
                static int s_iq_pref_on = 0;
                static u32 s_iq_pref_good_ep = 0u;
                if (cur_vmode == 1) {
                    s_iq_pref_on = 1;
                    s_iq_pref_good_ep = 0u;
                } else {
                    u32 cr_m = __atomic_load_n(&g_pipe_click_x1000, __ATOMIC_RELAXED);
                    u32 pk_l = g_last_pk_iq;
                    if (cr_m >= 15u || (g_rf_gain_idx >= 12 && pk_l > 0u && pk_l < 160u) || g_nolock_streak >= 2u) {
                        s_iq_pref_on = 1;
                        s_iq_pref_good_ep = 0u;
                    } else if (s_iq_pref_on) {
                        if (cr_m <= 4u && (g_rf_gain_idx < 10 || pk_l > 200u) && g_nolock_streak == 0u) {
                            if (++s_iq_pref_good_ep >= 12u) {
                                s_iq_pref_on = 0;
                                s_iq_pref_good_ep = 0u;
                            }
                        } else {
                            s_iq_pref_good_ep = 0u;
                        }
                    }
                }
                /* bit 16 (I/Q pre-filter) is not read by the M7 hook: sending it only broke
                 * pipelining (a changed request on every toggle). */
                __atomic_store_n(&g_bb_iq_pref, (u32)s_iq_pref_on, __ATOMIC_RELAXED);

                /* A queued epoch with different parameters must be read with the OLD
                 * route/antenna state, i.e. before the stores and epoch signal below. */
                int spec_fail = 0;
                {
                    struct odji_req want = { ODJI_MAGIC, CMD_IQ_FIELD_FM, epoch_bytes, asel, 0u, fm_flags };
                    if (g_spec_pending && !req_eq(&g_spec_req, &want)) {
                        g_stream_err_site = 0u;
                        spec_fail = (spec_consume(fd, 3000) != 0);
                        if (spec_fail && !g_stream_err_site) STREAM_FAIL(6u, 0);
                    }
                }

                /* Continuous streaming epoch into g_bb_ring (4 fields, ~82 ms PAL / ~69 ms NTSC);
                 * the next one is pipelined behind it (see g_spec_req). */
                static u32 s_last_stream_asel  = 0xffffffffu;
                static int s_last_stream_vmode = -1;
                static u32 s_last_stream_cp    = 0xffffffffu;
                static u32 s_last_stream_dsp   = 0xffffffffu;
                /* Publish the parameters first: the epoch signal wakes the worker, which would
                 * otherwise decode one window with the old vmode / sample rate. */
                __atomic_store_n(&g_bb_freq,  cur_freq,        __ATOMIC_RELAXED);
                __atomic_store_n(&g_bb_band,  cur_band,        __ATOMIC_RELAXED);
                __atomic_store_n(&g_bb_ch,    cur_ch,          __ATOMIC_RELAXED);
                __atomic_store_n(&g_bb_ant,   sel_ant,         __ATOMIC_RELAXED);
                __atomic_store_n(&g_bb_chain, asel,            __ATOMIC_RELAXED);
                __atomic_store_n(&g_bb_cp,    cp_on,           __ATOMIC_RELEASE);
                __atomic_store_n(&g_bb_wide,  (u32)g_slot2,    __ATOMIC_RELEASE);
                __atomic_store_n(&g_bb_dsp,   dsp_on,          __ATOMIC_RELEASE);
                __atomic_store_n(&g_bb_vmode, (u32)cur_vmode,  __ATOMIC_RELEASE);
                if (pipe_pending_reset || asel != s_last_stream_asel || cur_vmode != s_last_stream_vmode ||
                    cp_on != s_last_stream_cp || dsp_on != s_last_stream_dsp) {
                    s_last_stream_asel  = asel;
                    s_last_stream_vmode = cur_vmode;
                    s_last_stream_cp    = cp_on;
                    s_last_stream_dsp   = dsp_on;
                    bb_signal_epoch(pipe_pending_reset);
                    pipe_pending_reset = 0;
                }
                bb_resume_worker();

                u64 t_u0 = now_us();
                if (g_fail_stream) { g_fail_stream--; spec_fail = 1; STREAM_FAIL(9u, 0); }
                if (!spec_fail &&
                    s2_cmd_stream_to_ring(fd, CMD_IQ_FIELD_FM, epoch_bytes, asel, fm_flags, &rsp, 3000) == 0) {
                    dead_streak = 0u;
                    if (g_start_us && g_pipe_frames != g_start_frames) { start_mark("picture"); g_start_us = 0ULL; }
                    u64 usb_dt_ms = (now_us() - t_u0) / 1000ULL;
                    __atomic_store_n(&g_bb_usb_ms, (u32)usb_dt_ms, __ATOMIC_RELAXED);
                    u32 cur_pk_iq = (rsp.status >> 16) & 0xffffu;

                    /* Live dup=1 self-heal: if DUAL 2+3 (0x0c) ever lands in 16 B/sample duplicated
                     * beats (dup=1), tune once more to restore 8 B/sample (dup=0, ovr=0)! */
                    u32 cur_dup = (__atomic_load_n(&g_bb_tx_diag, __ATOMIC_RELAXED) >> 9) & 1u;
                    /* The CP has a dup=1 kernel (16 B/sample): no re-clock and no single-antenna fallback while it
                     * runs DUAL (set-cpdup 0 restores both). */
                    if (g_slot2) {
                        /* Too long an epoch: the radio is on its first slot after all. Half-updated beats: twice the
                         * data the ring can pass on. Five such epochs in a row, or 2 s with an overrun in each, are
                         * worth the up to 0.3 s without a picture that another try costs. */
                        const int lost = cur_dup != 0u || usb_dt_ms * 15360ULL * 2ULL > (u64)epoch_bytes * 3ULL;
                        const int late = __atomic_load_n(&g_bb_overruns, __ATOMIC_RELAXED) != 0u;
                        wide_trouble = lost ? wide_trouble + 6u : late ? wide_trouble + 1u : 0u;
                        if (wide_trouble >= 30u) {
                            out_str(++g_wide_bad < WIDE_TRIES ? "[bw20] no clean stream, trying the slot again\n"
                                                              : "[bw20] no clean stream, back to 10 MHz\n");
                            g_slot2 = -1;
                        }
                    } else if (asel == 4u && cur_dup != 0u && cp_on && !g_cp_dup_ok && dup_rerolls < 8u) {
                        /* N3: the dual DMA format is drawn at each radio bring-up (dup=0 on ~1 in 2-6) and
                         * the L1C takes a new bandwidth only at a tune, so the bw re-clock below cannot fix it.
                         * Reset the radio (recovery sets it up again) until it comes up dup=0: DUAL on the CP
                         * at dup=0 measured 60 fps, 0-1 slips/30 s; dup=1 overloads the CP (load > 100 %). */
                        if (++dup_streak >= 2u) {
                            dup_streak = 0u;
                            dup_rerolls++;
                            dup_reroll_now = 1;
                            out_str("[sdr] CP DUAL dup=1 -> radio reset to re-draw the DMA format\n");
                        }
                    } else if (asel == 4u && cur_dup != 0u && !(cp_on && g_cp_dup_ok)) {
                        u64 t_now = now_us();
                        if (++dup_streak >= 2u && dup_fix_tries < 1u &&
                            (last_dup_fix_us == 0ULL || (t_now - last_dup_fix_us) >= 3000000ULL)) {
                            dup_streak = 0u;
                            dup_fix_tries++;
                            last_dup_fix_us = t_now;
                            if (g_spec_pending) spec_consume(fd, 3000); /* decode it before pausing */
                            bb_pause_worker();
                            rx_bw_apply(fd);
                            if (last_tuned_nf) {
                                u32 tres[2] = {0};
                                s2_cmd(fd, CMD_TUNE_5G, last_tuned_nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                            }
                            if (g_rf_gain_idx >= 0 && g_rf_gain_idx <= 13 && g_rf_gain_idx != 12) {
                                apply_rf_gain_idx(fd, g_rf_gain_idx);
                            }
                            pipe_pending_reset = 1;
                            out_str("[sdr] dup=1 detected -> tuning again\n");
                        } else if (dup_streak >= 2u && dup_fix_tries >= 1u && !g_dual_fallback) {
                            g_dual_fallback = 1;
                            g_ant_probe_idx = 0u;
                            g_ant_probe_rem = 1u; /* pick the best single chain right away */
                            pipe_pending_reset = 1;
                            out_str("[sdr] DUAL still dup=1 after re-clock (M7 overruns) -> best single antenna\n");
                        }
                    } else {
                        dup_streak = 0u;
                    }

                    /* LNA-aware Closed-loop Hardware RFIC AGC (now unlocks idx=13 +4.9 dB boost for long range!):
                     * epoch is 4 fields (~82 ms PAL / ~68 ms NTSC), so streaks are 2-5 epochs */
                    /* N3 0900 late lock: CMD_TUNE_5G can time out (status 0xe0000003) while the radio settles on
                     * the channel a few seconds later. Poll CUR_NF once a second and apply the seize fix then. */
                    if (!g_seize_on && !g_seize_stub && last_tuned_nf) {
                        static u64 s_late_lock_us;
                        u64 t_ll = now_us();
                        if (t_ll - s_late_lock_us >= 1000000ULL) {
                            u32 cnf = 0u;
                            s_late_lock_us = t_ll;
                            if (s2_cmd(fd, CMD_R32, 0x71238dacu, 1u, 0, 0, &rsp, &cnf, 4u, 500) == 0 &&
                                rsp.len >= 4u && (cnf >> 16) == last_tuned_nf) {
                                seize_apply(fd, last_tuned_nf, last_tuned_nf);
                                n3_ch0_gain_apply(fd);
                            }
                        }
                    }

                    if (cur_ant == 6u && g_ch0_idx >= 0) {
                        if (g_hyb_dual && g_ch0_idx >= HYB_SINGLE_IDX) {
                            if (++g_hyb_n >= HYB_SINGLE_N) {
                                g_hyb_dual = 0; g_hyb_n = 0u; g_hyb_us = now_us();
                                g_ant_probe_idx = 0u; g_ant_probe_rem = 1u;   /* pick the best single chain */
                                out_str("[hybrid] strong -> best single antenna\n");
                            }
                        } else if (!g_hyb_dual && g_ch0_idx <= HYB_DUAL_IDX && now_us() - g_hyb_us >= 1500000ULL) {
                            g_hyb_dual = 1; g_hyb_n = 0u;
                            out_str("[hybrid] weak -> DUAL\n");
                        } else {
                            g_hyb_n = 0u;
                        }
                    }
                    if (g_rf_gain_mode == 0 && !g_n3_0900) { /* N3 0900: no AUTO steps (see seize_apply) */
                        u32 up_thr = (g_rf_gain_idx == 12) ? 95u :
                                     ((g_rf_gain_idx == 4) ? 85u : ((g_rf_gain_idx < 4) ? 115u : 175u));
                        u32 up_cnt = (g_rf_gain_idx == 12) ? 4u : ((g_rf_gain_idx == 4) ? 5u : 3u);
                        u32 dn_thr = (g_rf_gain_idx >= 13) ? 620u : 680u;
                        if (cur_pk_iq >= 950u && g_rf_gain_idx >= 7) {
                            g_agc_hi_streak = 0u;
                            g_agc_low_streak = 0u;
                            request_rf_gain_idx(fd, g_rf_gain_idx - 2, 1);
                        } else if (cur_pk_iq >= dn_thr && g_rf_gain_idx > 0) {
                            g_agc_low_streak = 0u;
                            if (++g_agc_hi_streak >= 2u) {
                                g_agc_hi_streak = 0u;
                                request_rf_gain_idx(fd, g_rf_gain_idx - 1, 1);
                            }
                        } else if (cur_pk_iq < up_thr && g_rf_gain_idx < 13) {
                            g_agc_hi_streak = 0u;
                            if (++g_agc_low_streak >= up_cnt) {
                                g_agc_low_streak = 0u;
                                request_rf_gain_idx(fd, g_rf_gain_idx + 1, 1);
                            }
                        } else {
                            g_agc_hi_streak = 0u;
                            g_agc_low_streak = 0u;
                        }
                    }
                    frames  = g_pipe_frames;
                    cur_dbm = g_pipe_dbm;
                    hsync   = g_pipe_hsync;
                    /* A bw re-clock and tune 3 s into the stream locked every bring-up whose first tunes had
                     * not (3 of 3, 2026-12-17; a plain retune never did). A new bring-up is the last resort:
                     * 45 s each, and it locks no more often than the first. */
                    if (lock_tries && now_us() - lock_try_us >= 3000000ULL) {
                        u32 tres[2] = {0};
                        if (g_spec_pending) spec_consume(fd, 3000);
                        bb_pause_worker();
                        rx_bw_apply(fd);
                        const int trc = s2_cmd(fd, CMD_TUNE_5G, last_tuned_nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                        pipe_pending_reset = 1;
                        lock_try_us = now_us();
                        if (trc == 0 && tres[0] == last_tuned_nf) {
                            lock_tries = 0u;
                            n3_ch0_gain_apply(fd);
                            out_str("[sdr] tune locked on a later try\n");
                        } else if (++lock_tries > 4u) {
                            lock_tries = 0u;
                            if (lock_rerolls < 4u) {
                                lock_rerolls++;
                                dup_reroll_now = 1;
                                out_str("[sdr] tune did not lock -> radio reset to bring it up again\n");
                            }
                        }
                    }
                    if (dup_reroll_now) {   /* as set-rxbw: drop the radio, the fd < 0 path sets it up again */
                        dup_reroll_now = 0;
                        g_cv_inited = 0;
                        if (g_seize_on) {
                            seize_reload(&fd);
                        } else {
                            if (__atomic_load_n(&g_bb_active, __ATOMIC_RELAXED)) bb_pause_worker();
                            close_sparrow2_bulk10(fd);
                            fd = -1;
                            run_rf_switch("revert");
                            g_rf_hooked = 0;
                        }
                        recov_fast_tries = 2u;   /* the hook is gone: straight to the full setup */
                        last_recov_us = 0ULL;
                    }
                } else {
                    {
                        char eb[192], *ep = eb;
                        ep = buf_str(ep, "s2_sdr_daemon: stream USB error (site=");
                        ep = buf_u64(ep, g_stream_err_site);
                        ep = buf_str(ep, " rc=");
                        ep = buf_s64(ep, g_stream_err_rc);
                        ep = buf_str(ep, " got=");
                        ep = buf_u64(ep, g_stream_err_got);
                        ep = buf_str(ep, "/");
                        ep = buf_u64(ep, g_stream_err_total);
                        ep = buf_str(ep, ") — closing handle for auto-recovery...\n");
                        err_str(eb);
                    }
                    /* DUAL (both chains, 8-16 B/sample) runs the M7 at its throughput limit and
                     * was measured to drop the radio off USB (POLLHUP) every ~20 s, while a single
                     * chain ran clean. Come back on the best single antenna instead of looping. */
                    if (cur_ant >= 5u && !g_dual_fallback) {
                        g_dual_fallback = 1;
                        g_dual_crashed = 1;
                        g_ant_probe_idx = 0u;
                        g_ant_probe_rem = 1u;
                        out_str("[sdr] DUAL lost the radio -> best single antenna until antenna/mode change\n");
                    }
                    __atomic_store_n(&g_bb_nolink, 1u, __ATOMIC_RELEASE);   /* static during the recovery */
                    bb_pause_worker();
                    bb_signal_epoch(0);
                    close_sparrow2_bulk10(fd);
                    fd = -1;
                    g_usb_2k_framing = 0;
                    /* The fast path re-opens a radio that still answers, so a radio whose RX DMA
                     * no longer arms (site 5, 0xe0000005) looped here for 25 min (2026-12-10).
                     * The third failure without a good epoch in between forces the full setup. */
                    recov_fast_tries = (++dead_streak >= 3u || g_stream_err_site == 13u) ? 2u : 0u; /* 13 = POLLHUP: die gone, fast probes can't succeed */
                    last_recov_us = 0ULL;
                }
            } else if (s2_cmd(fd, CMD_IQ_FIELD_FM, probe_bytes, asel, 0u,
                              (cur_vmode == 1) ? (2u | (cp_on ? 64u : 0u)) : (cp_on ? 64u : 32u),
                              &rsp, g_iq_buf, FM_FIELD_PAL_B, 3000) == 0 && rsp.len > 0u) {
                /* no decode worker (its thread failed to start): live static from the capture only */
                u32 pk_iq = (rsp.status >> 16) & 0xffffu;
                cur_dbm = compute_rssi_dbm(pk_iq);
                hsync = 0u;
                frames++;
                render_live_video_canvas(cur_freq, BAND_NAMES[cur_band], cur_ch, cur_dbm, cur_ant,
                                         hsync, frames, 0, (const s8 *)g_iq_buf, rsp.len);
                if (frames == 1u || (frames & 15u) == 0u) {
                    write_analog_status(cur_dbm > LINK_DBM ? 1 : 0, cur_dbm, frames,
                                        (u32)((now_us() - t_start) / 1000000ULL));
                }
            } else {
                err_str("s2_sdr_daemon: fallback USB error — closing handle for auto-recovery...\n");
                close_sparrow2_bulk10(fd);
                fd = -1;
                g_usb_2k_framing = 0;
                recov_fast_tries = 0u;
                last_recov_us = 0ULL;
            }
        } else if (cur_mode == 1 && fd < 0) {
            /* Analog mode USB lost (transient glitch or Sparrow2 reset): NEVER freeze silently!
             * First try fast re-probe twice; if hook is gone, automatically re-run volatile RF setup. */
            __atomic_store_n(&g_bb_nolink, 1u, __ATOMIC_RELEASE);   /* the worker draws static meanwhile */
            if (__atomic_load_n(&g_bb_active, __ATOMIC_RELAXED)) bb_pause_worker();
            u64 tnow = now_us();
            if (last_recov_us == 0ULL || (tnow - last_recov_us) >= 1500000ULL) {
                last_recov_us = tnow;
                int ok_rec = 0;
                if (recov_fast_tries < 2u) {
                    recov_fast_tries++;
                    ok_rec = probe_hook_live(&fd, 1000u);
                } else if (dead_streak >= 3u) {
                    out_str("s2_sdr_daemon: radio answers but won't stream -> radio reset + full Analog RF setup...\n");
                    dead_streak = 0u;
                    sys_unlink(PATH_ANALOG_ON);
                    ok_rec = (run_rf_switch("setup") == 0) && probe_hook_live(&fd, 1000u);
                    g_seize_on = 0; g_seize_stub = 0;
                    if (ok_rec) recov_fast_tries = 0u;
                } else {
                    out_str("s2_sdr_daemon: Sparrow2 hook lost — auto-recovering volatile Analog RF...\n");
                    ok_rec = (ensure_analog_rf(&fd) == 0);
                    if (ok_rec) recov_fast_tries = 0u;
                }
                if (ok_rec && fd >= 0) {
                    u32 tres[2] = {0};
                    rx_bw_apply(fd);
                    u32 nf = last_tuned_nf ? last_tuned_nf
                                           : (g_nf_override ? g_nf_override : mhz_to_nf(cur_freq));
                    if (nf) {
                        const int trc = s2_cmd(fd, CMD_TUNE_5G, nf, 0, 0, 0, &rsp, tres, sizeof(tres), 3000);
                        lock_tries = (trc == 0 && g_n3_0900 && tres[0] != nf) ? 1u : 0u;
                        lock_try_us = now_us();
                        last_tuned_nf = nf;
                        seize_apply(fd, tres[0], nf);
                        n3_ch0_gain_apply(fd);
                    }
                    dup_streak = 0u;
                    dup_fix_tries = 0u; /* g_dual_fallback stays: recovery must not re-enter DUAL */
                    if (g_rf_gain_idx >= 0 && g_rf_gain_idx <= 13 && g_rf_gain_idx != 12) {
                        apply_rf_gain_idx(fd, g_rf_gain_idx);
                    }
                    pipe_pending_reset = 1;
                    g_usb_2k_framing = 0;
                    g_spec_disabled = 0; /* fresh link: pipelining may work again */
                    __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
                    out_str("s2_sdr_daemon: Analog RF auto-recovered!\n");
                } else {
                    write_analog_status(0, -110, frames, (u32)((tnow - t_start) / 1000000ULL));
                }
            }
            sleep_ms(50);
        } else {
            /* Digital mode: keep demod worker paused + lightweight idle poll */
            __atomic_store_n(&g_bb_nolink, 0u, __ATOMIC_RELEASE);
            if (__atomic_load_n(&g_bb_active, __ATOMIC_RELAXED)) bb_pause_worker();
            g_last_render_us = 0ULL;   /* worker parked: no [gap] for the time spent in digital */
            if (g_spec_pending && fd >= 0 && spec_consume(fd, 3000) != 0) {
                close_sparrow2_bulk10(fd);
                fd = -1;
                g_usb_2k_framing = 0;
            }
            static u32 idle_ticks;
            if ((++idle_ticks % 20u) == 0u) {
                write_analog_status(0, -110, frames, (u32)((now_us() - t_start) / 1000000ULL));
            }
            sleep_ms(50);
        }
    }
}

#if defined(N3_FOUR) && !defined(N3_RECEIVER_EXE)
int main(int argc, char **argv) { return c_main(argc, argv); }
#elif !defined(N3_RECEIVER_EXE)
__attribute__((naked)) void _start(void)
{
    __asm__ volatile(
        "ldr x0, [sp]\n"
        "add x1, sp, #8\n"
        "bl c_main\n"
        "mov x8, #94\n"
        "svc #0\n"
    );
}
#endif
