// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef AVATAR_RADIO_H
#define AVATAR_RADIO_H

#include <stdint.h>
#include <sys/stat.h>
#include "tg_avatar_contract.h"
#include "tg_radio.h"

#define AVATAR_READY TG_PATH_RUN "/avatar/" TG_AVATAR_READY_LOCK

/* The UI keeps a short grace period after losing a link with the motors on. */
static inline int avatar_idle(int connected, int motors, int64_t now, int64_t *until) {
    if (motors) *until = now + TG_AVATAR_LINK_GRACE_MS;
    else if (connected) *until = 0;
    return now >= *until;
}

static inline int avatar_recent(int64_t last, int64_t now) {
    return last > 0 && now >= last && now - last <= TG_AVATAR_SAMPLE_AGE_MS;
}

/* Only a live preload with recent idle telemetry can authorize a takeover. */
static inline int avatar_permitted(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    struct flock lk = { .l_type = F_RDLCK, .l_whence = SEEK_SET };
    int ok = fcntl(fd, F_GETLK, &lk) == 0 && lk.l_type == F_WRLCK;
    close(fd);
    return ok;
}

/* The supervisor keeps the same lock through re-tunes, crashes and restoration.
 * Only its receiver and restore children inherit it. */
#define AVATAR_RADIO_FD 3
static inline int avatar_pass_radio(int fd) {
    if (fd != AVATAR_RADIO_FD && dup2(fd, AVATAR_RADIO_FD) < 0) return -1;
    return fcntl(AVATAR_RADIO_FD, F_SETFD, 0);
}

static inline int avatar_has_radio(void) {
    struct stat fd, file;
    return fstat(AVATAR_RADIO_FD, &fd) == 0 && lstat(TG_RADIO_LOCK, &file) == 0 &&
           S_ISREG(file.st_mode) && fd.st_dev == file.st_dev && fd.st_ino == file.st_ino &&
           fcntl(AVATAR_RADIO_FD, F_SETFD, FD_CLOEXEC) == 0 &&
           flock(AVATAR_RADIO_FD, LOCK_EX | LOCK_NB) == 0;
}
#endif
