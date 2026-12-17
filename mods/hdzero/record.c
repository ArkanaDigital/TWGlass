// SPDX-License-Identifier: AGPL-3.0-or-later
/* G3 build 38460. DJI records the composed screen. Keep DJI's own frame
 * rate and file times, including when Analog is installed alongside us. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <stdint.h>
#include <time.h>
#include "tg_status.h"
#include "tg_hdzero_contract.h"
#include "record.h"

enum { IDLE = 1, STARTING, RECORDING, STOPPING };
static struct {
    void **instance;
    void *(*get)(void);
    int (*start)(void *), (*stop)(void *), (*state)(void *);
} R;
static struct {
    void *manager;
    long pid;
    unsigned long long start;
    int64_t deadline;
    int stopping;
} owner;
static char request[256], state[256], status[256];
static int visible;
static const char *last;

int hdz_record_visible(void) { return __atomic_load_n(&visible, __ATOMIC_ACQUIRE); }

void hdz_record_init(const char *run, int indicator)
{
    if (!run[0]) return;
    snprintf(request, sizeof request, "%s/" TG_HDZERO_REC_REQUEST, run);
    snprintf(state, sizeof state, "%s/" TG_HDZERO_REC_STATE, run);
    snprintf(status, sizeof status, "%s/" TG_HDZERO_STATUS_FILE, run);
    unlink(request);
    unlink(state);
    if (!indicator) return;
    R.instance = dlsym(RTLD_DEFAULT, "_ZN13RecordManager9mInstanceE");
    *(void **)&R.get = dlsym(RTLD_DEFAULT, "_ZN13RecordManager11getInstanceEv");
    *(void **)&R.start = dlsym(RTLD_DEFAULT, "_ZN13RecordManager11startRecordEv");
    *(void **)&R.stop = dlsym(RTLD_DEFAULT, "_ZN13RecordManager10stopRecordEv");
    *(void **)&R.state = dlsym(RTLD_DEFAULT, "_ZN13RecordManager11getRecStateEv");
}

/* Commands are single-use and bound to the viewer that opened the quick bar.
 * run/ survives a crash. An old button press must never start a new clip. */
enum { NONE, START, STOP };
static int take_request(const tg_status *s, int64_t now)
{
    char buf[96], action[8], extra;
    long pid;
    unsigned long long start;
    long long when;
    if (tg_status_read(request, buf, sizeof buf) || unlink(request)) return NONE;
    if (sscanf(buf, "%7s %ld %llu %lld %c", action, &pid, &start, &when, &extra) != 4 ||
        !s || s->pid != pid || s->start != start || when < now - TG_HDZERO_REC_REQUEST_MS || when > now)
        return NONE;
    return !strcmp(action, "start") ? START : !strcmp(action, "stop") ? STOP : NONE;
}

static const char *step(const tg_status *s, int command, int64_t now)
{
    if (!R.instance || !R.get || !R.start || !R.stop || !R.state) return "Unavailable";
    void *rm = *R.instance;
    if (!rm && command == START && s) rm = R.get();
    int rec = rm ? R.state(rm) : IDLE;
    if (owner.manager) {
        if (owner.manager != rm || rec == STOPPING) {
            owner.manager = NULL;
            return rec == STOPPING ? "Stopping" : "Error";
        }
        if (rec == IDLE) {
            if (now < owner.deadline && !owner.stopping) return "Starting";
            owner.manager = NULL;
            return owner.stopping ? "Idle" : "Error";
        }
        if (rec != STARTING && rec != RECORDING) {
            owner.manager = NULL;
            return "Error";
        }
        owner.deadline = 0;
        if (owner.stopping) return "Stopping";
        if (!s || s->pid != owner.pid || s->start != owner.start || command == STOP) {
            if (!R.stop(rm)) { owner.stopping = 1; return "Stopping"; }
        }
        return rec == RECORDING ? "REC" : "Starting";
    }
    if (rec != IDLE) return "Busy";
    if (command != START) return last && !strcmp(last, "Error") ? "Error" : "Idle";
    if (!s || s->tone != TG_TONE_GREEN || strcmp(s->shortv, "Live")) return "No video";
    if (!rm || R.start(rm)) return "Error";
    owner.manager = rm;
    owner.pid = s->pid;
    owner.start = s->start;
    owner.deadline = now + TG_HDZERO_REC_START_MS;
    owner.stopping = 0;
    return "Starting";
}

void hdz_record_step(int viewing)
{
    if (!request[0]) return;
    if (!viewing && !owner.manager) {
        if (last) { unlink(request); unlink(state); last = NULL; }
        return;
    }
    static struct stat stamp;
    static tg_status viewer;
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    const tg_status *s = viewing && tg_status_load(status, &stamp, &viewer) >= 0 &&
                         viewer.pid > 1 && viewer.start && tg_status_writer_alive(&viewer) ? &viewer : NULL;
    const char *label = step(s, take_request(s, now), now);
    __atomic_store_n(&visible, !strcmp(label, "REC"), __ATOMIC_RELEASE);
    if ((!last || strcmp(label, last)) && !tg_status_store(state, label)) last = label;
}
