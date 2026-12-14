/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "../../display/uisound.h"
#include "tgc.h"

static int play(unsigned int id, const char *wav, bool sync, unsigned int count) {
    (void)id; (void)sync; (void)count;
    putchar(!strcmp(wav, "15-MoveFocus.wav") ? 'm' : !strcmp(wav, "4-Back.wav") ? 'b' : 's');
    return 1;
}

int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    char path[TGC_PATH_MAX];
    tgc_join(path, sizeof path, TG_PATH_RUN, TG_FILE_UI_SOUND_SOCKET);
    int fd = ui_datagram_open(path);
    assert(fd >= 0);
    /* The console's nonblocking datagrams can fill the queue before the test
     * process gets a turn. Feed the next key only after hearing the previous
     * one. TIMEOUT exists only in the host's scripted key reader. */
    char *keys = strdup(getenv("TG_UI_KEYS"));
    int stream = !strstr(keys, "TIMEOUT"), input[2];
    if (stream) assert(pipe(input) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        if (stream) {
            close(input[1]);
            assert(dup2(input[0], STDIN_FILENO) == STDIN_FILENO);
            close(input[0]);
            assert(setenv("TG_UI_KEYS", "-", 1) == 0);
        }
        if (argc == 3) execl(argv[1], argv[1], argv[2], (char *)NULL);
        else execl(argv[1], argv[1], (char *)NULL);
        _exit(127);
    }
    if (stream) {
        close(input[0]);
        struct pollfd sound = { .fd = fd, .events = POLLIN };
        if (argc == 3) {  /* console shortcut chime */
            assert(poll(&sound, 1, 3000) == 1);
            assert(ui_sound_poll(fd, play) == 0);
        }
        for (char *k = strtok(keys, ","); k; k = strtok(NULL, ",")) {
            assert(dprintf(input[1], "%s\n", k) > 0);
            assert(poll(&sound, 1, 3000) == 1);
            assert(ui_sound_poll(fd, play) == 0);
        }
        close(input[1]);
    }
    free(keys);
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    assert(ui_sound_poll(fd, play) == 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    close(fd);
    return 0;
}
