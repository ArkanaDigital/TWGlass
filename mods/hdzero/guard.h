// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_GUARD_H
#define HDZ_GUARD_H

#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include "tg_contract.h"
#include "tg_hdzero_contract.h"

#define HDZ_READY TG_PATH_RUN "/" TG_HDZERO_READY_LOCK

/* Match Analog's grace after losing an armed aircraft. Unknown or stale
 * telemetry never grants permission. Only the UI thread updates until. */
static inline int hdz_idle(int connected, int motors, int64_t now, int64_t *until)
{
    if (motors) *until = now + TG_HDZERO_LINK_GRACE_MS;
    else if (connected) *until = 0;
    return now >= *until;
}

/* A stale file cannot authorize a start. The preload holds the write lock
 * only while it sees a disarmed aircraft or an idle radio. */
static inline int hdz_permitted(const char *path)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 0;
    struct flock lk = { .l_type = F_RDLCK, .l_whence = SEEK_SET };
    int ok = fcntl(fd, F_GETLK, &lk) == 0 && lk.l_type == F_WRLCK;
    close(fd);
    return ok;
}
#endif
