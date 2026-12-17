// SPDX-License-Identifier: AGPL-3.0-or-later
/* G2 bench receiver. Pigeon supplies FM increments on a preselected channel. */
#include "canvas.h"
#ifdef G2_CONSOLE
#include "console.h"
#endif
#include "pigeon.h"
#include "tuner.h"
#include "nv12.h"
#ifdef G2_SCREEN
#include "screen.h"
#endif
#include "../view/fm_cvbs_demod.h"
#include "../view/video.h"
#include "../view/sdr_read.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#ifdef G2_NOTICE
static const char notice[] __attribute__((used, retain)) = G2_NOTICE;
#endif
#ifdef G2_SDL
#include "display.h"
#endif

static fm_cvbs_demod_t video;
static uint8_t raw[G2_MAX_BUFFER];
static int16_t iq[CVBS_PIECE * 2];
static unsigned lines, syncs, previous, visible;
static uint8_t picture[CVBS_OUT_W * CVBS_OUT_H_MAX * 2];
static int picture_h;
static volatile sig_atomic_t stopping;
static cvbs_std_t standard;
static int background;
static int ipc = -1;
static unsigned frequency;

static void stop(int sig) {
    (void)sig;
    stopping = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int accepts(unsigned rate) {
    static const unsigned rates[] = { G2_RATES };
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        if (rate == rates[i]) return 1;
    return 0;
}

static void reset(unsigned rate, int color) {
    fm_cvbs_init(&video, rate, color);
#ifdef G2_CONSOLE
    g2_console_apply(&video);
#endif
    if (standard != CVBS_STD_AUTO) {
        video.force_std = video.detected_std = standard;
        if (standard == CVBS_STD_PAL) {
            video.nom_line_samples = video.p_est = rate / 15625.0f;
            video.out_h = 288;
        }
    }
    lines = syncs = previous = visible = 0;
    picture_h = 0;
}

/* Lock on two complete fields with matching line counts. The demodulator
 * can keep drawing through a dropout, so a field boundary alone isn't sync. */
static int field_ready(void) {
    unsigned n = video.line_ctr - lines, good = video.hsync_on_time - syncs;
    lines = video.line_ctr;
    syncs = video.hsync_on_time;
    unsigned height = n >= 255 && n <= 270 ? 240 : n >= 305 && n <= 320 ? 288 : 0;
    if (!video.hsync_locked || good * 100 < n * LINES_VIDEO || (int)height != video.out_h ||
        video.rendered_rows != height)
        height = 0;
    video.rendered_rows = 0;
    int ready = height && previous == height;
    previous = height;
    return ready;
}

/* Measure the local CPU even if there is no SDR driver. Generate one full
 * PAL frame before timing so the measurement includes unpacking and decoding
 * one second of CU8, without timing a simulated source or a display. */
static int bench(void) {
    const unsigned rates[] = { G2_RATES };
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        unsigned rate = rates[i], frame = rate / 25;
        uint8_t *pattern = malloc(2 * frame);
        if (!pattern) return 6;
        uint8_t sine[256];
        for (int k = 0; k < 256; k++) sine[k] = 128 + 100 * sin(k * M_PI / 128);
        double phase = 0;
        for (unsigned k = 0; k < frame; k++) {
            double us = k * 1e6 / rate;
            unsigned h = (unsigned)(us / 32), f = h % 625;
            double pulse = f >= 18 ? (h % 2 ? 0 : 4.7) : f >= 6 && f < 12 ? 27.1 : 2.3;
            double x = us - (h / 2) * 64;
            double mhz = us - h * 32 < pulse ? -2.69 : f >= 42 && x > 11 && x < 36 ? 1.1 : -1.59;
            phase += mhz * 256e6 / rate;
            unsigned a = (unsigned)(int)phase;
            pattern[2*k] = sine[(a + 64) & 255];
            pattern[2*k+1] = sine[a & 255];
        }
        reset(rate, 1);
        unsigned fields = 0;
        uint64_t start = now_ms();
        for (unsigned j = 0; j < 25; j++) {
            for (unsigned at = 0; at < frame; at += CVBS_PIECE) {
                unsigned n = frame - at < CVBS_PIECE ? frame - at : CVBS_PIECE;
                sdr_unpack(iq, pattern + 2*at, n, V4L2_SDR_FMT_CU8);
                if (fm_cvbs_process_i16(&video, iq, n) && field_ready() && video.out_h == 288)
                    fields++;
            }
        }
        uint64_t elapsed = now_ms() - start;
        free(pattern);
        printf("SYNTHETIC rate=%u PAL=%u decode_ms=%llu input_ms=1000\n",
               rate, fields, (unsigned long long)elapsed);
        if (fields < 40 || video.out_y[144][160] < 180 || video.out_y[144][480] > 70) return 5;
    }
    return 0;
}

/* The demodulator draws the next field in place. Preserve the last complete
 * field near the end of a headless capture, without copying during live view. */
static void remember(void) {
    picture_h = video.out_h;
    size_t pixels = (size_t)CVBS_OUT_W * picture_h;
    memcpy(picture, video.out_y, pixels);
    memcpy(picture + pixels, video.out_c[0], pixels/2);
    memcpy(picture + pixels + pixels/2, video.out_c[1], pixels/2);
}

static int frame(void) {
    if (!picture_h) return 5;
    int ntsc = picture_h == 240;
    size_t bytes = (size_t)CVBS_OUT_W * picture_h * 2;
    if (printf("YUV4MPEG2 W%d H%d F%s Ip A%s C422\nFRAME\n",
               CVBS_OUT_W, picture_h, ntsc ? "60000:1001" : "50:1", ntsc ? "1:2" : "3:5") < 0 ||
        fwrite(picture, 1, bytes, stdout) != bytes || fflush(stdout)) return 6;
    return 0;
}

enum output { CHECK, FRAME, VIEW, PANEL, PREVIEW, SCREEN, DISPLAY };

/* Use the N3 preview wire format. Only accept a picture once it has also
 * reached VIDEO0 when the operator requested the goggles' display. */
static int preview(int ready) {
    if (!ready) return fwrite("NONE", 1, 4, stdout) != 4 || fflush(stdout);
    size_t bytes = CVBS_OUT_W * video.out_h * 3 / 2;
    g2_nv12(picture, &video);
    return fwrite(video.out_h == 240 ? "NTSC" : "PAL ", 1, 4, stdout) != 4 ||
           fwrite(picture, 1, bytes, stdout) != bytes || fflush(stdout);
}

/* The browser sends a byte on Stop. Release the device before closing the
 * stream so the browser can distinguish graceful shutdown from a cable loss. */
static int web_stop(void) {
    struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
    return poll(&p, 1, 0) > 0 && p.revents;
}

#ifdef G2_CONSOLE
/* Only the receiver's own stdin accepts these keys. A closed stream,
 * Stop (byte 1) or an unrecognised byte still ends the session. */
static int menu_input(int timeout) {
    struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
    int ready = poll(&p, 1, timeout);
    if (ready <= 0) return ready && errno != EINTR ? -1 : 0;
    unsigned char keys[32];
    ssize_t n = read(p.fd, keys, sizeof keys);
    if (n <= 0) return -1;
    for (ssize_t i = 0; i < n; i++) {
        switch (keys[i]) {
        case 'U': g2_console_key(TG_UI_UP); break;
        case 'D': g2_console_key(TG_UI_DOWN); break;
        case 'L': g2_console_key(TG_UI_LEFT); break;
        case 'R': g2_console_key(TG_UI_RIGHT); break;
        case 'O': g2_console_key(TG_UI_OK); break;
        case 'B': g2_console_key(TG_UI_BACK); break;
        default: return -1;
        }
    }
    return 1;
}

/* The standalone console shares the canvas and the normal stop handshake.
 * It opens no radio input and has no dependency on video sync. */
static int console_mode(void) {
    if (canvas_open(0) < 0) return 4;
    int rc = g2_console_open(1) ? 4 : 0;
    if (!rc) canvas_publish(NULL);
    while (!rc && !stopping) {
        if (preview(0)) { rc = 6; break; }
        int changed = menu_input(G2_PREVIEW_MS);
        if (changed < 0) break;
        if (changed || g2_console_tick(now_ms())) canvas_publish(NULL);
    }
    g2_console_close();
    canvas_close();
    return rc;
}
#endif

#ifdef G2_SCREEN
static int screen_test(void) {
    video.out_h = 240;
    memset(video.out_c, 128, sizeof video.out_c);
    uint64_t start = now_ms();
    for (unsigned n = 0; !stopping && now_ms() - start < N3_BENCH_MS; n++) {
        unsigned x = n * 12 % (CVBS_OUT_W - 64);
        for (int y = 0; y < video.out_h; y++) {
            memset(video.out_y[y], 16, CVBS_OUT_W);
            memset(video.out_y[y] + x, 235, 64);
        }
        if (screen_show(&video)) return screen_close(4);
        usleep(G2_PREVIEW_MS * 1000);
    }
    return screen_close(stopping ? 3 : 0);
}
#endif

/* Independent moving bar on the shared OSDR canvas for the display mods. */
static int pattern_mode(unsigned ms) {
    if (canvas_open(0) < 0) return 4;
    video.out_h = 240;
    memset(video.out_c, 128, sizeof video.out_c);
    uint64_t start = now_ms();
    for (unsigned n = 0; !stopping && now_ms() - start < ms; n++) {
        unsigned x = n * 12 % (CVBS_OUT_W - 64);
        for (int y = 0; y < video.out_h; y++) {
            memset(video.out_y[y], 16, CVBS_OUT_W);
            memset(video.out_y[y] + x, 235, 64);
        }
        canvas_publish(&video);
        usleep(G2_PREVIEW_MS * 1000);
    }
    canvas_close();
    return stopping ? 3 : 0;
}

/* A matching USB address is a candidate only. No interface is claimed
 * during discovery and no frequency is set by this command. */
static int radio(void) {
    char path[sizeof(G2_USB_ROOT "/000/000")];
    const char *usb = !pigeon_find(path, sizeof path) ? "FOUND" : errno == EBUSY ? "MULTIPLE" : "NONE";
    int fd = open(G2_SOURCE, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    struct v4l2_sdr_format fmt = {0};
    unsigned rate = 0;
    const char *state = sdr_check(fd, &fmt, G2_MAX_BUFFER, &rate);
    if (rate && !accepts(rate)) state = "RATE";
    struct g2_tuner tuner = {0};
    int can_tune = !strcmp(state, "READY") && !g2_tuner_read(fd, &tuner);
    printf("PIGEON=%s SDR=%s RATE=%u RF=%u-%u\n", usb, state, rate,
           can_tune ? tuner.min_mhz : 0, can_tune ? tuner.max_mhz : 0);
    if (fd >= 0) close(fd);
    return 0;
}

/* OpenDJI starts the host reader before starting the sample producer. Only
 * acknowledge -d once the child owns the USB interface and the display file. */
static int detach(void) {
    int ack[2];
    if (pipe(ack)) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid) {
        close(ack[1]);
        char ok;
        ssize_t n;
        do n = read(ack[0], &ok, 1); while (n < 0 && errno == EINTR);
        _exit(n == 1 && ok == 1 ? 0 : 1);
    }
    close(ack[0]);
    if (setsid() < 0) return -1;
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0) return -1;
    for (int i = 0; i < 3; ++i) if (dup2(fd, i) < 0) return -1;
    if (fd > 2) close(fd);
    return ack[1];
}

/* Leave other commands, including tune requests, to the radio owner. */
static int stop_requested(void) {
    int fd = openat(ipc, G2_COMMAND, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    char text[8];
    struct stat st;
    int quit = 0;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1) {
        ssize_t n = read(fd, text, sizeof text);
        quit = (n == 4 || (n == 5 && text[4] == '\n')) && !memcmp(text, "stop", 4);
        if (quit && ftruncate(fd, 0)) quit = -1;
    }
    close(fd);
    return quit;
}

static int status_file(int active, unsigned fields, uint64_t bytes, uint64_t elapsed) {
    char temp[sizeof(G2_STATUS) + 16];
    snprintf(temp, sizeof temp, G2_STATUS ".%ld", (long)getpid());
    int fd = openat(ipc, temp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    int locked = active && visible;
    cvbs_std_t mode = locked ? video.detected_std : standard;
    const char *std = mode == CVBS_STD_AUTO ? "auto" : mode == CVBS_STD_PAL ? "pal" : "ntsc";
    int ok = dprintf(fd, "mode=%s\ndie=pigeon\nfreq_mhz=%u\nstd=%s\nfps=%u\nmbps=%.1f\n"
                    "color=%d\nrows=%d\nsnr_db=%d\nlocked=%d\n",
                    active ? "ANALOG" : "STOPPED", frequency, std,
                    (unsigned)(fields * 1000ull / elapsed), bytes / (1000.0 * elapsed),
                    locked && video.color_locked, locked ? video.out_h : 0,
                    locked ? (int)video.est_snr_db : 0, locked) > 0;
    if (!close(fd) && ok && !renameat(ipc, temp, ipc, G2_STATUS)) return 0;
    unlinkat(ipc, temp, 0);
    return -1;
}

static int lose_signal(enum output out, unsigned rate, int color) {
    if (out == PANEL || out == DISPLAY) canvas_publish(NULL);
#ifdef G2_SDL
    if (out == VIEW) display_clear();
#endif
#ifdef G2_SCREEN
    if (out == SCREEN && screen_show(NULL)) return 4;
#endif
    reset(rate, color);
    if ((out == PREVIEW || out == SCREEN || out == DISPLAY) && preview(0)) return 6;
    return 0;
}

static int receive(int fd, const struct v4l2_sdr_format *fmt, unsigned rate, enum output out, int usb) {
    const int web = out == PREVIEW || out == SCREEN || out == DISPLAY;
    const int fm = !fmt, live = out == VIEW || out == PANEL || web;
    const int color = !fm || rate != G2_LUMA_RATE;
    unsigned stride = fm ? 1 : fmt->pixelformat == V4L2_SDR_FMT_CU16LE ? 4 : 2;
    unsigned ntsc = 0, pal = 0, last_fields = 0;
    uint64_t count = 0, last_frame = 0, last_input = now_ms();
    uint64_t report = last_input, command = last_input, last_count = 0;
    uint64_t last_preview = 0;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    reset(rate, color);
    while (!stopping && (live || count < rate)) {
        if (web && (usb || fd != STDIN_FILENO)) {
#ifdef G2_CONSOLE
            if (out == DISPLAY) {
                int changed = menu_input(0);
                if (changed < 0) return 0;
                if (changed) {
                    g2_console_apply(&video);
                    if (!visible) canvas_publish(NULL);
                }
            } else
#endif
            if (web_stop()) return 0;
        }
#ifdef G2_SDL
        if (out == VIEW && display_quit()) return 0;
#endif
        const int8_t *data = (const int8_t *)raw;
        ssize_t bytes = 0;
        if (usb) {
            bytes = pigeon_read(&data, G2_GAP_MS);
            if (bytes < 0) return 3;
        } else {
            int ready = poll(&p, 1, G2_GAP_MS);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || (ready && !(p.revents & POLLIN))) return 3;
            if (ready) {
                bytes = read(fd, raw, fm ? sizeof raw : fmt->buffersize);
                if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                if (bytes <= 0 || bytes % stride) return 3;
            }
        }
        uint64_t now = now_ms();
        if (background && now - command >= 100) {
            command = now;
            int quit = stop_requested();
            if (quit) return quit < 0 ? 6 : 0;
        }
        if (now - last_input >= (background && !count ? G2_STARTUP_MS : G2_TIMEOUT_MS)) return 3;
        /* A transport gap breaks line timing even if the old picture was
         * still recent. An offline input can pause without losing samples. */
        if (usb && count && bytes && now - last_input > G2_GAP_MS)
            reset(rate, color);
        if (last_frame && (usb || !fm) && now - last_frame >= G2_SIGNAL_MS) {
            int rc = lose_signal(out, rate, color);
            if (rc) return rc;
            last_frame = 0;
        }
        if (web && !last_frame && now - report >= G2_PREVIEW_MS) {
            if (preview(0)) return 6;
            report = now;
        }
        if (background && now - report >= 1000) {
            if (status_file(1, ntsc + pal - last_fields, count - last_count, now - report)) return 6;
            report = now;
            last_count = count;
            last_fields = ntsc + pal;
        }
        if (!bytes) continue;
        last_input = now;
        unsigned total = bytes / stride;
        if (!live && total > rate - count) total = rate - count;
        for (unsigned offset = 0; offset < total;) {
            unsigned n = total - offset;
            if (n > CVBS_PIECE) n = CVBS_PIECE;
            int complete;
            if (fm) {
                complete = fm_cvbs_process_fms8(&video, data + offset, n);
            } else {
                sdr_unpack(iq, raw + offset * stride, n, fmt->pixelformat);
                complete = fm_cvbs_process_i16(&video, iq, n);
            }
            offset += n;
            count += n;
            if (!complete) continue;
            if (!field_ready()) {
                if (visible) {
                    int rc = lose_signal(out, rate, color);
                    if (rc) return rc;
                    last_frame = 0;
                    last_preview = 0;
                }
                continue;
            }
            if (video.out_h == 240) ntsc++;
            else pal++;
            visible = 1;
            last_frame = now_ms();
            if (out == FRAME && count + rate / 40u >= rate) remember();
            if (out == PANEL || out == DISPLAY) canvas_publish(&video);
#ifdef G2_SCREEN
            if (out == SCREEN && screen_show(&video)) return 4;
#endif
            if (web && (!last_preview || last_frame - last_preview >= G2_PREVIEW_MS)) {
                if (preview(1)) return 6;
                last_preview = last_frame;
            }
#ifdef G2_SDL
            if (out == VIEW && display_field(&video)) return 4;
#endif
        }
    }
    if (stopping) return live ? 0 : 3;
    if (out == FRAME) return frame();
    printf("NTSC=%u PAL=%u final=%s\n", ntsc, pal,
           !visible ? "NONE" : video.out_h == 240 ? "NTSC" : "PAL");
    return visible ? 0 : 5;
}

static int usage(void) {
    fputs("Expected bench, radio, probe, check, frame, view, panel, preview, display, screen, pattern or screen-test.\n"
          "Input: [--pigeon USB_DEVICE|auto | --fms8] [--7m68] or --tune MHz for V4L2.\n", stderr);
    return 2;
}

static int finish_web(int rc) {
    const char *tag = !rc ? "DONE" : rc == 3 ? "GONE" : rc == 4 ? "HAL!" :
                      rc == 7 ? "TUNE" : rc == 8 ? "REST" : "FAIL";
    return fwrite(tag, 1, 4, stdout) == 4 && !fflush(stdout) ? rc : 6;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (argc == 2 && !strcmp(argv[1], "bench")) return bench();
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    signal(SIGHUP, stop);
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && !strcmp(argv[1], "radio")) return radio();
#ifdef G2_SCREEN
    if (argc == 2 && !strcmp(argv[1], "screen-test")) return screen_test();
#endif
    if (!strcmp(argv[1], "pattern")) {
        unsigned ms = G2_BENCH_MS;
        if (argc == 4 && !strcmp(argv[2], "--ms")) {
            char *end;
            unsigned long value = strtoul(argv[3], &end, 10);
            if (*end || !value || value > 60000) return usage();
            ms = (unsigned)value;
        } else if (argc != 2) return usage();
        return pattern_mode(ms);
    }
    int probe = !strcmp(argv[1], "probe");
    background = !strcmp(argv[1], "-d");
    enum output out = CHECK;
    if (!strcmp(argv[1], "frame")) out = FRAME;
    else if (!strcmp(argv[1], "preview")) out = PREVIEW;
    else if (!strcmp(argv[1], "display")) out = DISPLAY;
#ifdef G2_SCREEN
    else if (!strcmp(argv[1], "screen")) out = SCREEN;
#endif
#ifdef G2_SDL
    else if (!strcmp(argv[1], "view")) out = VIEW;
#endif
    else if (background || !strcmp(argv[1], "panel")) out = PANEL;
#ifdef G2_CONSOLE
    else if (argc == 2 && !strcmp(argv[1], "console")) out = DISPLAY;
#endif
    else if (!probe && strcmp(argv[1], "check")) return usage();

    const char *path = NULL;
    int replay = 0, low = 0, web = out == PREVIEW || out == SCREEN || out == DISPLAY;
    for (int i = 2; i < argc; i++) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--7m68") && !low) low = 1;
        else if (!background && !strcmp(arg, "--pigeon") && !path && i+1 < argc) path = argv[++i];
        else if (!background && !strcmp(arg, "--fms8") && !replay) replay = 1;
        else if (background && !path && *arg == '/') path = arg;
        else if (background && !strcmp(arg, "--ntsc")) standard = CVBS_STD_NTSC;
        else if (background && !strcmp(arg, "--pal")) standard = CVBS_STD_PAL;
        else if (background && !strcmp(arg, "--auto")) standard = CVBS_STD_AUTO;
        else if (((background && !strcmp(arg, "--freq")) || (web && !strcmp(arg, "--tune"))) &&
                 !frequency && i+1 < argc) {
            char *end;
            unsigned long mhz = strtoul(argv[++i], &end, 10);
            if (*end || mhz < G2_MIN_MHZ || mhz > G2_MAX_MHZ) return usage();
            frequency = (unsigned)mhz;
        } else return usage();
    }
    if ((path && replay) || (probe && argc != 2) || (low && !path && !replay) ||
        (out == PANEL && !path) || (web && frequency && (path || replay))) return usage();

#ifdef __ANDROID__
    if (path || web) {
        char model[PROP_VALUE_MAX] = {0};
        if (!__system_property_get("ro.product.device", model))
            __system_property_get("ro.product.name", model);
        const char *id = !strncasecmp(model, "e3t", 3) && model[3] && strchr(" _-", model[3])
                       ? model + 4 : model;
        if (strcasecmp(id, G2_MODEL)) {
            if (web) return finish_web(1);
            fputs("Pigeon input requires Goggles 2.\n", stderr);
            return 1;
        }
    }
#endif
#ifdef G2_CONSOLE
    if (!strcmp(argv[1], "console")) return finish_web(console_mode());
#endif
    int fd = STDIN_FILENO, ack = -1;
    unsigned rate = low ? G2_LUMA_RATE : G2_FM_RATE;
    struct v4l2_sdr_format fmt = {0};
    char found[sizeof(G2_USB_ROOT "/000/000")];
    if (path) {
        if (!strcmp(path, "auto")) {
            if (pigeon_find(found, sizeof found)) return web ? finish_web(1) : 1;
            path = found;
        }
        if (background && (ack = detach()) < 0) return 1;
        if (pigeon_open(path)) {
            if (web) return finish_web(1);
            perror("Pigeon input");
            return 1;
        }
    } else if (!replay) {
        fd = frequency ? open(G2_SOURCE, O_RDWR | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)
                       : open(G2_SOURCE, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        rate = 0;
        const char *status = sdr_check(fd, &fmt, G2_MAX_BUFFER, &rate);
        if (rate && !accepts(rate)) status = "RATE";
        if (strcmp(status, "READY") || probe) {
            if (web) {
                if (fd >= 0) close(fd);
                return finish_web(1);
            }
            int ok = !strcmp(status, "READY");
            if (ok) printf("SDR_INPUT rate=%u\n", rate);
            else fprintf(out == FRAME ? stderr : stdout, "%s\n", status);
            if (fd >= 0) close(fd);
            return !ok;
        }
    }

    int rc = 0;
    struct g2_tuner tuner = {0};
    if (web && !path && !replay) {
        if (flock(fd, LOCK_EX | LOCK_NB)) rc = 1;
        else if (frequency && (g2_tuner_read(fd, &tuner) || g2_tune(fd, &tuner, frequency))) rc = 7;
    }
    if ((out == PANEL || out == DISPLAY) && (ipc = canvas_open(frequency)) < 0) rc = 4;
#ifdef G2_CONSOLE
    if (!rc && out == DISPLAY) {
        if (g2_console_open(0)) rc = 4;
        else canvas_publish(NULL); /* Show the HUD while waiting for the first field. */
    }
#endif
    /* Consume a previous session's stop only after acquiring both locks
     * and before the launcher can request a stop for this session. */
    if (!rc && background && (stop_requested() < 0 || status_file(1, 0, 0, 1) ||
                               write(ack, "\1", 1) != 1)) rc = 6;
    if (ack >= 0) close(ack);
#ifdef G2_SDL
    if (out == VIEW && display_open()) rc = 4;
#endif
    if (!rc) {
        rc = receive(fd, path || replay ? NULL : &fmt, rate, out, path != NULL);
        if (background && status_file(0, 0, 0, 1)) rc = 6;
    }
#ifdef G2_CONSOLE
    if (out == DISPLAY) g2_console_close();
#endif
    if (out == PANEL || out == DISPLAY) canvas_close();
#ifdef G2_SCREEN
    if (out == SCREEN) rc = screen_close(rc);
#endif
#ifdef G2_SDL
    if (out == VIEW) display_close();
#endif
    if (web && frequency && g2_restore(fd, &tuner)) rc = 8;
    if (path) pigeon_close();
    else if (!replay) close(fd);
    if (web) return finish_web(rc);
    if (rc == 3) fputs("Input stalled, incomplete or disconnected.\n", stderr);
    if (rc == 4) fputs("Display unavailable.\n", stderr);
    return rc;
}
