/*
 * pigeon_adb.c — Freestanding ARM64 raw-usbfs ADB shell client for the
 * DJI Goggles 2 (ZV900) Pigeon radio die (2ca3:5002, interface 6, ff/42/01).
 *
 * Build:
 *   clang --target=aarch64-linux-gnu -mcpu=cortex-a53 -O2 -Wall \
 *     -fno-stack-protector -nostdlib -nostdinc -fno-builtin \
 *     -static -fuse-ld=lld -Wl,--build-id=none \
 *     -Wl,-z,noseparate-code -Wl,-z,max-page-size=4096 \
 *     -o pigeon_adb pigeon_adb.c
 *
 * Usage:
 *   pigeon_adb /dev/bus/usb/002/00X "id; uname -a"
 */

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long i64;

/* Linux aarch64 syscall numbers */
#define SYS_openat      56
#define SYS_close       57
#define SYS_write       64
#define SYS_ioctl       29
#define SYS_exit_group  94

#define AT_FDCWD (-100)
#define O_RDWR   2

/* usbfs ioctl numbers (aarch64) */
#define USBDEVFS_BULK             0xc0185502UL
#define USBDEVFS_CLAIMINTERFACE   0x8004550fUL
#define USBDEVFS_RELEASEINTERFACE 0x80045510UL

struct usbdevfs_bulktransfer {
    u32 ep;
    u32 len;
    u32 timeout;
    u32 _pad;
    void *data;
};

/* ADB wire protocol */
#define A_CNXN 0x4e584e43U
#define A_AUTH 0x48545541U
#define A_OPEN 0x4e45504fU
#define A_OKAY 0x59414b4fU
#define A_CLSE 0x45534c43U
#define A_WRTE 0x45545257U

#define PIGEON_ADB_IFACE  6
#define PIGEON_ADB_EP_OUT 0x06U
#define PIGEON_ADB_EP_IN  0x87U

struct adb_msg {
    u32 command;
    u32 arg0;
    u32 arg1;
    u32 data_length;
    u32 data_check;
    u32 magic;
};

static inline i64 sc3(i64 n, i64 a0, i64 a1, i64 a2) {
    register i64 x8 __asm__("x8") = n;
    register i64 x0 __asm__("x0") = a0;
    register i64 x1 __asm__("x1") = a1;
    register i64 x2 __asm__("x2") = a2;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

static inline i64 sc4(i64 n, i64 a0, i64 a1, i64 a2, i64 a3) {
    register i64 x8 __asm__("x8") = n;
    register i64 x0 __asm__("x0") = a0;
    register i64 x1 __asm__("x1") = a1;
    register i64 x2 __asm__("x2") = a2;
    register i64 x3 __asm__("x3") = a3;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

static u64 xstrlen(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    return n;
}

static void write_all(int fd, const void *buf, u64 len) {
    const u8 *p = (const u8 *)buf;
    while (len > 0) {
        i64 r = sc3(SYS_write, fd, (i64)p, (i64)len);
        if (r <= 0) break;
        p += r;
        len -= (u64)r;
    }
}

static void err_str(const char *s) {
    write_all(2, s, xstrlen(s));
}

static void err_hex(u32 v) {
    static const char hex[] = "0123456789abcdef";
    char b[10];
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 8; i++) b[9 - i] = hex[(v >> (i * 4)) & 0xf];
    write_all(2, b, 10);
}

static i64 usb_bulk(int fd, u32 ep, void *buf, u32 len, u32 timeout_ms) {
    struct usbdevfs_bulktransfer bt;
    bt.ep = ep;
    bt.len = len;
    bt.timeout = timeout_ms;
    bt._pad = 0;
    bt.data = buf;
    return sc3(SYS_ioctl, fd, (i64)USBDEVFS_BULK, (i64)&bt);
}

static u32 adb_cksum(const u8 *data, u32 len) {
    u32 s = 0;
    for (u32 i = 0; i < len; i++) s += data[i];
    return s;
}

static int adb_send(int fd, u32 cmd, u32 arg0, u32 arg1, const void *data, u32 len) {
    struct adb_msg m;
    m.command = cmd;
    m.arg0 = arg0;
    m.arg1 = arg1;
    m.data_length = len;
    m.data_check = adb_cksum((const u8 *)data, len);
    m.magic = cmd ^ 0xffffffffU;
    if (usb_bulk(fd, PIGEON_ADB_EP_OUT, &m, sizeof(m), 5000) != (i64)sizeof(m))
        return -1;
    if (len > 0) {
        if (usb_bulk(fd, PIGEON_ADB_EP_OUT, (void *)data, len, 5000) != (i64)len)
            return -2;
    }
    return 0;
}

static u8 rx_buf[65536];

static int adb_recv(int fd, struct adb_msg *m, u32 timeout_ms) {
    i64 r = usb_bulk(fd, PIGEON_ADB_EP_IN, m, sizeof(*m), timeout_ms);
    if (r != (i64)sizeof(*m))
        return -1;
    if (m->magic != (m->command ^ 0xffffffffU))
        return -2;
    if (m->data_length > sizeof(rx_buf))
        return -3;
    u32 got = 0;
    while (got < m->data_length) {
        r = usb_bulk(fd, PIGEON_ADB_EP_IN, rx_buf + got, m->data_length - got, timeout_ms);
        if (r <= 0) return -4;
        got += (u32)r;
    }
    return 0;
}

static char open_payload[4096];

int c_main(int argc, char **argv) {
    if (argc < 3) {
        err_str("usage: pigeon_adb <usb_devnode> <shell_cmd>\n");
        return 1;
    }
    const char *devnode = argv[1];
    const char *cmd = argv[2];

    i64 fd = sc4(SYS_openat, AT_FDCWD, (i64)devnode, O_RDWR, 0);
    if (fd < 0) {
        err_str("pigeon_adb: open failed\n");
        return 2;
    }

    u32 iface = PIGEON_ADB_IFACE;
    if (sc3(SYS_ioctl, fd, (i64)USBDEVFS_CLAIMINTERFACE, (i64)&iface) < 0) {
        err_str("pigeon_adb: claim iface 6 failed\n");
        sc3(SYS_close, fd, 0, 0);
        return 3;
    }

    const char *cnxn = "host::opendji";
    if (adb_send((int)fd, A_CNXN, 0x01000000U, 4096U, cnxn, (u32)xstrlen(cnxn) + 1U) != 0) {
        err_str("pigeon_adb: CNXN send failed\n");
        goto fail;
    }

    struct adb_msg m;
    int connected = 0;
    for (int tries = 0; tries < 8; tries++) {
        if (adb_recv((int)fd, &m, 3000) != 0) {
            err_str("pigeon_adb: CNXN recv failed\n");
            goto fail;
        }
        if (m.command == A_CNXN) {
            connected = 1;
            break;
        }
        if (m.command == A_AUTH) {
            err_str("pigeon_adb: device requested AUTH (unsupported)\n");
            goto fail;
        }
    }
    if (!connected) {
        err_str("pigeon_adb: no CNXN reply\n");
        goto fail;
    }

    /* Build "shell:<cmd>\0" */
    const char *pfx = "shell:";
    u32 pos = 0;
    while (pfx[pos]) { open_payload[pos] = pfx[pos]; pos++; }
    u64 clen = xstrlen(cmd);
    if (pos + clen + 1 >= sizeof(open_payload)) {
        err_str("pigeon_adb: cmd too long\n");
        goto fail;
    }
    for (u64 i = 0; i <= clen; i++) open_payload[pos + i] = cmd[i];

    const u32 local_id = 1;
    if (adb_send((int)fd, A_OPEN, local_id, 0, open_payload, pos + (u32)clen + 1U) != 0) {
        err_str("pigeon_adb: OPEN send failed\n");
        goto fail;
    }

    u32 remote_id = 0;
    while (1) {
        if (adb_recv((int)fd, &m, 10000) != 0) {
            err_str("pigeon_adb: recv timeout/error\n");
            goto fail;
        }
        if (m.command == A_OKAY) {
            remote_id = m.arg0;
        } else if (m.command == A_WRTE) {
            if (m.data_length > 0)
                write_all(1, rx_buf, m.data_length);
            remote_id = m.arg0;
            adb_send((int)fd, A_OKAY, local_id, remote_id, "", 0);
        } else if (m.command == A_CLSE) {
            if (remote_id == 0) remote_id = m.arg0;
            adb_send((int)fd, A_CLSE, local_id, remote_id, "", 0);
            break;
        } else {
            err_str("pigeon_adb: unexpected cmd=");
            err_hex(m.command);
            err_str("\n");
        }
    }

    sc3(SYS_ioctl, fd, (i64)USBDEVFS_RELEASEINTERFACE, (i64)&iface);
    sc3(SYS_close, fd, 0, 0);
    return 0;

fail:
    sc3(SYS_ioctl, fd, (i64)USBDEVFS_RELEASEINTERFACE, (i64)&iface);
    sc3(SYS_close, fd, 0, 0);
    return 4;
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "ldr x0, [sp]\n"
        "add x1, sp, #8\n"
        "bl c_main\n"
        "mov x8, #94\n"
        "svc #0\n"
    );
}
