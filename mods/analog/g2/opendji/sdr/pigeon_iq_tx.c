/*
 * pigeon_iq_tx.c — Overlapped L1-LUT on-die FM_S8 discriminator + batched
 * USB 3.0 bulk10 streamer on Pigeon AP0 (ARMv7 Cortex-A7 @ 800 MHz).
 *
 * Pipeline (bounded stream chunks, default 120 halves = 180 ms):
 *   1. Arms RTA7 CMD_STREAM (mb[2]=4, 15.36 MSPS) or CMD_STREAM_7M68 (mb[2]=6,
 *      7.68 MSPS 2x-decimated when passed "7m"/"--7m") so RTA7 captures contiguous
 *      1.5 ms IQ8 halves into the 128-slot ring at DDR 0x0F000000 without
 *      tripping the CP heartbeat watchdog.
 *   2. AP0 chases mb[8] (wr_seq) slot-by-slot in real time, burst-copies each
 *      half from uncached /dev/mem via ldmia/stmia, runs a 2x-unrolled
 *      clz-normalized 16 KiB atan2 LUT, and writes 92,160 B (6 * 15,360 B)
 *      batches to /dev/usb-ffs/bulk10/ep2.
 *   3. Polls /tmp/pigeon_stop for clean exit and /tmp/pigeon_nf for CMD_SET_NF.
 *
 * Usage on Pigeon:
 *   /tmp/pigeon_iq_tx [halves_per_chunk] [7m]
 */

typedef signed char i8;
typedef unsigned char u8;
typedef unsigned int u32;
typedef int i32;

#define SYS_read          3
#define SYS_write         4
#define SYS_open          5
#define SYS_close         6
#define SYS_mmap2         192
#define SYS_nanosleep     162
#define SYS_exit_group    248
#define SYS_clock_gettime 263

#define O_RDONLY   0
#define O_WRONLY   1
#define O_RDWR     2
#define O_SYNC     04010000
#define PROT_RW    3
#define MAP_SHARED 1
#define CLOCK_MONOTONIC 1

#define MB_PHYS         0x0F800000U
#define MB_SIZE         0x00001000U
#define RING_PHYS       0x0F000000U
#define RING_SIZE       0x005A0000U
#define RING_SLOTS      128U
#define HALF_SAMPS_15M  23040U
#define HALF_IQ8_15M    46080U
#define HALF_FMS8_15M   23040U
#define HALF_SAMPS_7M   11520U
#define HALF_IQ8_7M     23040U
#define HALF_FMS8_7M    11520U
#define MB_MAGIC        0x50494732U
#define CMD_STREAM      4U
#define CMD_SET_NF      5U
#define CMD_STREAM_7M68 6U
#define SRC_CH0         0xFAD40000U

struct timespec { i32 tv_sec; i32 tv_nsec; };

static inline i32 sc1(i32 n, i32 a0) {
    register i32 r7 __asm__("r7") = n;
    register i32 r0 __asm__("r0") = a0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
    return r0;
}

static inline i32 sc2(i32 n, i32 a0, i32 a1) {
    register i32 r7 __asm__("r7") = n;
    register i32 r0 __asm__("r0") = a0;
    register i32 r1 __asm__("r1") = a1;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
    return r0;
}

static inline i32 sc3(i32 n, i32 a0, i32 a1, i32 a2) {
    register i32 r7 __asm__("r7") = n;
    register i32 r0 __asm__("r0") = a0;
    register i32 r1 __asm__("r1") = a1;
    register i32 r2 __asm__("r2") = a2;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}

static inline i32 sc6(i32 n, i32 a0, i32 a1, i32 a2, i32 a3, i32 a4, i32 a5) {
    register i32 r7 __asm__("r7") = n;
    register i32 r0 __asm__("r0") = a0;
    register i32 r1 __asm__("r1") = a1;
    register i32 r2 __asm__("r2") = a2;
    register i32 r3 __asm__("r3") = a3;
    register i32 r4 __asm__("r4") = a4;
    register i32 r5 __asm__("r5") = a5;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
    return r0;
}

static int streq(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static u32 parse_u32_auto(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    u32 v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        for (;;) {
            char c = *s++;
            if (c >= '0' && c <= '9') v = (v << 4) | (u32)(c - '0');
            else if (c >= 'a' && c <= 'f') v = (v << 4) | (u32)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = (v << 4) | (u32)(c - 'A' + 10);
            else break;
        }
        return v;
    }
    while (*s >= '0' && *s <= '9') v = v * 10U + (u32)(*s++ - '0');
    return v;
}

static i8 ref_atan2_s8(i32 y, i32 x) {
    u32 ax = (u32)(x < 0 ? -x : x);
    u32 ay = (u32)(y < 0 ? -y : y);
    if ((ax | ay) == 0U) return 0;
    u32 r, ang;
    if (ay <= ax) {
        r = (ay << 8) / ax;
        ang = (r * (10350U - ((r * 2150U) >> 8))) >> 16;
    } else {
        r = (ax << 8) / ay;
        ang = 64U - ((r * (10350U - ((r * 2150U) >> 8))) >> 16);
    }
    if (x < 0) ang = 127U - ang;
    if (ang > 127U) ang = 127U;
    return (i8)(y < 0 ? -(i32)ang : (i32)ang);
}

static i8  g_atan2_lut[128 * 128];
static u32 g_iq_cached[HALF_IQ8_15M / 4U];
static i8  g_fms8_batch[92160U];

static void init_atan2_lut(void) {
    for (i32 iy = -64; iy < 64; iy++) {
        u32 row = ((u32)(iy & 0x7F)) << 7;
        for (i32 ix = -64; ix < 64; ix++) {
            g_atan2_lut[row | (u32)(ix & 0x7F)] = ref_atan2_s8(iy, ix);
        }
    }
}

__attribute__((naked))
static void burst_copy_46k(const u32 *src, u32 *dst) {
    (void)src; (void)dst;
    __asm__ volatile(
        "push {r4-r10, lr}\n"
        "mov  r2, #1440\n"
        "1:\n"
        "ldmia r0!, {r3-r10}\n"
        "stmia r1!, {r3-r10}\n"
        "subs  r2, r2, #1\n"
        "bne   1b\n"
        "pop  {r4-r10, pc}\n"
    );
}

__attribute__((naked))
static void burst_copy_23k(const u32 *src, u32 *dst) {
    (void)src; (void)dst;
    __asm__ volatile(
        "push {r4-r10, lr}\n"
        "mov  r2, #720\n"
        "1:\n"
        "ldmia r0!, {r3-r10}\n"
        "stmia r1!, {r3-r10}\n"
        "subs  r2, r2, #1\n"
        "bne   1b\n"
        "pop  {r4-r10, pc}\n"
    );
}

static inline u32 now_us(void) {
    struct timespec ts = {0, 0};
    sc2(SYS_clock_gettime, CLOCK_MONOTONIC, (i32)&ts);
    return (u32)ts.tv_sec * 1000000U + (u32)(ts.tv_nsec / 1000);
}

static void log_str_err(const char *s) {
    u32 n = 0; while (s[n]) n++;
    sc3(SYS_write, 2, (i32)s, (i32)n);
}

static void log_u32_err(u32 v) {
    char b[12], t[12]; int i = 0, k = 0;
    if (v == 0) { b[i++] = '0'; }
    else {
        while (v > 0) { t[k++] = (char)('0' + (v % 10U)); v /= 10U; }
        while (k > 0) b[i++] = t[--k];
    }
    sc3(SYS_write, 2, (i32)b, i);
}

static inline i8 lut_step(const i8 *lut, i32 pi, i32 pq, i32 ci, i32 cq) {
    i32 re = pi * ci + pq * cq;
    i32 im = pi * cq - pq * ci;
    u32 are = (u32)(re < 0 ? -re : re);
    u32 aim = (u32)(im < 0 ? -im : im);
    u32 m = are | aim;
    if (m == 0U) return 0;
    i32 sh = 26 - __builtin_clz(m);
    if (sh < 0) sh = 0;
    i32 rx = re >> sh;
    i32 ry = im >> sh;
    if (rx > 63) rx = 63; else if (rx < -64) rx = -64;
    if (ry > 63) ry = 63; else if (ry < -64) ry = -64;
    return lut[((ry & 0x7F) << 7) | (rx & 0x7F)];
}

static void convert_half_to_fms8(const u32 *uncached_iq32, i8 *dst_fms8,
                                 u32 half_samps, int is_7m,
                                 i32 *prev_i, i32 *prev_q,
                                 u32 *copy_us, u32 *lut_us) {
    u32 t0 = now_us();
    if (is_7m) burst_copy_23k(uncached_iq32, g_iq_cached);
    else       burst_copy_46k(uncached_iq32, g_iq_cached);
    u32 t1 = now_us();

    const i8 *iq = (const i8 *)g_iq_cached;
    const i8 *lut = g_atan2_lut;
    i32 pi = *prev_i, pq = *prev_q;

    for (u32 i = 0; i < half_samps; i += 2U) {
        i32 ci0 = iq[i * 2U];
        i32 cq0 = iq[i * 2U + 1U];
        i32 ci1 = iq[i * 2U + 2U];
        i32 cq1 = iq[i * 2U + 3U];
        dst_fms8[i]      = lut_step(lut, pi, pq, ci0, cq0);
        dst_fms8[i + 1U] = lut_step(lut, ci0, cq0, ci1, cq1);
        pi = ci1;
        pq = cq1;
    }
    *prev_i = pi;
    *prev_q = pq;
    u32 t2 = now_us();

    *copy_us += (t1 - t0);
    *lut_us  += (t2 - t1);
}

static i32 flush_usb_batch(i32 ufd, u32 n_halves, u32 half_fms8_b, u32 *usb_us) {
    if (n_halves == 0U) return 0;
    u32 total = n_halves * half_fms8_b;
    u32 t0 = now_us();
    u32 done = 0U;
    while (done < total) {
        i32 wr = sc3(SYS_write, ufd, (i32)(g_fms8_batch + done), (i32)(total - done));
        if (wr <= 0) return wr;
        done += (u32)wr;
    }
    *usb_us += (now_us() - t0);
    return (i32)done;
}

static void maybe_apply_nf(volatile u32 *mb, u32 *cur_nf) {
    i32 nfd = sc3(SYS_open, (i32)"/tmp/pigeon_nf", O_RDONLY, 0);
    if (nfd < 0) return;
    char buf[32];
    i32 n = sc3(SYS_read, nfd, (i32)buf, (i32)(sizeof(buf) - 1U));
    sc1(SYS_close, nfd);
    if (n <= 0) return;
    buf[n] = '\0';
    u32 nf = parse_u32_auto(buf);
    if (nf < 0x08ECU || nf > 0x0ADFU || nf == *cur_nf) return;

    mb[3] = nf;
    mb[4] = 0U;
    mb[5] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    mb[2] = CMD_SET_NF;
    __asm__ volatile("dsb sy" ::: "memory");
    struct timespec ts = {0, 1000000};
    int ok = 0;
    for (int i = 0; i < 1000; i++) {
        if (mb[2] == 0U) { ok = 1; break; }
        sc3(SYS_nanosleep, (i32)&ts, 0, 0);
    }
    if (ok) {
        *cur_nf = nf;
        log_str_err("[pigeon_iq_tx] set_nf="); log_u32_err(nf);
        log_str_err(" faults="); log_u32_err(mb[5]);
        log_str_err(" mb9="); log_u32_err(mb[9]);
        log_str_err("\n");
    } else {
        mb[2] = 0U;
        log_str_err("[pigeon_iq_tx] set_nf timeout\n");
    }
}

int c_main(int argc, char **argv) {
    u32 chunk_halves = 120U;
    int is_7m = 0;
    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "7m") || streq(argv[i], "--7m")) {
            is_7m = 1;
        } else if (argv[i][0] >= '0' && argv[i][0] <= '9') {
            u32 v = parse_u32_auto(argv[i]);
            if (v >= 32U && v <= 300U) chunk_halves = v;
        }
    }

    u32 half_samps  = is_7m ? HALF_SAMPS_7M : HALF_SAMPS_15M;
    u32 half_iq8_b  = is_7m ? HALF_IQ8_7M   : HALF_IQ8_15M;
    u32 half_fms8_b = is_7m ? HALF_FMS8_7M  : HALF_FMS8_15M;
    u32 batch_halves = is_7m ? 8U : 4U;
    u32 stream_cmd  = is_7m ? CMD_STREAM_7M68 : CMD_STREAM;

    init_atan2_lut();

    i32 fd = sc3(SYS_open, (i32)"/dev/mem", O_RDWR | O_SYNC, 0);
    if (fd < 0) return 2;
    i32 mb_map = sc6(SYS_mmap2, 0, (i32)MB_SIZE, PROT_RW, MAP_SHARED, fd, (i32)(MB_PHYS >> 12));
    if (mb_map < 0 && mb_map > -4096) return 3;
    i32 ring_map = sc6(SYS_mmap2, 0, (i32)RING_SIZE, PROT_RW, MAP_SHARED, fd, (i32)(RING_PHYS >> 12));
    if (ring_map < 0 && ring_map > -4096) return 4;

    volatile u32 *mb = (volatile u32 *)(u32)mb_map;
    if (mb[1] != MB_MAGIC) return 5;

    i32 ufd = sc3(SYS_open, (i32)"/dev/usb-ffs/bulk10/ep2", O_WRONLY, 0);
    if (ufd < 0) return 6;

    struct timespec poll_ts = {0, 200000};
    u32 cur_nf = 0U, chunks = 0U, sent_halves = 0U, overruns = 0U;
    u32 acc_copy = 0U, acc_lut = 0U, acc_usb = 0U;
    u32 win_t0 = now_us();

    for (;;) {
        i32 sfd = sc3(SYS_open, (i32)"/tmp/pigeon_stop", O_RDONLY, 0);
        if (sfd >= 0) {
            sc1(SYS_close, sfd);
            mb[2] = 0U;
            log_str_err("[pigeon_iq_tx] stopped cleanly\n");
            sc1(SYS_close, ufd);
            return 0;
        }
        maybe_apply_nf(mb, &cur_nf);

        mb[8] = 0U;
        mb[5] = 0U;
        mb[12] = 0U;
        mb[3] = SRC_CH0;
        mb[4] = chunk_halves;
        __asm__ volatile("dsb sy" ::: "memory");
        mb[2] = stream_cmd;
        __asm__ volatile("dsb sy" ::: "memory");

        u32 rd = 0U, batch_n = 0U;
        i32 pi = 1, pq = 0;

        for (;;) {
            u32 wr = mb[8];
            if (rd < wr) {
                if ((wr - rd) > 100U) {
                    overruns += (wr - rd) - 4U;
                    rd = wr - 4U;
                    pi = 1; pq = 0;
                }
                u32 slot = rd & (RING_SLOTS - 1U);
                const u32 *src = (const u32 *)(ring_map + (i32)(slot * half_iq8_b));
                convert_half_to_fms8(src, g_fms8_batch + batch_n * half_fms8_b,
                                     half_samps, is_7m, &pi, &pq, &acc_copy, &acc_lut);
                rd++;
                sent_halves++;
                batch_n++;
                if (batch_n >= batch_halves) {
                    if (flush_usb_batch(ufd, batch_n, half_fms8_b, &acc_usb) <= 0) {
                        mb[2] = 0U;
                        return 0;
                    }
                    batch_n = 0U;
                }
                continue;
            }
            if (mb[2] != stream_cmd) {
                wr = mb[8];
                if (rd < wr) continue;
                break;
            }
            sc3(SYS_nanosleep, (i32)&poll_ts, 0, 0);
        }

        if (batch_n > 0U) {
            if (flush_usb_batch(ufd, batch_n, half_fms8_b, &acc_usb) <= 0) {
                mb[2] = 0U;
                return 0;
            }
        }

        chunks++;
        if (chunks >= 8U) {
            u32 dt_ms = (now_us() - win_t0) / 1000U;
            if (dt_ms == 0U) dt_ms = 1U;
            u32 kbps = (sent_halves * half_fms8_b) / dt_ms;
            log_str_err("[pigeon_iq_tx] halves="); log_u32_err(sent_halves);
            log_str_err(" dt_ms="); log_u32_err(dt_ms);
            log_str_err(" kBps="); log_u32_err(kbps);
            log_str_err(" ovr="); log_u32_err(overruns);
            log_str_err(" sh="); log_u32_err(mb[10]);
            log_str_err(" pk="); log_u32_err(mb[11]);
            log_str_err(" zw="); log_u32_err(mb[12]);
            log_str_err(" copy_ms="); log_u32_err(acc_copy / 1000U);
            log_str_err(" lut_ms="); log_u32_err(acc_lut / 1000U);
            log_str_err(" usb_ms="); log_u32_err(acc_usb / 1000U);
            log_str_err("\n");
            chunks = sent_halves = overruns = acc_copy = acc_lut = acc_usb = 0U;
            win_t0 = now_us();
        }
    }
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "ldr r0, [sp]\n"
        "add r1, sp, #4\n"
        "bl c_main\n"
        "mov r7, #248\n"
        "svc #0\n"
    );
}
