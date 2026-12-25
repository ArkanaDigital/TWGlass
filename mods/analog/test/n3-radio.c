// SPDX-License-Identifier: GPL-3.0-or-later
// A radio for the N3 daemon, whose system calls end here, in a time of their own. The radio streams at its real pace
// from a ring of its real size. Like s2_ap_hook.c it takes the next request when it has finished an epoch.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "n3-radio.h"

enum { RADIO = 1000, PIPE, READ = 2, WRITE, TUNE = 9, SET_BW, SCAN, FM = 15, HDZ = 0x485a, PACKET = 8192 };
struct request { uint32_t magic, cmd, a0, a1, a2, a3; };
struct radio radio = { .time = 1e6, .mhz = 5806 };

static struct { struct request r; double at; } queue[4];
static int waiting;
static struct { uint32_t head[4], cmd, len, sent; double start, rate, room; int under_way; } out;
static uint32_t answer[8], slot = 0xbf002000u, spi[128], spi_cmd;
static int half;             /* it streams on the 20 MHz slot at half the rate */
static double idle;          /* until when the ring's samples have left */
static uint16_t seq;
static struct { long full, used; double born, first, fed; int pid, dead; uint16_t next; } dec;

static double level(void)
{
    double cut = 0, power = 25;                                   /* the noise of an empty channel: 5 counts */
    for (int i = 10; i < radio.gain; i++) cut += radio.step[i];
    for (int i = radio.gain; i < 10; i++) cut -= radio.step[i];
    for (unsigned i = 0; i < 4; i++) {
        const int off = abs(radio.camera[i].mhz - radio.mhz);
        if (radio.camera[i].mhz && off < 16) power += pow(10, (radio.camera[i].db - off * 0.2 - cut) / 10);
    }
    return fmin(sqrt(power), 1500);
}

static int nearest(void)
{
    int best = 99;
    for (unsigned i = 0; i < 4; i++) {
        const int off = abs(radio.camera[i].mhz - radio.mhz);
        if (radio.camera[i].mhz && off < best) best = off;
    }
    return best;
}
float radio_score(void) { return nearest() < 13 ? 0.85f : 0.05f; }
float radio_tilt(void) { return nearest() < 13 ? 0.05f + 0.065f * nearest() : 0.3f; }

static void take_gain(uint32_t word)
{
    static const uint8_t r25[45] = { 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x10, 0x0f, 0x0e, 0x0d, 0x0c, 0x0b, 0x0a, 0x09,
        0x08, 0x07, 0x06, 0x28, 0x27, 0x26, 0x48, 0x47, 0x46, 0x45, 0x44, 0x43, 0x6b, 0x6a, 0x69, 0x68, 0x67, 0x66, 0x8b,
        0x8a, 0x89, 0x88, 0x87, 0x86, 0x85, 0x84, 0x83, 0x82, 0x81, 0x80, 0x80 };
    if (!word) return;
    assert(word >> 16 == 0x2000u);
    radio.words++;
    for (int i = 0; i < 44; i++)
        if (r25[i] == (word >> 8 & 255) && r25[i + 1] == (word & 255)) { radio.gain = i; return; }
    assert(!"a gain that is not in the table");
}

/* The radio takes its next request. */
static int next_answer(void)
{
    if (!waiting) return 0;
    const struct request r = queue[0].r;
    const double at = queue[0].at;
    memmove(queue, queue + 1, sizeof *queue * (size_t)--waiting);
    const int hdz = r.cmd == HDZ, stream = hdz || r.cmd == FM;
    const int warm = stream && out.cmd == r.cmd;
    out.under_way = 1;
    out.sent = 0;
    out.cmd = r.cmd;
    out.head[0] = r.magic; out.head[1] = r.cmd; out.head[2] = 0;
    if (stream) {
        const double ring = hdz ? 2130 : 4650;
        out.len = r.a0;
        out.rate = hdz ? PACKET / (4088 / 15.36) / (1 + half) : 15.36;
        out.room = hdz ? 13800 : 28000;
        const int late = warm && at > idle + ring;
        radio.lost += late;
        if (late) seq++;
        out.start = warm && !late ? idle : at;
        take_gain(r.a2);
        out.head[2] = hdz ? 0 : (uint32_t)level() << 16;
        radio.epochs++;
        idle = out.start + out.len / out.rate;
        if (hdz && level() > 200) radio.loud += idle - out.start;
        if (hdz && level() < 40) radio.faint += idle - out.start;
    } else {
        out.len = r.cmd == TUNE ? 8 : r.cmd == SCAN ? 32 : 4;
        out.rate = 1e3;
        out.start = fmax(at, idle) + (r.cmd == TUNE ? 12000 : r.cmd == SCAN ? 50000 : 60);
        if (r.cmd == SCAN) {
            static int turn;
            radio.mhz = (int)r.a0 + 3186;
            /* DJI's own program writes behind the first 160 KiB of the memory that the samples go to. */
            const int foreign = r.a1 > 0x28000, wifi = radio.wifi && abs(radio.mhz - radio.wifi) < 12;
            answer[4] = answer[6] = (uint32_t)(100 * (foreign && ++turn % 3 == 0 ? 180 : wifi && ++turn % 3 ? 600 : level()));
        } else if (r.cmd == TUNE) {
            if ((int)r.a0 + 3186 != radio.skipped) radio.mhz = (int)r.a0 + 3186;
            answer[0] = (uint32_t)radio.mhz - 3186;
            answer[1] = 0;
            radio.tunes++;
            seq++;
        }
        else if (r.cmd == SET_BW) { answer[0] = r.a0; half = radio.slow > 0; radio.slow -= half; }
        else if (r.a0 == 0x73029da4u) { if (r.cmd == WRITE) { slot = r.a1; radio.wide = slot & 1; } answer[0] = slot; }
        else if (r.a0 == 0x7124c500u) answer[0] = (uint32_t)radio.wide << 8;
        else if (r.a0 == 0x52008814u) answer[0] = spi_cmd = r.a1;
        else if (r.a0 == 0x5200881cu) { if (!(spi_cmd & 0x8000)) spi[spi_cmd >> 8 & 127] = spi_cmd & 255; }
        else if (r.a0 == 0x52008818u) answer[0] = radio.time < radio.deaf ? 0 : spi[spi_cmd >> 8 & 127];
        idle = out.start;
    }
    out.head[3] = out.len;
    return 1;
}

static void packet_bytes(uint8_t *to, uint32_t from, uint32_t n)
{
    static uint8_t p[PACKET];
    static uint32_t made = ~0u;
    static double of;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t k = (from + i) / PACKET;
        if (k != made || of != out.start) {
            int v = (int)level(), shift = 0;
            while (v >> shift > 127) shift += 2;
            for (int j = 16; j < PACKET; j++) p[j] = (uint8_t)(j & 1 ? -(v >> shift) : v >> shift);
            const uint32_t h[4] = { 0x31505149u, seq++ | 0x28u << 16 | (uint32_t)shift << 24, 4088, 0 };
            memcpy(p, h, sizeof h);
            made = k; of = out.start;
        }
        to[i] = p[(from + i) % PACKET];
    }
}

static long bulk(uint32_t ep, uint8_t *data, uint32_t n, uint32_t timeout_ms)
{
    if (!(ep & 0x80)) {
        assert(n == sizeof(struct request) && waiting < 4);
        memcpy(&queue[waiting].r, data, n);
        queue[waiting++].at = radio.time;
        return n;
    }
    if (!out.under_way && !next_answer()) { radio.time += timeout_ms * 1e3; return -ETIMEDOUT; }
    if (out.sent < 16) {
        assert(n == 16);
        memcpy(data, out.head, 16);
        out.sent = 16;
        radio.time = fmax(radio.time, out.start);
        return 16;
    }
    const uint32_t from = out.sent - 16;
    if (n > out.len - from) n = out.len - from;
    const double behind = radio.time - (out.start + from / out.rate);
    if (behind > out.room && out.len > 16) { radio.gaps++; out.start += behind; idle += behind; seq++; }
    if (out.cmd == HDZ) packet_bytes(data, from, n);
    else if (out.cmd == FM) memset(data, 3, n);
    else memcpy(data, answer, n);
    out.sent += n;
    if (out.sent == out.len + 16) out.under_way = 0;
    radio.time = fmax(radio.time, out.start + (from + n) / out.rate);
    return n;
}

/* The decoder reads faster than the samples arrive, once it has started. */
static void decoder_runs(void)
{
    if (radio.lives && dec.first && radio.time - dec.first > radio.lives) dec.dead = 1;
    const double from = fmax(dec.fed, dec.born + 150e3);
    double to = radio.time;
    if (radio.hangs && dec.first) to = fmin(to, dec.first + radio.hangs);
    if (to <= from) return;
    dec.used -= (long)((to - from) * 60);
    if (dec.used < 0) dec.used = 0;
    dec.fed = to;
}

static long pipe_write(const uint8_t *p, long n)
{
    decoder_runs();
    if (dec.dead) return -EPIPE;
    assert(n == PACKET && dec.used + n <= dec.full && p[0] == 'I' && p[8] == (4088 & 255));
    const uint16_t s = (uint16_t)(p[4] | p[5] << 8);
    radio.said = p[10] | p[11] << 8;
    memcpy(&radio.card, p + 12, 4);
    static double marked;
    if (radio.said == 1) { radio.searching++; marked = radio.time; return n; }
    if (marked) { radio.after = radio.time - marked; marked = 0; }
    if (!dec.first) dec.first = radio.time;
    dec.used += n;
    radio.breaks += radio.packets && s != dec.next;
    dec.next = s + 1;
    radio.packets++;
    if (radio.seen && radio.time - radio.seen > radio.dark) radio.dark = radio.time - radio.seen;
    radio.seen = radio.time;
    return n;
}

int hdz_start_decoder(int *pid, unsigned mhz)
{
    assert(!dec.pid && !radio.pinned && mhz >= 5470);
    *pid = dec.pid = ++radio.decoders;
    dec.born = dec.fed = radio.time;
    dec.first = dec.used = dec.dead = 0;
    dec.full = 65536;
    radio.running = 1;
    return PIPE;
}

int hdz_finish_decoder(int pid)
{
    assert(pid && pid == dec.pid);
    decoder_runs();
    const int left = !dec.dead && radio.hangs;     /* one that hangs is ended after 250 ms, and after 500 */
    radio.time += left ? 260e3 : 10e3;
    dec.pid = radio.running = 0;
    char shm[256];
    snprintf(shm, sizeof shm, "%s/shm", radio.dir);
    if (dec.dead || left) close(open(shm, O_CREAT | O_WRONLY, 0600));     /* its last picture */
    else unlink(shm);
    return dec.dead ? -1 : 0;
}

int radio_setup(int *fd)
{
    assert(!radio.pinned);
    radio.setups++;
    radio.time += 3.4e6;
    if (radio.broken) return -1;
    *fd = RADIO;
    spi[0x25] = 0x26;
    return 0;
}
int radio_switch(const char *action) { assert(!radio.pinned && !strcmp(action, "revert")); return ++radio.reverts <= radio.stuck; }

static void journal(void)
{
    for (unsigned i = 0; i < 8; i++) {
        if (!radio.control[i].line || radio.time < radio.control[i].at) continue;
        const char *line = radio.control[i].line;
        radio.control[i].line = NULL;
        if (sscanf(line, "camera %d %lf", &radio.camera[0].mhz, &radio.camera[0].db) == 2) continue;
        char path[256];
        snprintf(path, sizeof path, "%s/analog.cmd", radio.dir);
        const int fd = open(path, O_WRONLY | O_APPEND);
        assert(write(fd, line, strlen(line)) > 0);
        close(fd);
    }
}

long long sc6(uint64_t nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    (void)d; (void)e; (void)f;
    static double stalled;
    radio.time += 3;
    if (radio.every && radio.time - stalled > radio.every) { radio.time += radio.stall; stalled = radio.time; }
    journal();
    const int fd = (int)a;
    long long rc = 0;
    switch (nr) {
    case 25: return b == 1031 ? (dec.full = (long)c) : dec.full;                         /* fcntl: the pipe's size */
    case 29:                                                                              /* ioctl */
        if (b == 0x541bu) { assert(fd == PIPE); decoder_runs(); *(uint32_t *)c = (uint32_t)dec.used; return 0; }
        assert(fd == RADIO);
        if (b == 0xc0185502u) {
            struct { uint32_t ep, len, timeout, pad; uint8_t *data; } *t = (void *)c;
            return bulk(t->ep, t->data, t->len, t->timeout);
        }
        {
            static struct urb { uint8_t type, ep; int32_t status; uint32_t flags; void *data; int32_t len, done; } *sent;
            static int n;
            if (b == 0x8038550au) {
                if (radio.refuse && !(++n % radio.refuse)) return -ENOMEM;
                struct urb *u = (void *)c;
                assert(!sent && u->ep == 0x0b);
                u->done = (int32_t)bulk(u->ep, u->data, (uint32_t)u->len, 0);
                sent = u;
            } else if (b == 0x4008550cu) { *(void **)c = sent; sent = NULL; }
            else assert(b == 0x550bu || b == 0x80045510u);                                /* discard: it is sent */
            return 0;
        }
    case 35: rc = unlink((char *)b); break;
    case 38: rc = rename((char *)b, (char *)d); break;
    case 46: rc = ftruncate(fd, (off_t)b); break;
    case 56: if (strstr((char *)b, "/fifo")) return dec.pid ? PIPE : -ENOENT;
        rc = open((char *)b, (int)(c & 3) | (c & 0100 ? O_CREAT : 0) | (c & 01000 ? O_TRUNC : 0), (int)d); break;
    case 57: if (fd >= RADIO) return 0; rc = close(fd); break;
    case 62: rc = lseek(fd, (off_t)b, (int)c == 2 ? SEEK_END : SEEK_SET); break;
    case 63: rc = read(fd, (void *)b, c); break;
    case 64: if (fd == PIPE) return pipe_write((void *)b, (long)c); rc = write(fd, (void *)b, c); break;
    case 129: assert(fd == dec.pid && (int)b == 9); dec.dead = 1; return 0;                 /* kill */
    case 73: ((int16_t *)a)[3] = dec.pid ? (decoder_runs(), dec.dead ? 8 : 4) : 0; return 1;      /* ppoll on the pipe */
    case 80: case 79:                                                                     /* fstat, fstatat */
        if (nr == 79 && !strstr((char *)b, "/fifo")) { rc = access((char *)b, F_OK); break; }
        if (!dec.pid) return -ENOENT;
        memset((void *)(nr == 79 ? c : b), 0, 128);
        ((uint32_t *)(nr == 79 ? c : b))[4] = 010600;
        ((uint32_t *)(nr == 79 ? c : b))[5] = 1;
        return 0;
    case 175: return 0;
    case 215: rc = munmap((void *)a, b); break;
    case 222: return (intptr_t)mmap(NULL, b, PROT_READ | PROT_WRITE, MAP_SHARED, (int)e, 0);
    case 101: radio.time += (double)((int64_t *)a)[0] * 1e6 + (double)((int64_t *)a)[1] / 1e3; return 0;
    case 113: ((int64_t *)b)[0] = (int64_t)(radio.time / 1e6); ((int64_t *)b)[1] = (int64_t)(fmod(radio.time, 1e6) * 1e3); return 0;
    case 122: radio.pinned = *(uint64_t *)c == 1; return 0;
    case 98: case 119: case 134: case 140: return 0;                                      /* futex, priorities, signals */
    default: fprintf(stderr, "system call %d\n", (int)nr); assert(!"not modelled");
    }
    return rc < 0 ? -errno : rc;
}
