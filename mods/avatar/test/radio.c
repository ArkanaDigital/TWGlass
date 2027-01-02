// SPDX-License-Identifier: AGPL-3.0-or-later
/* Real process and file locks. The two routines that touch hardware are stubs. */
#include <assert.h>
#include <sys/wait.h>
#define TG_RADIO_LOCK "radio.lock"
#include "avatar_radio.h"
#undef AVATAR_READY
#define AVATAR_READY "idle.lock"
#undef TG_AVATAR_BOOT_ID
#define TG_AVATAR_BOOT_ID "boot"
#include "../service/fpvos_session.c"

static int loads, restores, fail;
const char *fpvos_run_root(void) { return "."; }
int s2_radio_stock(int wait) { assert(wait); restores++; return fail; }
int s2_radio_load_volatile(const s2_load_plan *plan, const volatile int *stop) {
    assert(plan && !*stop);
    loads++;
    return fail;
}

static void check_child(pid_t child) {
    int st;
    assert(child > 0 && waitpid(child, &st, 0) == child);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

int main(int argc, char **argv) {
    int stop = 0;
    s2_load_plan plan = {0};
    if (argc > 1) {
        assert(avatar_has_radio() && tg_radio_claim() < 0);
        assert(avatar_permitted(AVATAR_READY));
        stop = 1;
        assert(fpvos_radio_load(&plan, &stop) && !loads);
        stop = 0;
        fail = -1;
        assert(fpvos_radio_load(&plan, &stop) && loads == 1);
        assert(fpvos_radio_stock() && restores == 1);
        fail = 0;
        assert(!fpvos_radio_stock() && restores == 2);
        assert(!fpvos_radio_stock() && restores == 2);
        assert(!fpvos_radio_load(&plan, &stop) && loads == 2);
        return 0; /* a killed receiver can leave a marker behind */
    }
    int64_t until = 0;
    assert(!avatar_recent(0, 100));
    assert(avatar_recent(100, 100 + TG_AVATAR_SAMPLE_AGE_MS));
    assert(!avatar_recent(100, 101 + TG_AVATAR_SAMPLE_AGE_MS));
    assert(avatar_idle(0, 0, 1, &until));
    assert(!avatar_idle(1, 1, 100, &until));
    assert(!avatar_idle(0, 0, 99 + TG_AVATAR_LINK_GRACE_MS, &until));
    assert(avatar_idle(0, 0, 100 + TG_AVATAR_LINK_GRACE_MS, &until));
    assert(!avatar_idle(0, 1, 20000, &until));
    assert(avatar_idle(1, 0, 20010, &until));

    assert(!mkdir("avatar", 0700));
    assert(!tg_status_store(TG_AVATAR_BOOT_ID, "first\n"));
    assert(fpvos_radio_load(&plan, &stop) && !loads);
    assert(!fpvos_radio_stock() && !restores);
    int idle = open(AVATAR_READY, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    assert(idle >= 0 && !avatar_permitted(AVATAR_READY));
    assert(!avatar_has_radio()); /* unrelated file descriptor */
    struct flock lk = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    assert(fcntl(idle, F_SETLK, &lk) == 0);
    int radio = tg_radio_claim();
    assert(radio >= 0);
    pid_t child = fork();
    if (!child) {
        assert(!avatar_pass_radio(radio));
        execl(argv[0], argv[0], "viewer", (char *)NULL);
        _exit(127);
    }
    check_child(child);
    close(idle);
    assert(!avatar_permitted(AVATAR_READY));
    assert(!tg_status_store(TG_AVATAR_BOOT_ID, "second\n"));
    assert(!fpvos_radio_stock() && !restores);
    assert(tg_radio_claim() < 0);
    close(radio);
    assert(tg_radio_claim() >= 0);
}
