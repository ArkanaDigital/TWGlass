// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "../record.c"

static int rec = IDLE, starts, stops, fail;
static void *instance = &rec;
static void *get_manager(void) { return instance; }
static int read_state(void *p) { assert(p == &rec); return rec; }
static int begin(void *p) { assert(p == &rec); starts++; return fail; }
static int end(void *p) { assert(p == &rec); stops++; return fail; }

static void send_request(const char *action, int stale, int wrong)
{
    char buf[128];
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    long long ms = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
    tg_status s;
    tg_status_self(buf, sizeof buf);
    tg_status_parse(buf, &s);
    snprintf(buf, sizeof buf, "%s %ld %llu %lld", action, s.pid, s.start + wrong,
             ms - stale * (TG_HDZERO_REC_REQUEST_MS + 1));
    assert(!tg_status_store(request, buf));
}

static void check(const char *want)
{
    char buf[64];
    hdz_record_step(1);
    assert(!tg_status_read(state, buf, sizeof buf) && !strcmp(buf, want));
    assert(hdz_record_visible() == !strcmp(want, "REC"));
    assert(access(request, F_OK) < 0);
}

int main(void)
{
    char buf[128];
    hdz_record_init(".", 0);
    check("Unavailable");
    R.instance = &instance;
    R.get = get_manager;
    R.state = read_state;
    R.start = begin;
    R.stop = end;
    tg_status_self(buf, sizeof buf);
    assert(!tg_status_store(status, strcat(buf, "tone=amber\nshort=Wait\n")));
    send_request("start", 0, 0);
    check("No video");
    tg_status_self(buf, sizeof buf);
    assert(!tg_status_store(status, strcat(buf, "tone=green\nshort=Live\n")));
    send_request("start", 1, 0);
    check("Idle");
    send_request("start", 0, 1);
    check("Idle");
    rec = RECORDING;
    send_request("stop", 0, 0);
    check("Busy");
    send_request("start", 0, 0);
    check("Busy");
    hdz_record_step(0);
    assert(!stops && !starts);

    rec = IDLE;
    fail = 1;
    send_request("start", 0, 0);
    check("Error");
    fail = 0;
    send_request("start", 0, 0);
    check("Starting");
    check("Starting");
    rec = RECORDING;
    send_request("start", 0, 0);
    check("REC");
    assert(starts == 2);
    send_request("stop", 0, 0);
    check("Stopping");
    check("Stopping");
    rec = IDLE;
    check("Idle");
    assert(stops == 1);

    send_request("start", 0, 0);
    check("Starting");
    rec = RECORDING;
    check("REC");
    hdz_record_step(0);
    hdz_record_step(0);
    assert(!hdz_record_visible() && stops == 2);
    rec = IDLE;
    hdz_record_step(0);
    rec = RECORDING;
    hdz_record_step(0);
    assert(stops == 2 && starts == 3 && access(state, F_OK) < 0);
    return 0;
}
