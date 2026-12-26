// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * tw-hi60: on-demand 60 Mbps LCDC writeback H.264 stream for Goggles N3.
 *
 * The UI mod mod_hi60.so feeds LCDC writeback YUV frames into hi60.fifo while
 * /data/local/tmp/odji/hi60.on exists. This helper listens on loopback: when a
 * PC connects it starts the vendor e3t_venc_test on its own /dev/venc core,
 * arms the feeder, serves the Annex-B H.264 output (OSD included) and stops
 * the pipeline again when the PC leaves. The goggle Screen Cast toggle owns
 * this daemon too: /data/local/tmp/odji/screencast.off makes it exit.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DIR         "/data/local/tmp/odji"
#define MARKER      DIR "/hi60.on"
#define ACTIVE      DIR "/hi60.active"
#define FIFO_IN     DIR "/hi60.fifo"
#define FIFO_OUT    DIR "/hi60_out.fifo"
#define STAT        DIR "/hi60.stat"
#define VENC_JSON   DIR "/hi60.venc.json"
#define VENC_LOG    DIR "/hi60.venc.log"
#define SRV_LOG     DIR "/hi60.server.log"
#define OFF_FLAG    DIR "/screencast.off"
#define PORT_DEF    47802

static volatile sig_atomic_t g_stop;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void srv_log(const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof b) n = (int)sizeof b - 1;
    int fd = open(SRV_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) {
        dprintf(fd, "%lld ", now_ms());
        (void)!write(fd, b, (size_t)n);
        close(fd);
    }
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int write_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    size_t n = strlen(text);
    ssize_t w = write(fd, text, n);
    int bad = w != (ssize_t)n;
    close(fd);
    if (bad) unlink(path);
    return bad ? -1 : 0;
}

static int path_exists(const char *p)
{
    return access(p, F_OK) == 0;
}

static int start_encoder(pid_t *pid_out)
{
    char json[1024];
    snprintf(json, sizeof json,
        "{\"venc\":{\"instance_active_num\":1,\"instances\":[{"
        "\"total_enc\":216000,\"input_width\":1920,\"input_height\":1080,"
        "\"input_stride\":2048,\"input_pix_fmt\":\"NV12\",\"frame_rate\":60,"
        "\"idr_interval\":60,\"bitrate\":60000000,\"codec_type\":\"h264\","
        "\"enc_mode\":\"storage\",\"config_num\":1,\"hw_core_num\":2,"
        "\"hw_core_set_by_user\":0,\"sync\":1,\"fps_ctrl\":0,\"preload_num\":0,"
        "\"in_file\":\"%s\",\"out_file\":\"%s\"}]}}", FIFO_IN, FIFO_OUT);
    if (write_file(VENC_JSON, json) < 0) {
        srv_log("write venc json failed: %s\n", strerror(errno));
        return -1;
    }
    int log = open(VENC_LOG, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) {
        srv_log("fork encoder failed: %s\n", strerror(errno));
        if (log >= 0) close(log);
        if (null >= 0) close(null);
        return -1;
    }
    if (pid == 0) {
        if (null >= 0) dup2(null, 0);
        if (log >= 0) { dup2(log, 1); dup2(log, 2); }
        else { int dn = open("/dev/null", O_WRONLY); if (dn >= 0) { dup2(dn, 1); dup2(dn, 2); } }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        char *const argv[] = { "/system/bin/e3t_venc_test", VENC_JSON, NULL };
        char *const envp[] = { "PATH=/sbin:/system/sbin:/system/bin:/system/xbin", NULL };
        execve(argv[0], argv, envp);
        _exit(127);
    }
    if (log >= 0) close(log);
    if (null >= 0) close(null);
    *pid_out = pid;
    return 0;
}

static void stop_pipeline(pid_t *enc, int *outfd, int keep_drain)
{
    unlink(MARKER);
    long long begin = now_ms(), end = begin + 1500;
    /* Drain the encoder output while the feeder pauses, so neither encoder
     * nor feeder blocks on a full FIFO. */
    while (now_ms() < end) {
        if (*outfd >= 0) {
            struct pollfd pf = { *outfd, POLLIN, 0 };
            if (poll(&pf, 1, 20) > 0 && (pf.revents & POLLIN)) {
                char buf[65536];
                (void)read(*outfd, buf, sizeof buf);
                continue;
            }
        } else {
            usleep(20000);
        }
        if (!path_exists(ACTIVE) && now_ms() - begin >= 100) break;
    }
    (void)keep_drain;
    if (*enc > 0) {
        kill(*enc, SIGTERM);
        int st = 0;
        long long wait_to = now_ms() + 1000;
        int reaped = 0;
        while (now_ms() < wait_to) {
            pid_t r = waitpid(*enc, &st, WNOHANG);
            if (r == *enc) { reaped = 1; break; }
            usleep(20000);
        }
        if (!reaped) {
            kill(*enc, SIGKILL);
            waitpid(*enc, &st, 0);
        }
        *enc = -1;
    }
    if (*outfd >= 0) { close(*outfd); *outfd = -1; }
    unlink(MARKER);
    unlink(ACTIVE);
    unlink(FIFO_IN);
    unlink(FIFO_OUT);
    unlink(STAT);
}

/* Serve one connected PC. Returns when the PC leaves, the encoder stops or
 * the Screen Cast switch goes off. */
static void serve_client(int cfd)
{
    char buf[65536];
    int outfd = -1;
    pid_t enc = -1;
    int failed = 0;

    unlink(MARKER);
    unlink(ACTIVE);
    unlink(FIFO_IN);
    unlink(FIFO_OUT);
    if (mkfifo(FIFO_IN, 0666) < 0 || mkfifo(FIFO_OUT, 0666) < 0) {
        srv_log("mkfifo failed: %s\n", strerror(errno));
        close(cfd);
        return;
    }
    chmod(FIFO_IN, 0666);
    chmod(FIFO_OUT, 0666);
    if (start_encoder(&enc) < 0) {
        close(cfd);
        stop_pipeline(&enc, &outfd, 0);
        return;
    }
    /* Arm the UI feeder. Its FIFO open blocks until e3t_venc_test opens the
     * input FIFO; then frames flow into the encoder. */
    int m = open(MARKER, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (m >= 0) close(m);
    chmod(MARKER, 0666);
    outfd = open(FIFO_OUT, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (outfd < 0) {
        srv_log("open output fifo failed: %s\n", strerror(errno));
        close(cfd);
        stop_pipeline(&enc, &outfd, 0);
        return;
    }
    struct timeval tv = { 1, 0 };
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int one = 1;
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

    long long start = now_ms();
    long long last_data = start;
    long long bytes = 0;
    int eof_seen = 0;
    srv_log("client connected, pipeline starting\n");
    while (!g_stop) {
        if (path_exists(OFF_FLAG)) { srv_log("off flag while streaming\n"); break; }
        int st = 0;
        if (enc > 0 && waitpid(enc, &st, WNOHANG) == enc) {
            srv_log("encoder exited status=%d after %lld bytes\n", st, bytes);
            enc = -1;
            break;
        }
        struct pollfd pf = { outfd, POLLIN, 0 };
        int r = poll(&pf, 1, 50);
        if (r > 0 && (pf.revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = read(outfd, buf, sizeof buf);
            if (n > 0) {
                last_data = now_ms();
                ssize_t off = 0;
                while (off < n) {
                    ssize_t w = send(cfd, buf + off, (size_t)(n - off), MSG_NOSIGNAL);
                    if (w <= 0) {
                        if (errno == EINTR) continue;
                        srv_log("client send failed: %s\n", strerror(errno));
                        failed = 1;
                        break;
                    }
                    off += w;
                }
                if (failed) break;
                bytes += n;
            } else if (n == 0) {
                /* On a FIFO without a writer read() returns 0 until the encoder opens it. */
                if (!eof_seen && enc < 0) break;
                eof_seen = 1;
            }
        }
        long long t = now_ms();
        if (bytes == 0 && t - start > 10000) {
            srv_log("no encoder output within 10 s\n");
            break;
        }
        if (bytes > 0 && t - last_data > 5000) {
            srv_log("encoder output stalled 5 s\n");
            break;
        }
    }
    srv_log("client left after %lld bytes (enc=%d)\n", bytes, (int)enc);
    close(cfd);
    stop_pipeline(&enc, &outfd, 1);
}

int main(int argc, char **argv)
{
    const char *addr = "127.0.0.1";
    int port = PORT_DEF;
    for (int i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "--listen=", 9)) {
            const char *spec = argv[i] + 9, *colon = strrchr(spec, ':');
            if (!colon || colon == spec || colon[1] == 0) return 2;
            char host[64];
            size_t hl = (size_t)(colon - spec);
            if (hl >= sizeof host) return 2;
            memcpy(host, spec, hl); host[hl] = 0;
            addr = strdup(host);
            port = atoi(colon + 1);
        } else if (!strcmp(argv[i], "--stop")) {
            unlink(MARKER);
            return 0;
        } else {
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    mkdir(DIR, 0755);

    int ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (ls < 0) { srv_log("socket failed: %s\n", strerror(errno)); return 1; }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, addr, &sin.sin_addr) != 1) {
        srv_log("bad listen address %s\n", addr);
        return 2;
    }
    long long bind_end = now_ms() + 2500;
    while (bind(ls, (struct sockaddr *)&sin, sizeof sin) < 0) {
        if (errno != EADDRINUSE) {
            srv_log("bind %s:%d failed: %s\n", addr, port, strerror(errno));
            return 1;
        }
        if (path_exists(OFF_FLAG) || now_ms() >= bind_end) return 0;
        usleep(100000);
    }
    if (listen(ls, 2) < 0) { srv_log("listen failed: %s\n", strerror(errno)); return 1; }
    srv_log("listening on %s:%d\n", addr, port);

    while (!g_stop) {
        if (path_exists(OFF_FLAG)) { srv_log("off flag, exiting\n"); break; }
        struct pollfd pf = { ls, POLLIN, 0 };
        int r = poll(&pf, 1, 250);
        if (r <= 0) continue;
        int cfd = accept4(ls, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno != EINTR && errno != EAGAIN) srv_log("accept failed: %s\n", strerror(errno));
            continue;
        }
        serve_client(cfd);
    }
    unlink(MARKER);
    unlink(ACTIVE);
    unlink(FIFO_IN);
    unlink(FIFO_OUT);
    close(ls);
    return 0;
}
