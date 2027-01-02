// SPDX-License-Identifier: AGPL-3.0-or-later
/* Use the real dialog, menu, child pipes, stop signal and session loop.
 * The display is memory and the child only sends a synthetic status line. */
#include "tg_music_contract.h"
#undef TG_N3_UI_SHM
#undef TG_N3_FLAG
#define TG_N3_UI_SHM "screen"
#define TG_N3_FLAG "music"
#define N3_DIR "."
#define N3_QUICK_MS 5000
#define AVATAR_VERSION "host"
#ifdef __APPLE__
#include <sys/random.h>
#include <unistd.h>
#define pipe2(fds, flags) pipe(fds)
#endif
#define main session_main
#include "../n3/session.c"
#undef main
#include <assert.h>

static tg_ui ui;
static int allowed, accept, keys, opened, closed, restored, exiting, restore_error, armed;

int n3_target(pid_t daemon) { return daemon == getppid() && allowed; }
uint32_t avatar_frame(void) { return 0; }
int n3_link(int argc, char **argv, pid_t parent, pid_t daemon) {
    assert(parent == getppid() && daemon == daemon_pid && accept && keys == 2);
    assert(argc > 2 && !strcmp(argv[1], "ml-link"));
    for (int i = 0; i < argc; i++) assert(strcmp(argv[i], "--view-pace") && strcmp(argv[i], "--fcc"));
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGINT);
    assert(!sigprocmask(SIG_BLOCK, &stop, NULL));
    alarm(5);
    const char *status = armed ? "ml-status link=wait ok=17 mv=15000 armed=1\n" : "ml-status link=wait ok=17\n";
    assert(write(STDOUT_FILENO, status, strlen(status)) == (ssize_t)strlen(status));
    int sig;
    assert(!sigwait(&stop, &sig) && sig == SIGINT);
    return 0;
}
int fpvos_radio_stock(void) {
    assert(exiting && !closed && waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    restored++;
    return restore_error;
}

void ui_log(tg_ui *s, char level, const char *fmt, ...) {}
void ui_state_message(tg_ui *s, const char *title, const char *text) {}
void ui_state_dropdown(tg_ui *s, const char *title, const char *const *opts, int n, int current, int sel) {}
void ui_state_detail(tg_ui *s, const char *title, const char *text, int first, int lines) {}
uint32_t *tg_ui_pixels(tg_ui *s) { return s->px; }
tg_ui *tg_ui_open(const char *app) { assert(!strcmp(app, "avatar")); opened++; return &ui; }
int tg_ui_present(tg_ui *s) { assert(s == &ui && !closed); return 0; }
void tg_ui_close(tg_ui *s) { assert(s == &ui && !closed); closed++; }
int tg_ui_key(tg_ui *s, int timeout) {
    if (timeout == -1) {
        assert(!said && !restored && keys < 2);
        keys++;
        return accept && keys == 1 ? TG_UI_LEFT : TG_UI_OK;
    }
    if (timeout == TG_AVATAR_CONFIRM_MS) {
        assert((restore_error || armed) && restored);
        return TG_UI_EXIT;
    }
    assert(accept && keys == 2);
    tgc_sleep_ms(2);
    if (!said || exiting) return TG_UI_NONE;
    assert(L.ok == 17 && !strcmp(L.link, "wait") && L.armed == armed);
    exiting = 1;
    return armed ? TG_UI_NONE : TG_UI_EXIT; /* armed telemetry must stop it without a key */
}

int main(int argc, char **argv) {
    assert(argc == 3);
    allowed = strcmp(argv[2], "refuse") != 0;
    accept = allowed && strcmp(argv[2], "cancel") != 0;
    restore_error = !strcmp(argv[2], "restore-error");
    armed = !strcmp(argv[2], "armed");
    ui.px = calloc((size_t)TG_UI_W * TG_UI_H, sizeof *ui.px);
    assert(ui.px && !ui_fonts_load(&ui, argv[1]));
    assert(session_main() == (!allowed || restore_error || armed));
    assert(opened == allowed && closed == opened && keys == allowed + accept);
    assert(restored == accept && exiting == accept);
    if (!accept) assert(access(DATA_DIR, F_OK) && errno == ENOENT);
    ui_fonts_free(&ui);
    free(ui.px);
    return 0;
}
