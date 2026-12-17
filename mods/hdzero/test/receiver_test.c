// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include <sys/wait.h>
#include "../guard.h"
#include "../launch.h"
#include "../view/retry.h"

static void bands(void)
{
    char empty[] = "";
    hdz_launch cfg = hdz_config(empty);
    assert(!cfg.dsp && cfg.gain == 12 && cfg.osd == 1);
    assert(!strcmp(hdz_tune_band(cfg, 0, 2), "auto"));

    char automatic[] = "engine=Sparrow2 DSP\nband=Auto\ngain=8\nosd=0\n";
    cfg = hdz_config(automatic);
    assert(cfg.dsp && cfg.gain == 8 && !cfg.osd);
    assert(!hdz_tune_band(cfg, 0, 2));
    assert(!hdz_tune_band(cfg, 1, 0));
    assert(!strcmp(hdz_tune_band(cfg, 1, 1), "narrow"));
    assert(!strcmp(hdz_tune_band(cfg, 1, 2), "wide"));

    char manual[] = "band=Narrow\r\nengine=Sparrow2 DSP\r\n";
    cfg = hdz_config(manual);
    assert(cfg.dsp && !strcmp(hdz_tune_band(cfg, 1, 2), "narrow"));
    char cpu[] = "engine=CPU\nband=Wide\n";
    cfg = hdz_config(cpu);
    assert(!cfg.dsp && !strcmp(hdz_tune_band(cfg, 1, 1), "wide"));

    /* A silent manual tune restarts on its own band. Auto tries the other
     * decoder only after both lock and the last displayed picture are stale. */
    const uint64_t start = 10000000u, due = start + 3000000u;
    assert(hdz_retry_after_loss(0, due, start, 0) == HDZ_RESTART);
    assert(hdz_retry_after_loss(1, due-1, start, 0) == HDZ_STAY);
    assert(hdz_retry_after_loss(1, due, start, 0) == HDZ_ALTERNATE);
    assert(hdz_retry_after_loss(1, due, start+1, 0) == HDZ_STAY);
    assert(hdz_retry_after_loss(1, due, start, start+1) == HDZ_STAY);
    assert(hdz_retry_after_loss(1, due, start, due+1) == HDZ_STAY);
    assert(hdz_retry_after_loss(1, due+1, start, start+1) == HDZ_ALTERNATE);
}

static void permit(void)
{
    int64_t until = 0;
    assert(hdz_idle(0, 0, 0, &until));
    assert(!hdz_idle(1, 1, 100, &until));
    assert(!hdz_idle(0, 0, 100 + TG_HDZERO_LINK_GRACE_MS - 1, &until));
    assert(hdz_idle(0, 0, 100 + TG_HDZERO_LINK_GRACE_MS, &until));
    assert(!hdz_idle(1, 1, 20000, &until));
    assert(hdz_idle(1, 0, 20250, &until));
    assert(!hdz_idle(0, 1, 20500, &until));

    const char *path = "ready.lock";
    assert(!hdz_permitted(path));
    int fd = open(path, O_CREAT | O_RDWR, 0600);
    assert(fd >= 0 && !hdz_permitted(path));
    struct flock lk = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    assert(fcntl(fd, F_SETLK, &lk) == 0);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) _exit(hdz_permitted(path) ? 0 : 1);
    int st;
    assert(waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    close(fd);
    assert(!hdz_permitted(path));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "bands")) bands();
    else permit();
}
