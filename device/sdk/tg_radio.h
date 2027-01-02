// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef TG_RADIO_H
#define TG_RADIO_H

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include "tg_contract.h"

#ifndef TG_RADIO_LOCK
#define TG_RADIO_LOCK TG_PATH_RUN "/" TG_FILE_RADIO_LOCK
#endif

/* Analog, HDZero and Open Avatar share one radio. Hold through restoration, then close.
 * Never unlink the file: another receiver may already have opened it. */
static inline int tg_radio_claim(void)
{
    int fd = open(TG_RADIO_LOCK, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
    int err = errno;
    close(fd);
    errno = err;
    return -1;
}

#endif
