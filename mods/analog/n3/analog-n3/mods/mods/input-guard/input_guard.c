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

/* While our picture is on the display layer below DJI's UI, its menus open above it as on Goggles 3.
 * At DJI's home these keys of N3's joystick are TWGlass's; DOWN opens DJI's bar and RIGHT its left menu. */
static const int IG_OURS[] = { 106, 108, 158, 28 };      /* LEFT, UP, Back, OK */
#define IG_OPENS_MS  2000L      /* DJI's UI leaves its home that soon after the key that opens a menu (0.4 to 1.5 s seen) */
#define IG_CLOSED_MS 500L       /* the key that closed the menu is not ours: sdr-view reads it a little later */
typedef struct {
    int over;                   /* our picture is on the layer below */
    int shown;                  /* and a menu that the user opened is above it */
    long asked_ms, closed_ms;   /* DOWN or RIGHT pressed and nothing open yet, or 0; the menu closed */
    unsigned given;             /* keys of IG_OURS whose press DJI's UI got: so it gets the release */
} ig_over_t;

/* `home`: DJI's UI is on its home screen. What it opens there by itself stays covered. */
void ig_over_tick(ig_over_t *s, int over, int home, long now)
{
    const int was = s->shown;
    if (!over || now - s->asked_ms > IG_OPENS_MS) s->asked_ms = 0;
    s->over = over;
    s->shown = over && !home && (was || s->asked_ms);
    if (s->shown) s->asked_ms = 0;
    else if (was) s->closed_ms = over ? now : 0;
}

/* The keys are DJI's: its menu is open, was when the last one was pressed, or is about to open. */
int ig_over_theirs(const ig_over_t *s, long now)
{
    return s->shown || s->asked_ms || (s->closed_ms && now - s->closed_ms < IG_CLOSED_MS);
}

/* 1: DJI's UI gets this press or release. `k`: which of IG_OURS, or -1 */
int ig_over_key(ig_over_t *s, int k, int down, long now)
{
    if (k < 0) {
        if (down && s->over && !s->shown) s->asked_ms = now;
        return 1;
    }
    const unsigned bit = 1u << k;
    const int give = down ? !s->over || s->shown || s->asked_ms : !!(s->given & bit);
    s->given = down && give ? s->given | bit : s->given & ~bit;
    return give;
}

/* ------------------------------------------------------------- runtime ---- */

#if defined(__aarch64__) && !defined(ODJI_INPUT_TEST)

#include <pthread.h>
#include <dlfcn.h>
#include <sys/syscall.h>

#include "record.h"
#include "stock_ui.h"
#include "../../../../../../../device/core/display/bgsupp.h"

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

static volatile int g_over;         /* sdr-view: the picture is on the layer below DJI's UI */
static volatile int g_own_dvr;      /* and our own recorder runs */
static ig_over_t g_ui;              /* the UI thread's, others only read it */

static int ig_picture(void) { return ig_exists(IG_FLAG_SHM) || ig_exists(IG_FLAG_VID); }

static int ig_flag_on(void)
{
    return (ig_exists(IG_FLAG)      ||
            ig_exists(IG_FLAG_ANLG) ||
            ig_exists(IG_FLAG_POP)  ||
            (!g_ui.over && ig_picture()) ||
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
    ig_stay_awake(&u, ig_picture() || ig_exists(IG_FLAG_MUSIC), &held);
    if (held == g_awake) return;
    g_awake = held;
    ig_log(held ? "idle: held awake" : "idle: DJI's own again");
}

/* ---- DJI's menus over our picture (UI thread) ---- */

typedef struct { int32_t x1, y1, x2, y2; } ig_rect_t;
static struct {
    int (*count)(void *);
    void *(*at)(void *, int);
    int (*get_opacity)(void *);
    void (*set_opacity)(void *, int);
    void (*invalidate)(void *, ig_rect_t);
    int (*mapped)(int);
    void *vmt_wallpaper;
} g_ew;
static int g_ew_sym = -1;           /* as g_home_sym */

static int ig_ew_ready(void)
{
    if (g_ew_sym >= 0) return g_ew_sym;
    g_ew.count = (int (*)(void *))dlsym(RTLD_DEFAULT, "CoreGroup_CountViews");
    g_ew.at = (void *(*)(void *, int))dlsym(RTLD_DEFAULT, "CoreGroup_GetViewAtIndex");
    g_ew.get_opacity = (int (*)(void *))dlsym(RTLD_DEFAULT, "CoreGroup_OnGetOpacity");
    g_ew.set_opacity = (void (*)(void *, int))dlsym(RTLD_DEFAULT, "CoreGroup_OnSetOpacity");
    g_ew.invalidate = (void (*)(void *, ig_rect_t))dlsym(RTLD_DEFAULT, "CoreGroup__InvalidateArea");
    g_ew.mapped = (int (*)(int))dlsym(RTLD_DEFAULT, "EwGetMappedKey");
    g_ew.vmt_wallpaper = dlsym(RTLD_DEFAULT, "__vmt_DuBackgroundBackgroundLayer");
    g_ew_sym = g_home_sym != 0 && g_ew.count && g_ew.at && g_ew.get_opacity && g_ew.set_opacity && g_ew.invalidate &&
               g_ew.mapped && g_ew.vmt_wallpaper;
    if (!g_ew_sym) ig_log("menus: UI symbols missing; DJI's menus stay closed while analog or HDZero is open");
    return g_ew_sym;
}

/* Before and after DJI's UI takes its keys: a menu that they open is drawn in the same round. */
static void ig_ui_tick(void)
{
    static bg_supp wallpaper;
    static void *layer;
    void *root = __atomic_load_n(&g_root, __ATOMIC_RELAXED);
    ig_sample_home();
    if (!root || (!g_over && !g_ui.over) || !ig_ew_ready()) return;
    const int was = g_ui.shown;
    ig_over_tick(&g_ui, g_over, g_home_since_ms != 0, ig_now_ms());
    void *v = NULL;
    for (int i = 0, n = g_ew.count(root); i < n && i < 64 && !v; i++) {
        v = g_ew.at(root, i);
        if (v && *(void **)v != g_ew.vmt_wallpaper) v = NULL;
    }
    if (v != layer) wallpaper = (bg_supp){ 0, 0 };
    layer = v;
    bgsupp_tick(&wallpaper, g_ui.over, layer, g_ew.get_opacity, g_ew.set_opacity);
    if (g_ui.shown && !was) g_ew.invalidate(root, (ig_rect_t){ 0, 0, 1920, 1080 });   /* our HUD is in its buffers */
}

/* For sdr-view, each round: is the picture on the video layer, and does our own recorder run? */
__attribute__((visibility("default")))
void odji_ui_over_video(int on, int own_dvr)
{
    g_own_dvr = own_dvr;
    __atomic_store_n(&g_over, on, __ATOMIC_RELEASE);
}

/* A menu of DJI's is open over the picture: the UI layer is its own. */
__attribute__((visibility("default")))
int odji_ui_shown(void) { return __atomic_load_n(&g_ui.shown, __ATOMIC_ACQUIRE); }

/* The keys are DJI's, or were a moment ago */
__attribute__((visibility("default")))
int odji_ui_theirs(void)
{
    const ig_over_t s = { .shown = odji_ui_shown(), .closed_ms = __atomic_load_n(&g_ui.closed_ms, __ATOMIC_RELAXED),
                          .asked_ms = __atomic_load_n(&g_ui.asked_ms, __ATOMIC_RELAXED) };
    return ig_over_theirs(&s, ig_now_ms());
}

/* Each key on its way to DJI's UI */
__attribute__((visibility("default")))
int EwBspGetKeyCommand(uint32_t *key, uint8_t *down)
{
    ew_get_key_fn real = g_get_key;
    if (!real) g_get_key = real = (ew_get_key_fn)dlsym(RTLD_NEXT, "EwBspGetKeyCommand");
    if (!real) return -1;
    for (;;) {
        const int r = real(key, down);
        if (r || g_ew_sym <= 0) return r;
        int k = (int)(sizeof IG_OURS / sizeof IG_OURS[0]);
        while (--k >= 0 && g_ew.mapped(IG_OURS[k]) != (int)*key) {}
        if (ig_over_key(&g_ui, k, *down, ig_now_ms())) return 0;
    }
}

/* ---- DJI's Record over our picture: its recorder takes what the display shows (mods/analog/record.c) ---- */

int stock_ui_analog(void) { return g_ui.over; }

#define IG_REAL(ret, name, ...) \
    static ret (*real)(__VA_ARGS__); \
    if (!real) real = (ret (*)(__VA_ARGS__))dlsym(RTLD_NEXT, name)

/* Grey and dead without an aircraft. 0: white */
__attribute__((visibility("default")))
int DuQuickBarRecordCaptureItem_configFrameNumber(void *self)
{
    IG_REAL(int, "DuQuickBarRecordCaptureItem_configFrameNumber", void *);
    return g_ui.over || !real ? 0 : real(self);
}

__attribute__((visibility("default")))
int DuQuickBarRecordCaptureItemWithCamcap_configFrameNumber(void *self)
{
    IG_REAL(int, "DuQuickBarRecordCaptureItemWithCamcap_configFrameNumber", void *);
    return g_ui.over || !real ? 0 : real(self);
}

__attribute__((visibility("default")))
void DuQuickBarRecordCaptureItem_OnSetActive(void *self, unsigned char active)
{
    IG_REAL(void, "DuQuickBarRecordCaptureItem_OnSetActive", void *, unsigned char);
    if (real) real(self, g_ui.over ? (unsigned char)record_runs() : active);
}

__attribute__((visibility("default")))
void DuQuickBarRecordCaptureItem_onTap(void *self, void *sender)
{
    IG_REAL(void, "DuQuickBarRecordCaptureItem_onTap", void *, void *);
    if (!g_ui.over) { if (real) real(self, sender); return; }
    if (g_own_dvr && !record_runs()) ig_log("recording: not started, our own recorder runs");
    else record_press(RECORD_BY_QUICK_BAR, 0);
    DuQuickBarRecordCaptureItem_OnSetActive(self, 0);
}

static volatile long g_rec_since_ms;    /* DJI's recorder runs, started over our picture; 0: it does not */

/* For our HUD's REC sign and our own recorder: seconds, or -1 */
__attribute__((visibility("default")))
int odji_ui_recording_s(void)
{
    const long since = __atomic_load_n(&g_rec_since_ms, __ATOMIC_RELAXED);
    return since ? (int)((ig_now_ms() - since) / 1000) : -1;
}

static void ig_host_log(char level, const char *mod, const char *fmt, ...)
{
    char line[512];
    va_list ap;
    (void)level; (void)mod;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    ig_log("%s", line);
}

/* A round of the worker. The panel has 60 pictures a second with NTSC, PAL and HDZero alike, and the recorder takes them all. */
static void ig_record_step(void)
{
    const int on = g_ui.over || (g_rec_since_ms && ig_picture());
    record_step(on, on ? "\nstandard=NTSC\n" : NULL);
    if (!on || !record_runs()) g_rec_since_ms = 0;
    else if (!g_rec_since_ms) g_rec_since_ms = ig_now_ms();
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
    ig_ui_tick();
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
    if (g_ui.over) ig_ui_tick();
}

__attribute__((visibility("default")))
void EwBspTouchEventProcess(void *a, void *b, void *c, void *d, void *e)
{
    __atomic_add_fetch(&g_touch_calls, 1, __ATOMIC_RELAXED);
    if (ig_check_suppress() || (g_ui.over && !g_ui.shown)) {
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
               "key_real=%d touch_real=%d flag=%d home=%d home_sym=%d home_calls=%lu awake=%d idle_sym=%d "
               "over=%d shown=%d rec_s=%d\n",
            g_key_calls, g_touch_calls, g_suppressed, g_drained, g_forwarded,
            g_key_missing ? 0 : 1, g_touch_missing ? 0 : 1, ig_flag_on(), g_home_since_ms != 0, g_home_sym, g_home_calls,
            g_awake, g_idle_sym, g_ui.over, g_ui.shown, odji_ui_recording_s());
    fclose(f);
}

static void *ig_worker(void *arg)
{
    static const tg_host host = { .mod_id = "input-guard", .log = ig_host_log };
    (void)arg;
    record_start(&host);
    for (unsigned n = 0;; n++) {
        if (n % 4 == 0 || !g_run) ig_write_state();
        if (!g_run) break;
        ig_record_step();
        usleep(250 * 1000);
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
    .version = "0.4.0",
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
