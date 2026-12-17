// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "../guard.h"
#undef HDZ_READY
#define HDZ_READY "idle.lock"
#define TG_RADIO_LOCK "radio.lock"
#undef TG_PATH_CURRENT
#define TG_PATH_CURRENT "."
#define main picker
#include "../channels.c"
#undef main

/* Play the role of the preload, granting the picker permission in a second process. */
int main(int argc, char **argv)
{
    if (getenv("NO_PERMIT")) return picker(argc, argv);
    int fd = open(HDZ_READY, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    struct flock lock = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    assert(fd >= 0 && fcntl(fd, F_SETLK, &lock) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) return picker(argc, argv);
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
    return WEXITSTATUS(status);
}
