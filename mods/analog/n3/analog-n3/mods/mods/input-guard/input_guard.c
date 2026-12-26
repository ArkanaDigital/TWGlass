/*
 * mod_input-guard — suppress stock EW input while AnalG3N menu or Analog video is active
 * (original code).
 *
 * Kernel EVIOCGRAB is denied by SELinux, so stock input is suppressed cleanly at
 * libew_gls.so's PLT boundary (verified R_AARCH64_JUMP_SLOT on Goggles 3 01.00.1600
 * and Goggles N3 01.00.0900):
 *
 *     void EwBspKeyEventProcess  (void *, void *, void *, void *);
 *     void EwBspTouchEventProcess(void *, void *, void *, void *, void *);
 *
 * MUST be listed in LD_PRELOAD alongside libodji_loader.so (same path as
 * ODJI_MODS_DIR so Bionic deduplicates dlopen). While suppressed (any flag file
 * present or within the 250 ms post-close cooldown), we ALSO drain
 * EwBspGetKeyCommand / EwBspGetTouchEvent so queued presses never replay into
 * stock DJI UI after closing our menu.
 *
 * Early LD_PRELOAD safety: no constructor runs fopen/pthread_create; the
 * interposition hot path uses only lock-free atomics and raw syscalls.
 *
 * License: GPL-3.0-or-later; contains MIT code (c) 2026 LAP87 (OpenDJI), see LICENSE.MIT.
 * Original code; no vendor code is copied.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdarg.h>
#include <time.h>

#include "../../api.h"

#define IG_STATE_DIR  "/data/local/tmp/odji"
#define IG_FLAG       IG_STATE_DIR "/overlay-on"
#define IG_FLAG_ANLG  IG_STATE_DIR "/analog-on"
#define IG_FLAG_POP   "/tmp/odji-rf-popup.txt"
#define IG_FLAG_VID   "/tmp/odji-sdr-canvas.bin"
#define IG_FLAG_SHM   "/tmp/odji-sdr-shm.bin"
#define IG_FLAG_MUSIC IG_STATE_DIR "/music-on"
#define IG_LOG        IG_STATE_DIR "/input-guard.log"
#define IG_STATE      IG_STATE_DIR "/input-guard.state"

#define IG_JUMP_LEN     16
#define IG_COOLDOWN_MS  250L
#define IG_AWAKE_MS     250L

/* ------------------------------------------------------------- pure logic */

int ig_should_suppress(int flag_present)
{
    return flag_present ? 1 : 0;
}

/* Stateful cooldown decision: while flag_present is true, extend
 * *suppress_until_ms = now_ms + cooldown_ms and suppress. Once cleared,
 * keep suppressing until now_ms > *suppress_until_ms so the final BACK
 * key-up cannot trigger stock DJI UI right as the menu closes. */
int ig_should_suppress_timed(int flag_present, long now_ms,
                             long *suppress_until_ms, long cooldown_ms)
{
    if (!suppress_until_ms) return flag_present ? 1 : 0;
    if (flag_present) {
        if (now_ms > 0) *suppress_until_ms = now_ms + cooldown_ms;
        return 1;
    }
    long until = *suppress_until_ms;
    if (until > 0 && now_ms > 0 && now_ms <= until)
        return 1;
    return 0;
}

/* ldr x16, #8 ; br x16 ; .quad target  — a 16-byte absolute branch.
 * Kept for the host test and older loaders; the live path uses PLT interposition. */
void ig_encode_jump(uint8_t out[IG_JUMP_LEN], uint64_t target)
{
    uint32_t insn[2];
    insn[0] = 0x58000050u; /* ldr x16, #8  (literal at PC+8) */
    insn[1] = 0xD61F0200u; /* br  x16 */
    memcpy(out, insn, 8);
    memcpy(out + 8, &target, 8);
}

/* saved original prologue (16 B) followed by a jump back to target+16. */
void ig_build_trampoline(uint8_t out[32], const uint8_t saved[IG_JUMP_LEN],
                         uint64_t resume)
{
    memcpy(out, saved, IG_JUMP_LEN);
    ig_encode_jump(out + IG_JUMP_LEN, resume);
}

/* Copy the original prologue out, then overwrite the target with a jump. */
void ig_patch(uint8_t *code, uint64_t target, uint8_t saved[IG_JUMP_LEN])
{
    memcpy(saved, code, IG_JUMP_LEN);
    ig_encode_jump(code, target);
}

/* DJI's UI counts as idle while a view of ours is open: it sees neither keys nor an aircraft. After 40 s it warns, behind
 * our picture, and 60 s later it switches the goggles off (N3 01.00.0900). Held as on Goggles 3 (mods/hdzero/stock_ui.c):
 * its busy state stops those timers and its motion check. No reason of our own: DJI's UI takes one for a liveview. */
enum { IG_BUSY = 3, IG_SWITCHING_OFF = 6 };     /* MxPowerManagement::IdleManager's */
typedef struct {
    void *object, *class;
    void *(*get)(void *, void *);
    int (*state)(void *), (*reason)(void *);
    void (*busy)(void *), (*leave)(void *);
} ig_idle_t;

/* Again and again while a view is open: whatever ends the state, the next round sets it again. */
void ig_stay_awake(const ig_idle_t *u, int on, int *held)
{
    if (!on && !*held) return;
    void *idle = u->get(u->object, u->class);
    if (!idle) return;
    const int state = u->state(idle);
    if (on && state != IG_BUSY && state < IG_SWITCHING_OFF) u->busy(idle);
    if (!on && state == IG_BUSY && !(u->reason(idle) & 0xff)) u->leave(idle);
    *held = on;
}

/* ------------------------------------------------------------- runtime ---- */

#if defined(__aarch64__) && !defined(ODJI_INPUT_TEST)

#include <pthread.h>
#include <dlfcn.h>
#include <sys/syscall.h>

#define IG_AT_FDCWD (-100)

typedef void (*ew_process_fn)(void *, void *, void *, void *);
typedef void (*ew_process5_fn)(void *, void *, void *, void *, void *);
typedef int  (*ew_get_key_fn)(void *, void *);
typedef int  (*ew_get_touch_fn)(void *, void *, void *);

static volatile int g_run;
static pthread_t g_thread;
static volatile unsigned long g_suppressed;
static volatile unsigned long g_drained;
static volatile unsigned long g_forwarded;
static volatile unsigned long g_key_calls;
static volatile unsigned long g_touch_calls;
static volatile int g_key_missing;
static volatile int g_touch_missing;
static volatile long g_suppress_until_ms;
static ew_process_fn   g_key_real;
static ew_process5_fn  g_touch_real;
static ew_get_key_fn   g_get_key;
static ew_get_touch_fn g_get_touch;
static volatile long g_home_since_ms;     /* DJI's UI has been on its home screen since then; 0: it is not */
static volatile int g_home_sym = -1;      /* the UI's symbols for it: -1 not looked up, 0 missing, 1 found */
static volatile unsigned long g_home_calls;

static void ig_log(const char *fmt, ...)
{
    va_list ap;
    FILE *f = fopen(IG_LOG, "a");
    if (!f) return;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int ig_exists(const char *path)
{
    return syscall(SYS_faccessat, IG_AT_FDCWD, path, F_OK, 0) == 0;
}

static long ig_now_ms(void)
{
    struct timespec ts;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long)ts.tv_sec * 1000L + (long)(ts.tv_nsec / 1000000L);
}

static int ig_flag_on(void)
{
    return (ig_exists(IG_FLAG)      ||
            ig_exists(IG_FLAG_ANLG) ||
            ig_exists(IG_FLAG_POP)  ||
            ig_exists(IG_FLAG_VID)  ||
            ig_exists(IG_FLAG_SHM)  ||
            ig_exists(IG_FLAG_MUSIC));
}

static int ig_check_suppress(void)
{
    int flag = ig_flag_on();
    long now = ig_now_ms();
    long until = __atomic_load_n(&g_suppress_until_ms, __ATOMIC_ACQUIRE);
    long next = until;
    int sup = ig_should_suppress_timed(flag, now, &next, IG_COOLDOWN_MS);
    if (next != until)
        __atomic_store_n(&g_suppress_until_ms, next, __ATOMIC_RELEASE);
    return sup;
}

/* Resolve real libew_gls / libewplatform_unity symbols lazily on first call. */
static ew_process_fn ig_resolve(ew_process_fn *slot, const char *name,
                                volatile int *missing)
{
    ew_process_fn f = *slot;
    if (f) return f;
    f = (ew_process_fn)dlsym(RTLD_NEXT, name);
    if (f) {
        *slot = f;
        *missing = 0;
    } else {
        *missing = 1;
    }
    return f;
}

/* CoreGroup's Focus field, as Goggles 3's core.display reads it (device/core/display/display.c) */
#define IG_GROUP_FOCUS 0x98
#define IG_FOCUS_LOGS  24

static void *volatile g_root;   /* the UI's root group */

/* The UI asks this a few times a second (N3 01.00.0900: about 7), every time with its root. */
__attribute__((visibility("default")))
int CoreRoot__DoesNeedUpdate(void *root)
{
    static int (*real)(void *);
    if (!real) real = (int (*)(void *))dlsym(RTLD_NEXT, "CoreRoot__DoesNeedUpdate");
    __atomic_store_n(&g_root, root, __ATOMIC_RELAXED);
    return real ? real(root) : 0;
}

/* DJI's home screen, found as on Goggles 3: the UI's root has its key focus on its DuOSDView
 * child only there (its menu, panels and dialogs take the focus), and only there DJI's own
 * cursor-key handler ignores LEFT (N3 01.00.0900: same symbols and offset, 24 views, 2026-12-17).
 * UI thread, every round of its loop. The focus value is never dereferenced: it is compared with
 * the root's children, so a different layout on another firmware reads as "not home". */
static void ig_sample_home(void)
{
    static int (*count)(void *);
    static void *(*at)(void *, int);
    static void *vmt_osdview, *last_focus;
    static unsigned logged;
    void *root = __atomic_load_n(&g_root, __ATOMIC_RELAXED);
    if (!root || !g_home_sym) return;
    __atomic_add_fetch(&g_home_calls, 1, __ATOMIC_RELAXED);
    if (g_home_sym < 0) {
        count = (int (*)(void *))dlsym(RTLD_DEFAULT, "CoreGroup_CountViews");
        at = (void *(*)(void *, int))dlsym(RTLD_DEFAULT, "CoreGroup_GetViewAtIndex");
        vmt_osdview = dlsym(RTLD_DEFAULT, "__vmt_DuOSDView");
        g_home_sym = count && at && vmt_osdview;
        if (!g_home_sym) {
            ig_log("home: UI symbols missing; LEFT opens the console in analog view only");
            return;
        }
    }
    void *focus = *(void **)((char *)root + IG_GROUP_FOCUS), *vmt = NULL;
    int n = count(root);
    for (int i = 0; i < n && i < 64 && !vmt; i++) {
        void *v = at(root, i);
        if (v && v == focus) vmt = *(void **)v;
    }
    long since = __atomic_load_n(&g_home_since_ms, __ATOMIC_RELAXED);
    if ((vmt == vmt_osdview) != (since != 0))
        __atomic_store_n(&g_home_since_ms, since ? 0 : ig_now_ms(), __ATOMIC_RELAXED);
    if (focus != last_focus && logged < IG_FOCUS_LOGS) {   /* the first ones only: the log is never trimmed */
        Dl_info di;
        last_focus = focus;
        logged++;
        ig_log("home: focus -> %s (%d views)", vmt && dladdr(vmt, &di) && di.dli_sname ? di.dli_sname :
               focus ? "not a view of the root" : "none", n);
    }
}

static volatile int g_idle_sym = -1;    /* as g_home_sym, for DJI's idle manager */
static volatile int g_awake;

/* UI thread, every round of its loop. The picture's file is there from a view's start to its end. */
static void ig_hold_awake(void)
{
    static ig_idle_t u;
    static long next;
    static int held;
    const long now = ig_now_ms();
    if (!g_idle_sym || now < next) return;
    next = now + IG_AWAKE_MS;
    if (g_idle_sym < 0) {
        u.object = dlsym(RTLD_DEFAULT, "DuPowerManagementgIdleManager");
        u.class = dlsym(RTLD_DEFAULT, "__vmt_DuPowerManagementIdleManager");
        u.get = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "EwGetAutoObject");
        u.state = (int (*)(void *))dlsym(RTLD_DEFAULT, "MxPowerManagementIdleManager_OnGetState");
        u.reason = (int (*)(void *))dlsym(RTLD_DEFAULT, "MxPowerManagementIdleManager_Busy");
        u.busy = (void (*)(void *))dlsym(RTLD_DEFAULT, "MxPowerManagementIdleManager_onBecomeBusy");
        u.leave = (void (*)(void *))dlsym(RTLD_DEFAULT, "MxPowerManagementIdleManager_onLeaveBusy");
        g_idle_sym = u.object && u.class && u.get && u.state && u.reason && u.busy && u.leave;
        if (!g_idle_sym) {
            ig_log("idle: UI symbols missing; DJI switches the goggles off while analog or HDZero is open");
            return;
        }
    }
    ig_stay_awake(&u, ig_exists(IG_FLAG_SHM) || ig_exists(IG_FLAG_VID) || ig_exists(IG_FLAG_MUSIC), &held);
    if (held == g_awake) return;
    g_awake = held;
    ig_log(held ? "idle: held awake" : "idle: DJI's own again");
}

/* For sdr-view's LEFT key: how long DJI's UI has been on its home screen, in ms; -1: it is not.
 * The time matters: LEFT at the top of DJI's menu closes it, and sdr-view reads that same press
 * from the kernel a little later, when the UI is already home. */
__attribute__((visibility("default")))
long odji_ui_home_ms(void)
{
    long since = __atomic_load_n(&g_home_since_ms, __ATOMIC_RELAXED);
    return since ? ig_now_ms() - since : -1L;
}

__attribute__((visibility("default")))
void EwBspKeyEventProcess(void *a, void *b, void *c, void *d)
{
    __atomic_add_fetch(&g_key_calls, 1, __ATOMIC_RELAXED);
    ig_sample_home();
    ig_hold_awake();
    if (ig_check_suppress()) {
        __atomic_add_fetch(&g_suppressed, 1, __ATOMIC_RELAXED);
        /* Drain InputAgent's key queue so presses made while AnalG3N menu is
         * open do NOT replay into stock DJI UI after the menu closes! */
        ew_get_key_fn gk = g_get_key;
        if (!gk) {
            gk = (ew_get_key_fn)dlsym(RTLD_NEXT, "EwBspGetKeyCommand");
            if (gk) g_get_key = gk;
        }
        if (gk && b && c) {
            int guard = 0;
            while (guard++ < 64 && gk(b, c) == 0) {
                __atomic_add_fetch(&g_drained, 1, __ATOMIC_RELAXED);
            }
        }
        return;
    }
    ew_process_fn f = ig_resolve(&g_key_real, "EwBspKeyEventProcess",
                                 &g_key_missing);
    if (!f) return;
    __atomic_add_fetch(&g_forwarded, 1, __ATOMIC_RELAXED);
    f(a, b, c, d);
}

__attribute__((visibility("default")))
void EwBspTouchEventProcess(void *a, void *b, void *c, void *d, void *e)
{
    __atomic_add_fetch(&g_touch_calls, 1, __ATOMIC_RELAXED);
    if (ig_check_suppress()) {
        __atomic_add_fetch(&g_suppressed, 1, __ATOMIC_RELAXED);
        ew_get_touch_fn gt = g_get_touch;
        if (!gt) {
            gt = (ew_get_touch_fn)dlsym(RTLD_NEXT, "EwBspGetTouchEvent");
            if (gt) g_get_touch = gt;
        }
        if (gt && b && c && d) {
            int guard = 0;
            while (guard++ < 64 && gt(b, c, d) == 0) {
                __atomic_add_fetch(&g_drained, 1, __ATOMIC_RELAXED);
            }
        }
        return;
    }
    ew_process5_fn f = g_touch_real;
    if (!f) {
        f = (ew_process5_fn)dlsym(RTLD_NEXT, "EwBspTouchEventProcess");
        if (f) { g_touch_real = f; g_touch_missing = 0; }
        else { g_touch_missing = 1; return; }
    }
    __atomic_add_fetch(&g_forwarded, 1, __ATOMIC_RELAXED);
    f(a, b, c, d, e);
}

/* Export the native loader name too, for completeness. */
__attribute__((visibility("default")))
void natartos_EwBspKeyEventProcess(void *a, void *b, void *c, void *d)
{
    EwBspKeyEventProcess(a, b, c, d);
}

static void ig_write_state(void)
{
    FILE *f = fopen(IG_STATE, "w");
    if (!f) return;
    fprintf(f, "key_calls=%lu touch_calls=%lu suppressed=%lu drained=%lu forwarded=%lu "
               "key_real=%d touch_real=%d flag=%d home=%d home_sym=%d home_calls=%lu awake=%d idle_sym=%d\n",
            g_key_calls, g_touch_calls, g_suppressed, g_drained, g_forwarded,
            g_key_missing ? 0 : 1, g_touch_missing ? 0 : 1, ig_flag_on(), g_home_since_ms != 0, g_home_sym, g_home_calls,
            g_awake, g_idle_sym);
    fclose(f);
}

static void *ig_worker(void *arg)
{
    (void)arg;
    for (;;) {
        ig_write_state();
        if (!g_run) break;
        usleep(1000 * 1000);
    }
    return NULL;
}

static int ig_start(void)
{
    if (g_run) return 0;
    g_run = 1;
    ig_log("init: PLT interposition + queue drain (cooldown=%ldms)", IG_COOLDOWN_MS);
    if (pthread_create(&g_thread, NULL, ig_worker, NULL) != 0) {
        ig_log("pthread_create failed");
        g_run = 0;
        return 1;
    }
    return 0;
}

static void ig_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thread, NULL);
    ig_log("exit");
}

static int mod_init(void) { return ig_start(); }
static void mod_exit(void) { ig_stop(); }

static int mod_register_menu(const char *label, odji_menu_cb cb, void *ud)
{
    (void)cb;
    (void)ud;
    ig_log("menu register requested (%s)", label ? label : "?");
    return 0;
}

static const odji_mod_t MOD = {
    .name = "input-guard",
    .version = "0.3.0",
    .api_version = ODJI_MOD_API_VERSION,
    .init = mod_init,
    .exit = mod_exit,
    .register_menu = mod_register_menu,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void)
{
    return &MOD;
}

ODJI_MOD_API_EXPORT int natartos_mod_init(void *(*loader_dlsym)(void *,
                                                               const char *))
{
    (void)loader_dlsym;
    ig_start();
    return 0;
}

#endif /* __aarch64__ && !ODJI_INPUT_TEST */
