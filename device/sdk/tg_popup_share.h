/* The console can pass a fixed-size anonymous card to core.display. The inode
 * of the empty run/display/popup file ties it to one opening of the console.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TG_POPUP_SHARE_H
#define TG_POPUP_SHARE_H

#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define TG_POPUP_SEALS (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)

static inline int tg_popup_send(int sock, int fd, uint64_t ino) {
    struct iovec part = { &ino, sizeof ino };
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr msg = { .msg_iov = &part, .msg_iovlen = 1, .msg_control = control.bytes, .msg_controllen = sizeof control.bytes };
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof fd);
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    return sendmsg(sock, &msg, MSG_DONTWAIT | MSG_NOSIGNAL) == sizeof ino;
}

/* Receive at most one descriptor. A stale card from a closed popup is discarded.
 * A shrinkable file would allow a SIGBUS in the display process. */
static inline int tg_popup_receive(int sock, uint64_t ino) {
    uint64_t tag;
    struct iovec part = { &tag, sizeof tag };
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control;
    struct msghdr msg = { .msg_iov = &part, .msg_iovlen = 1, .msg_control = control.bytes, .msg_controllen = CMSG_LEN(sizeof(int)) };
    ssize_t n = recvmsg(sock, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0) return -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS || c->cmsg_len != CMSG_LEN(sizeof(int))) return -1;
    int fd;
    memcpy(&fd, CMSG_DATA(c), sizeof fd);
    int seals = fcntl(fd, F_GET_SEALS);
    if (n == sizeof tag && tag == ino && !(msg.msg_flags & (MSG_CTRUNC | MSG_TRUNC)) &&
        seals >= 0 && (seals & TG_POPUP_SEALS) == TG_POPUP_SEALS) return fd;
    close(fd);
    return -1;
}

/* Writer, after publishing a frame: end the reader's wait. */
static inline void tg_popup_wake(uint32_t *seq) { syscall(SYS_futex, seq, FUTEX_WAKE, 1, NULL, NULL, 0); }

/* Reader: sleep for t, or until the writer publishes a frame after `seen`, the sequence number read last.
 * Where the kernel refuses the wait it is a plain sleep. */
static inline void tg_popup_wait(const uint32_t *seq, uint32_t seen, const struct timespec *t) {
    if (syscall(SYS_futex, seq, FUTEX_WAIT, seen, t, NULL, 0) < 0 && errno != EAGAIN && errno != ETIMEDOUT && errno != EINTR)
        nanosleep(t, NULL);
}
#endif
