// SPDX-License-Identifier: AGPL-3.0-or-later
/* DJI's Bluetooth chip and services, started once per power-up and then left alone: after bluetoothd ends, DJI's
 * kernel module keeps its listening channels for good (l2cap_chan_close() does not take an unconnected one off the
 * list) and no second bluetoothd can open them until the goggles are switched off. The player switches the radio on
 * and off in the running service instead. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bt.h"
#include "bt_fix.h"
#include "music.h"
#include "tg_music_contract.h"

#define AT(name) TG_BT_FOLDER "/" name
#define SOCKET "/dev/socket/" TG_BT_BUS

static const char BUS_CONF[] =
    "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN\""
    " \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
    "<busconfig><type>system</type><listen>unix:path=" SOCKET "</listen><auth>EXTERNAL</auth>\n"
    "<policy context=\"default\"><allow user=\"*\"/><allow own=\"*\"/><allow send_destination=\"*\"/>"
    "<allow receive_sender=\"*\"/></policy></busconfig>\n";

static int put_file(const char *path, const void *data, size_t n, mode_t mode) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    size_t k = 0;
    for (ssize_t w; k < n && (w = write(fd, (const char *)data + k, n - k)) > 0; k += (size_t)w) {}
    return close(fd) < 0 || k < n ? -1 : 0;
}

/* Android's dbus-daemon takes its socket from init, as an open descriptor named in the environment. Only root can
 * open it: BUS_CONF lets everyone in. */
static void bus_socket(void) {
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = SOCKET };
    char fd[12];
    const int s = socket(AF_UNIX, SOCK_STREAM, 0);
    unlink(SOCKET);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) < 0 || chmod(SOCKET, 0600) < 0 || listen(s, 8) < 0) _exit(126);
    snprintf(fd, sizeof fd, "%d", s);
    setenv("ANDROID_SOCKET_" TG_BT_BUS, fd, 1);
}

static const char *g_store;

/* The pairings go to the mod's own data, not among DJI's: only this process and its children see them there. DJI's
 * kernel has no bind mounts, so a small folder in RAM covers the one around TG_BT_STORE and holds a link to them. */
static void own_store(void) {
    char around[] = TG_BT_STORE;
    *strrchr(around, '/') = 0;
    if (unshare(CLONE_NEWNS) < 0 || mount("none", "/", NULL, MS_REC | MS_SLAVE, NULL) < 0 ||
        mount("tmpfs", around, "tmpfs", MS_NOSUID | MS_NODEV, "size=64k,mode=755") < 0 || symlink(g_store, TG_BT_STORE) < 0) {
        perror("own_store");
        _exit(126);
    }
}

/* A service of its own session, so that it outlives this program; its pid is kept beside the log. */
static int service(const char *name, void (*prepare)(void), char *const argv[]) {
    char path[96], text[16];
    int link[2];
    if (pipe2(link, O_CLOEXEC) < 0) return -1;
    const pid_t child = fork();
    if (child < 0) { close(link[0]); close(link[1]); return -1; }
    if (child == 0) {
        setsid();
        const pid_t pid = fork();
        if (pid) {
            if (write(link[1], &pid, sizeof pid) < 0) {}
            _exit(0);
        }
        snprintf(path, sizeof path, TG_BT_FOLDER "/%s.log", name);
        const int null = open("/dev/null", O_RDONLY), log = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        sigset_t none;              /* main.c keeps SIGTERM to itself; a service must hear it */
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        dup2(null, 0);
        dup2(log, 1);
        dup2(log, 2);
        /* core.menu passes on whatever DJI's interface has open: not for a program that outlives it */
        for (int i = 3; i < 1024; i++) close(i);
        if (prepare) prepare();
        execvp(argv[0], argv);
        _exit(127);
    }
    pid_t pid = -1;
    waitpid(child, NULL, 0);
    close(link[1]);
    if (read(link[0], &pid, sizeof pid) != sizeof pid) pid = -1;
    close(link[0]);
    if (pid <= 0) return -1;
    snprintf(path, sizeof path, TG_BT_FOLDER "/%s.pid", name);
    return put_file(path, text, (size_t)snprintf(text, sizeof text, "%d", (int)pid), 0600);
}

/* 1 runs, 0 was started and is gone, -1 never started */
static int alive(const char *name) {
    char path[96], text[16] = "";
    snprintf(path, sizeof path, TG_BT_FOLDER "/%s.pid", name);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    const int pid = n > 0 ? atoi(text) : 0;
    return pid > 1 && kill(pid, 0) == 0;
}

static int appears(const char *path, int ms) {
    for (; access(path, F_OK) < 0; ms -= 50) {
        if (ms <= 0) return -1;
        usleep(50000);
    }
    return 0;
}

static int load_driver(void) {
    if (access(TG_BT_TTY, F_OK) == 0) return 0;
    const pid_t pid = fork();
    if (pid == 0) {
        execlp("insmod", "insmod", TG_BT_DRIVER, (char *)NULL);
        _exit(127);
    }
    int st = 1;
    if (pid < 0 || waitpid(pid, &st, 0) < 0 || st) return -1;
    return appears(TG_BT_TTY, 2000);
}

/* the goggles' own bluetoothd with bt_fix.h's corrections, or as it is when they do not fit */
static const char *daemon_file(void) {
    static const char copy[] = AT("bluetoothd");
    const char *run = TG_BT_DAEMON;
    struct stat st;
    const int fd = open(TG_BT_DAEMON, O_RDONLY | O_CLOEXEC);
    uint8_t *elf = fd >= 0 && fstat(fd, &st) == 0 ? malloc((size_t)st.st_size) : NULL;
    if (elf && pread(fd, elf, (size_t)st.st_size, 0) == st.st_size && bt_fix(elf, (size_t)st.st_size) == 0 &&
        put_file(copy, elf, (size_t)st.st_size, 0700) == 0) run = copy;
    else say("bluetooth: %s is not the file this mod knows; most headphones will not connect", TG_BT_DAEMON);
    free(elf);
    if (fd >= 0) close(fd);
    return run;
}

static int failed(char *why, size_t n, const char *text) {
    snprintf(why, n, "%s", text);
    return -1;
}

/* A program stopped halfway through leaves the chip attached: the next one goes on from there. */
int bt_stack_up(const char *store, char *why, size_t n) {
    static const char again[] = "Bluetooth did not start. Turn the goggles off and on, then try again.";
    const int daemon = alive("bluetoothd"), chip = alive("hciattach");
    if (daemon > 0) return 0;
    if (daemon == 0 || chip == 0) return failed(why, n, again);
    if (chip < 0 && access(TG_BT_SYS, F_OK) == 0)
        return failed(why, n, "DJI's phone link is using Bluetooth. Turn the goggles off and on, then try again.");
    if ((mkdir(TG_BT_FOLDER, 0700) < 0 && errno != EEXIST) || (mkdir(store, 0700) < 0 && errno != EEXIST) ||
        put_file(AT("bus.conf"), BUS_CONF, sizeof BUS_CONF - 1, 0600) < 0)
        return failed(why, n, "The goggles have no memory left for Bluetooth.");
    g_store = store;
    char *const bus[] = { "dbus-daemon", "--config-file=" AT("bus.conf"), "--nofork", NULL };
    char *const attach[] = { "hciattach", "-n", TG_BT_TTY, "sprd", TG_BT_TTY_BAUD, NULL };
    char *const bluez[] = { (char *)daemon_file(), "-n", NULL };
    if ((alive("dbus") <= 0 && service("dbus", bus_socket, bus) < 0) || appears(SOCKET, 2000) < 0 ||
        (chip < 0 && (load_driver() < 0 || service("hciattach", NULL, attach) < 0)) || appears(TG_BT_SYS, 10000) < 0 ||
        service("bluetoothd", own_store, bluez) < 0)
        return failed(why, n, again);
    say("bluetooth: started");
    return 0;
}
