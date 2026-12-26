// SPDX-License-Identifier: AGPL-3.0-or-later
/* Bluetooth headphones through DJI's own BlueZ 5.37: find, pair and connect them, then send SBC into the stream BlueZ
 * opens for us. One thread owns the D-Bus connection and nearly all state; the rest of the program leaves it wishes
 * and reads its view. It never waits for a headset's answer inside a call, because BlueZ asks our endpoint for the
 * sound's format in between. No pairing agent is registered: without one BlueZ pairs headphones without a code, and
 * DJI's "autopair" plugin gives old ones 0000. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "a2dp.h"
#include "airpods.h"
#include "bt.h"
#include "music.h"
#include "plain.h"
#include "tg_music_contract.h"
#include "tgc.h"

/* ---- libdbus, by name: the goggles have the library, the NDK no headers for it ------------------------- */

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef struct { void *opaque[16]; } DBusMessageIter;

#define DBUS(X) \
    X(DBusConnection *, bus_get_private, (int, void *)) \
    X(void, bus_add_match, (DBusConnection *, const char *, void *)) \
    X(void, connection_set_exit_on_disconnect, (DBusConnection *, unsigned)) \
    X(unsigned, connection_get_unix_fd, (DBusConnection *, int *)) \
    X(unsigned, connection_read_write, (DBusConnection *, int)) \
    X(DBusMessage *, connection_pop_message, (DBusConnection *)) \
    X(unsigned, connection_send, (DBusConnection *, DBusMessage *, uint32_t *)) \
    X(void, connection_flush, (DBusConnection *)) \
    X(void, connection_close, (DBusConnection *)) \
    X(void, connection_unref, (DBusConnection *)) \
    X(DBusMessage *, connection_send_with_reply_and_block, (DBusConnection *, DBusMessage *, int, void *)) \
    X(void, error_free, (void *)) \
    X(DBusMessage *, message_new_method_call, (const char *, const char *, const char *, const char *)) \
    X(DBusMessage *, message_new_method_return, (DBusMessage *)) \
    X(DBusMessage *, message_new_error, (DBusMessage *, const char *, const char *)) \
    X(void, message_unref, (DBusMessage *)) \
    X(int, message_get_type, (DBusMessage *)) \
    X(const char *, message_get_member, (DBusMessage *)) \
    X(const char *, message_get_error_name, (DBusMessage *)) \
    X(uint32_t, message_get_reply_serial, (DBusMessage *)) \
    X(unsigned, message_append_args, (DBusMessage *, int, ...)) \
    X(unsigned, message_get_args, (DBusMessage *, void *, int, ...)) \
    X(void, message_iter_init_append, (DBusMessage *, DBusMessageIter *)) \
    X(unsigned, message_iter_append_basic, (DBusMessageIter *, int, const void *)) \
    X(unsigned, message_iter_open_container, (DBusMessageIter *, int, const char *, DBusMessageIter *)) \
    X(unsigned, message_iter_close_container, (DBusMessageIter *, DBusMessageIter *)) \
    X(unsigned, message_iter_init, (DBusMessage *, DBusMessageIter *)) \
    X(int, message_iter_get_arg_type, (DBusMessageIter *)) \
    X(void, message_iter_get_basic, (DBusMessageIter *, void *)) \
    X(void, message_iter_recurse, (DBusMessageIter *, DBusMessageIter *)) \
    X(unsigned, message_iter_next, (DBusMessageIter *))
#define DECLARE(ret, name, args) static ret (*d_##name) args;
DBUS(DECLARE)

enum { CALL = 1, ANSWER, REFUSAL, SIGNAL };             /* message types */

#define BLUEZ "org.bluez"
#define HCI "/org/bluez/hci0"
#define ADAPTER "org.bluez.Adapter1"
#define DEVICE "org.bluez.Device1"
#define TRANSPORT "org.bluez.MediaTransport1"
#define CONTROL "org.bluez.MediaControl1"
#define ENDPOINT "/tinkerglass/music"

/* ---- state ---------------------------------------------------------------------------------- */

#define AHEAD_MS 150                /* sent this long before it is due; the headset buffers about as much again */
#define STALL_MS (2 * AHEAD_MS)     /* later than this the headset has run dry: the clock starts anew, without a burst */
#define RELEASE_MS 2000             /* the stream is given back this long after the last sound */
#define AGAIN 6                     /* tries for the headset used last, */
#define AGAIN_MS 10000              /* this far apart */

/* shared, under mu */
static struct {
    pthread_mutex_t mu;
    int running, off;
    int search;
    unsigned choose;
    int again;
    int volume, volume_new;         /* the user's, 0..100 */
    void (*on_key)(int key);
    bt_view view;
    int fd, mtu, takes;             /* the stream, -1 while closed; takes: a headset could open one */
    uint8_t conf[4];
    unsigned stream;                /* counts them, for the encoder */
    int64_t wanted;                 /* when bt_write last had something */
} g = { .mu = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .volume = 40, .view = { .volume = -1 } };
static int g_wake[2] = { -1, -1 };

typedef struct {
    char path[64], name[48];
    int rssi, paired, audio, seen;  /* rssi 0: not heard in this search */
    int tells;                      /* its charge */
    unsigned id;
} device;

enum { REST, CLEARING, PAIRING, CONNECTING, WAITING };  /* what goes on with the chosen headset */

/* the thread's own */
static struct {
    DBusConnection *bus;
    device dev[32], now;            /* headsets, the strongest first; the one being read */
    int n;
    unsigned ids;
    int adapter, dirty, searching;
    int64_t read_at, search_at;
    char path[64];                  /* the chosen headset */
    int step, quiet, was_paired, heard, refused;
    uint32_t serial;
    int64_t until, again_at;
    char transport[64], owner[64], last[64];            /* the sound's object, its headset; the headset used last */
    int had;                        /* a transport at the last look */
    uint8_t conf[4];
    int idle, held;                 /* the stream's state at BlueZ; whether it is ours */
    uint32_t open_serial;
    int64_t open_at;
    int control;                    /* the headset's buttons and volume are connected, a moment before or after its sound */
    int volume, heard_volume;       /* the headset's, 0..127; -1: none, none yet */
    int asks;                       /* how often it was given one without an answer */
    int64_t volume_at;
    int keys;
    int64_t keys_at;
    int charge, percent[3];         /* the socket that tells it, -1; as in bt_view */
    int64_t charge_at;
    char error[96];                 /* what BlueZ refused last */
} b;

static void wake(void) { if (write(g_wake[1], "", 1) < 0) {} }

/* ---- calls ------------------------------------------------------------------------------------- */

static DBusMessage *call(const char *path, const char *iface, const char *member) {
    return d_message_new_method_call(BLUEZ, path, iface, member);
}

/* sent without waiting; the answer comes with this serial */
static uint32_t post(DBusMessage *m) {
    uint32_t serial = 0;
    d_connection_send(b.bus, m, &serial);
    d_connection_flush(b.bus);
    d_message_unref(m);
    return serial;
}

/* for what BlueZ answers by itself, without a headset */
static DBusMessage *ask(DBusMessage *m, int ms) {
    struct { char *name, *text; unsigned flags; void *more; } e = { 0 };        /* DBusError */
    DBusMessage *r = d_connection_send_with_reply_and_block(b.bus, m, ms, &e);
    if (!r) snprintf(b.error, sizeof b.error, "%s: %s", d_message_get_member(m), e.name ? e.name : "?");
    d_error_free(&e);
    d_message_unref(m);
    return r;
}

static int done(DBusMessage *r) {
    if (r) d_message_unref(r);
    return r != NULL;
}

static void variant(DBusMessageIter *to, int type, const void *value) {
    DBusMessageIter v;
    d_message_iter_open_container(to, 'v', (char[2]){ (char)type }, &v);
    d_message_iter_append_basic(&v, type, value);
    d_message_iter_close_container(to, &v);
}

static DBusMessage *set(const char *path, const char *iface, const char *key, int type, const void *value) {
    DBusMessage *m = call(path, "org.freedesktop.DBus.Properties", "Set");
    DBusMessageIter top;
    d_message_iter_init_append(m, &top);
    d_message_iter_append_basic(&top, 's', &iface);
    d_message_iter_append_basic(&top, 's', &key);
    variant(&top, type, value);
    return m;
}

static void entry(DBusMessageIter *dict, const char *key, int type, const void *value) {
    DBusMessageIter e;
    d_message_iter_open_container(dict, 'e', NULL, &e);
    d_message_iter_append_basic(&e, 's', &key);
    variant(&e, type, value);
    d_message_iter_close_container(dict, &e);
}

/* our end of the sound: BlueZ asks it to choose a format, and tells it of the stream it set up */
static DBusMessage *endpoint_offer(void) {
    const char *path = ENDPOINT, *source = "0000110a-0000-1000-8000-00805f9b34fb", *key = "Capabilities";
    const uint8_t sbc = 0;
    DBusMessage *m = call(HCI, "org.bluez.Media1", "RegisterEndpoint");
    DBusMessageIter top, dict, e, v, a;
    d_message_iter_init_append(m, &top);
    d_message_iter_append_basic(&top, 'o', &path);
    d_message_iter_open_container(&top, 'a', "{sv}", &dict);
    entry(&dict, "UUID", 's', &source);
    entry(&dict, "Codec", 'y', &sbc);
    d_message_iter_open_container(&dict, 'e', NULL, &e);
    d_message_iter_append_basic(&e, 's', &key);
    d_message_iter_open_container(&e, 'v', "ay", &v);
    d_message_iter_open_container(&v, 'a', "y", &a);
    for (int i = 0; i < 4; i++) d_message_iter_append_basic(&a, 'y', &A2DP_OFFER[i]);
    d_message_iter_close_container(&v, &a);
    d_message_iter_close_container(&e, &v);
    d_message_iter_close_container(&dict, &e);
    d_message_iter_close_container(&top, &dict);
    return m;
}

/* classic Bluetooth only: the chip's driver refuses BlueZ's low-energy scan, and with it the whole search */
static DBusMessage *classic_only(void) {
    const char *classic = "bredr";
    DBusMessage *m = call(HCI, ADAPTER, "SetDiscoveryFilter");
    DBusMessageIter top, dict;
    d_message_iter_init_append(m, &top);
    d_message_iter_open_container(&top, 'a', "{sv}", &dict);
    entry(&dict, "Transport", 's', &classic);
    d_message_iter_close_container(&top, &dict);
    return m;
}

/* ---- what BlueZ knows ---------------------------------------------------------------------------- */

static device *find(const char *path) {
    for (int i = 0; i < b.n; i++)
        if (!strcmp(b.dev[i].path, path)) return &b.dev[i];
    return NULL;
}

static void prop(const char *obj, const char *iface, const char *key, DBusMessageIter *value) {
    DBusMessageIter in, a;
    d_message_iter_recurse(value, &in);
    const int type = d_message_iter_get_arg_type(&in);
    const char *s = "";
    union { unsigned yes; int16_t n; uint16_t q; uint32_t u; } v = { 0 };
    if (type == 's' || type == 'o') d_message_iter_get_basic(&in, &s);
    if (type == 'b' || type == 'n' || type == 'q' || type == 'u') d_message_iter_get_basic(&in, &v);
    if (!strcmp(iface, ADAPTER) && !strcmp(obj, HCI)) b.adapter = 1;
    if (!strcmp(iface, DEVICE)) {
        device *d = &b.now;
        if (!strcmp(key, "Name")) plain_utf8(d->name, sizeof d->name, s, strlen(s));
        if (type == 'b' && !strcmp(key, "Paired")) d->paired = v.yes != 0;
        if (type == 'n' && !strcmp(key, "RSSI")) d->rssi = v.n;
        if (type == 'u' && !strcmp(key, "Class") && (v.u >> 8 & 0x1f) == 4) d->audio = 1;       /* major class audio */
        if (type == 'a' && !strcmp(key, "UUIDs"))
            for (d_message_iter_recurse(&in, &a); d_message_iter_get_arg_type(&a) == 's'; d_message_iter_next(&a)) {
                d_message_iter_get_basic(&a, &s);
                if (!strncasecmp(s, "0000110b", 8)) d->audio = 1;               /* takes A2DP sound */
                if (!strcasecmp(s, AIRPODS_UUID)) d->tells = 1;
            }
    }
    if (!strcmp(iface, CONTROL) && !strcmp(key, "Connected")) b.control |= v.yes != 0;
    if (!strcmp(iface, TRANSPORT)) {
        snprintf(b.transport, sizeof b.transport, "%s", obj);
        if (!strcmp(key, "Device")) snprintf(b.owner, sizeof b.owner, "%s", s);
        if (!strcmp(key, "State")) b.idle = !strcmp(s, "idle");
        if (type == 'q' && !strcmp(key, "Volume")) b.volume = v.q < 128 ? v.q : -1;
        if (type == 'a' && !strcmp(key, "Configuration")) {
            memset(b.conf, 0, sizeof b.conf);
            d_message_iter_recurse(&in, &a);
            for (int i = 0; i < 4 && d_message_iter_get_arg_type(&a) == 'y'; i++, d_message_iter_next(&a))
                d_message_iter_get_basic(&a, &b.conf[i]);
        }
    }
}

static void props(const char *obj, const char *iface, DBusMessageIter *dict) {
    DBusMessageIter e;
    for (; d_message_iter_get_arg_type(dict) == 'e'; d_message_iter_next(dict)) {
        const char *key;
        d_message_iter_recurse(dict, &e);
        d_message_iter_get_basic(&e, &key);
        d_message_iter_next(&e);
        prop(obj, iface, key, &e);
    }
}

/* the device just read, when it is one to list: an inquiry at a race finds every phone around */
static void device_keep(const char *path) {
    device *d = find(path);
    if (!b.now.audio && !b.now.paired) return;
    if (!d) {
        if (b.n == (int)(sizeof b.dev / sizeof *b.dev)) return;
        d = &b.dev[b.n++];
        d->id = ++b.ids;
    }
    b.now.id = d->id;
    b.now.seen = 1;
    *d = b.now;
    snprintf(d->path, sizeof d->path, "%s", path);
}

static int strength(const device *d) { return d->rssi ? d->rssi : -200; }

/* everything BlueZ has, read anew: easier to get right than following each signal */
static int objects(void) {
    DBusMessage *r = ask(call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"), 3000);
    if (!r) return -1;
    b.adapter = 0;
    b.transport[0] = b.owner[0] = 0;
    b.volume = -1;
    b.control = 0;
    for (int i = 0; i < b.n; i++) b.dev[i].seen = 0;
    DBusMessageIter top, obj, oe, ifaces, ie, dict;
    d_message_iter_init(r, &top);
    for (d_message_iter_recurse(&top, &obj); d_message_iter_get_arg_type(&obj) == 'e'; d_message_iter_next(&obj)) {
        const char *path, *iface;
        d_message_iter_recurse(&obj, &oe);
        d_message_iter_get_basic(&oe, &path);
        d_message_iter_next(&oe);
        for (d_message_iter_recurse(&oe, &ifaces); d_message_iter_get_arg_type(&ifaces) == 'e'; d_message_iter_next(&ifaces)) {
            d_message_iter_recurse(&ifaces, &ie);
            d_message_iter_get_basic(&ie, &iface);
            d_message_iter_next(&ie);
            d_message_iter_recurse(&ie, &dict);
            memset(&b.now, 0, sizeof b.now);
            props(path, iface, &dict);
            if (!strcmp(iface, DEVICE)) device_keep(path);
        }
    }
    d_message_unref(r);
    int k = 0;
    for (int i = 0; i < b.n; i++)
        if (b.dev[i].seen) b.dev[k++] = b.dev[i];
    b.n = k;
    /* only a clear difference moves one up: rows that trade places with every reading could not be chosen from */
    for (int i = 1; i < b.n; i++)
        for (int j = i; j && strength(&b.dev[j]) > strength(&b.dev[j - 1]) + 8; j--) {
            const device d = b.dev[j];
            b.dev[j] = b.dev[j - 1];
            b.dev[j - 1] = d;
        }
    return 0;
}

/* ---- the headset used last ---------------------------------------------------------------------- */

static void last_file(char *p, size_t n) { snprintf(p, n, "%s/headphones", getenv("TG_DATA_DIR")); }

static void last_load(void) {
    char p[TGC_PATH_MAX];
    last_file(p, sizeof p);
    if (tgc_read(p, b.last, sizeof b.last) < 0) b.last[0] = 0;
}

static void last_keep(const char *path) {
    char p[TGC_PATH_MAX];
    if (!strcmp(b.last, path)) return;
    snprintf(b.last, sizeof b.last, "%s", path);
    last_file(p, sizeof p);
    tgc_write_atomic(p, path, strlen(path), 0600);
}

/* ---- the chosen headset, step by step ------------------------------------------------------------- */

static void connect_it(void) {
    b.serial = post(call(b.path, DEVICE, "Connect"));
    b.step = CONNECTING;
    b.until = tgc_mono_ms() + 30000;
}

static void go(void) {
    if (b.was_paired) { connect_it(); return; }
    b.serial = post(call(b.path, DEVICE, "Pair"));
    b.step = PAIRING;
    b.until = tgc_mono_ms() + 60000;
}

static void begin(const device *d, int quiet) {
    snprintf(b.path, sizeof b.path, "%s", d->path);
    b.quiet = quiet;
    b.was_paired = d->paired;
    b.heard = d->rssi != 0;
    b.refused = 0;
    if (b.transport[0] && strcmp(b.owner, d->path)) {       /* one headset at a time */
        post(call(b.owner, DEVICE, "Disconnect"));
        b.step = CLEARING;
        b.until = tgc_mono_ms() + 4000;
    } else go();
}

static void gave_up(void) {
    const char *why = b.step == PAIRING ? "Pairing did not work. Put them in pairing mode again, then choose them again."
        : !b.was_paired || !b.refused ? "They take no music yet. Switch them off and on, then choose them again."
        : b.heard ? "They have forgotten the goggles. Choose them again to pair them anew."
                  : "They did not answer. Take them out of the case or switch them on, then choose them.";
    if (b.step != PAIRING && b.was_paired && b.refused && b.heard && !b.quiet) {
        DBusMessage *m = call(HCI, ADAPTER, "RemoveDevice");
        const char *path = b.path;
        d_message_append_args(m, 'o', &path, 0);
        post(m);
    }
    b.step = REST;
    if (b.quiet) return;
    say("bluetooth: %s", why);
    pthread_mutex_lock(&g.mu);
    snprintf(g.view.why, sizeof g.view.why, "%s", why);
    pthread_mutex_unlock(&g.mu);
}

static void answered(DBusMessage *m, int ok) {
    const char *error = ok ? "" : d_message_get_error_name(m), *text = "";
    if (!ok) {
        d_message_get_args(m, NULL, 's', &text, 0);
        say("bluetooth: %s: %s %s", b.step == PAIRING ? "pairing" : "connecting", error, text);
    }
    if (b.step == PAIRING) {
        if (!ok && strcmp(error, "org.bluez.Error.AlreadyExists")) { gave_up(); return; }
        const unsigned yes = 1;                         /* from now on it may connect by itself */
        post(set(b.path, DEVICE, "Trusted", 'b', &yes));
        connect_it();
    } else {
        /* the sound's object follows the answer; a headset that was connecting by itself has it despite a refusal */
        b.step = WAITING;
        b.refused = !ok;
        b.until = tgc_mono_ms() + (ok ? 5000 : 1500);
    }
}

/* ---- the stream -------------------------------------------------------------------------------- */

static void stream_close(void) {
    pthread_mutex_lock(&g.mu);
    if (g.fd >= 0) close(g.fd);
    g.fd = -1;
    g.wanted = 0;
    pthread_mutex_unlock(&g.mu);
    b.held = 0;
}

static void stream_opened(DBusMessage *m, int ok) {
    int fd = -1;
    uint16_t in, out;
    b.open_serial = 0;
    if (!ok || !d_message_get_args(m, NULL, 'h', &fd, 'q', &in, 'q', &out, 0)) {
        say("bluetooth: no stream: %s", ok ? "?" : d_message_get_error_name(m));
        b.open_at = tgc_mono_ms() + 500;
        return;
    }
    const int room = 12 * out;      /* a quarter second in the kernel at most: a queue there is only delay */
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    b.held = 1;
    b.idle = 0;
    pthread_mutex_lock(&g.mu);
    if (g.fd >= 0) close(g.fd);
    g.fd = fd;
    g.mtu = out;
    memcpy(g.conf, b.conf, sizeof g.conf);
    g.stream++;
    pthread_mutex_unlock(&g.mu);
}

/* BlueZ calls our endpoint */
static void endpoint(DBusMessage *m) {
    const char *what = d_message_get_member(m);
    DBusMessage *r = NULL;
    uint8_t conf[4];
    if (!strcmp(what, "SelectConfiguration")) {
        const uint8_t *cap, *p = conf;
        int n;
        if (d_message_get_args(m, NULL, 'a', 'y', &cap, &n, 0) && a2dp_pick(cap, n, conf) == 0) {
            r = d_message_new_method_return(m);
            d_message_append_args(r, 'a', 'y', &p, 4, 0);
        } else say("bluetooth: the headphones offer no format we have");
    } else if (!strcmp(what, "SetConfiguration")) {
        DBusMessageIter top, dict;
        const char *path;
        d_message_iter_init(m, &top);
        d_message_iter_get_basic(&top, &path);
        d_message_iter_next(&top);
        d_message_iter_recurse(&top, &dict);
        props(path, TRANSPORT, &dict);
        /* chosen by the headset when it connects by itself */
        if (a2dp_pick(b.conf, 4, conf) == 0 && conf[0] == b.conf[0] && conf[1] == b.conf[1]) r = d_message_new_method_return(m);
        else b.transport[0] = 0;
        b.dirty = 1;
    } else if (!strcmp(what, "ClearConfiguration") || !strcmp(what, "Release")) {
        b.transport[0] = 0;
        stream_close();
        b.dirty = 1;
        r = d_message_new_method_return(m);
    }
    post(r ? r : d_message_new_error(m, "org.bluez.Error.InvalidArguments", what));
}

/* ---- the thread -------------------------------------------------------------------------------- */

static void message(DBusMessage *m) {
    const int type = d_message_get_type(m);
    const uint32_t serial = type == ANSWER || type == REFUSAL ? d_message_get_reply_serial(m) : 0;
    if (type == CALL) endpoint(m);
    else if (type == SIGNAL) b.dirty = 1;
    else if (serial == b.open_serial) stream_opened(m, type == ANSWER);
    else if ((b.step == PAIRING || b.step == CONNECTING) && serial == b.serial) answered(m, type == ANSWER);
}

/* the headset: what was asked for, how far it is, and the next try for the one used last */
static void tick_headset(int64_t now) {
    const int has = b.transport[0] != 0, came = has && !b.had;
    pthread_mutex_lock(&g.mu);
    if (came) {                     /* chosen, or it connected by itself */
        g.search = 0;
        g.view.why[0] = 0;
    }
    if (g.search && b.quiet) b.step = REST;
    if (has || g.search || g.choose) g.again = 0;
    const unsigned choose = g.choose;
    const int search = g.search, again = g.again;
    g.choose = 0;
    pthread_mutex_unlock(&g.mu);

    if (came) {
        b.step = REST;
        b.heard_volume = -1;
        b.asks = 0;
        b.volume_at = b.charge_at = 0;
        last_keep(b.owner);
        say("bluetooth: headphones connected, %d Hz, bitpool %d", a2dp_rate(b.conf), b.conf[3]);
    } else if (b.had && !has) {
        say("bluetooth: headphones gone");
        stream_close();
        if (b.keys >= 0) close(b.keys);
        if (b.charge >= 0) close(b.charge);
        b.keys = b.charge = -1;
        memset(b.percent, 0, sizeof b.percent);
    }
    b.had = has;

    for (int i = 0; choose && i < b.n; i++)
        if (b.dev[i].id == choose && !(has && !strcmp(b.owner, b.dev[i].path))) begin(&b.dev[i], 0);
    if (b.step == CLEARING) {
        if (!has || now > b.until) go();
    } else if (b.step && now > b.until) {
        if (b.step == PAIRING) post(call(b.path, DEVICE, "CancelPairing"));
        if (b.step == CONNECTING) b.refused = 1;
        gave_up();
    }
    if (again && !b.step && now >= b.again_at) {
        const device *d = find(b.last);
        const int may = d && d->paired;
        if (may) begin(d, 1);
        b.again_at = now + AGAIN_MS;
        pthread_mutex_lock(&g.mu);
        g.again = may && g.again ? g.again - 1 : 0;
        pthread_mutex_unlock(&g.mu);
    }

    if (search && !b.step && !b.searching && now >= b.search_at) {
        b.searching = done(ask(classic_only(), 3000)) && done(ask(call(HCI, ADAPTER, "StartDiscovery"), 3000));
        if (!b.searching) say("bluetooth: the search did not start");
        b.search_at = now + 2000;
    } else if (b.searching && (!search || b.step)) {
        post(call(HCI, ADAPTER, "StopDiscovery"));
        b.searching = 0;
    }
}

/* the stream: taken while there is sound for it, so that a pause leaves the headset to a phone */
static void tick_stream(int64_t now) {
    pthread_mutex_lock(&g.mu);
    const int open = g.fd >= 0, wants = now - g.wanted < RELEASE_MS;
    pthread_mutex_unlock(&g.mu);
    if (b.held && open && b.idle) { /* stopped by the headset: taken out of the ear, or a phone's turn */
        if (g.on_key) g.on_key(BT_KEY_PAUSE);
        stream_close();
    } else if (b.held && (!open || !wants)) {
        stream_close();
        post(call(b.transport, TRANSPORT, "Release"));
    } else if (!b.held && wants && !b.open_serial && now >= b.open_at) {
        b.open_serial = post(call(b.transport, TRANSPORT, "Acquire"));
    }
}

/* The headset gets ours when it connects; later it leads, but not within a second of a change here: that is its
 * answer, rounded to its own steps. One that does not answer has no volume of its own. */
static void tick_volume(int64_t now) {
    pthread_mutex_lock(&g.mu);
    if (b.volume < 0) {
        if (b.asks < 3 && now - b.volume_at >= 1000) b.asks++, g.volume_new = 1;
    } else if (b.heard_volume < 0) g.volume_new = 1;
    else if (b.volume != b.heard_volume && !g.volume_new && now - b.volume_at > 1000) g.volume = (b.volume * 100 + 63) / 127;
    b.heard_volume = b.volume;
    const int send = g.volume_new && now - b.volume_at >= 100;          /* a held button: ten a second are enough */
    const uint16_t v = (uint16_t)((g.volume * 127 + 50) / 100);
    if (send) g.volume_new = 0;
    pthread_mutex_unlock(&g.mu);
    if (!send) return;
    post(set(b.transport, TRANSPORT, "Volume", 'q', &v));
    b.volume_at = now;
}

/* its buttons, and what it tells of its charge */
static void tick_more(int64_t now) {
    char address[18];
    const char *from = strstr(b.owner, "/dev_");
    const device *d = find(b.owner);
    if (b.charge >= 0 && bt_charge_look(b.charge, b.percent) < 0) close(b.charge), b.charge = -1;
    if (!from) return;
    snprintf(address, sizeof address, "%s", from + 5);
    for (char *c = address; *c; c++) if (*c == '_') *c = ':';
    if (b.keys < 0 && now >= b.keys_at) {
        b.keys = bt_keys_open(address);
        b.keys_at = now + 1000;
    }
    if (b.charge < 0 && now >= b.charge_at && d && d->tells) {
        b.charge = bt_charge_open(address);
        b.charge_at = now + 10000;
    }
}

static const char *name_of(const char *path) {
    const device *d = find(path);
    return !d ? "" : d->name[0] ? d->name : "Headphones";
}

static void show(void) {
    pthread_mutex_lock(&g.mu);
    bt_view *v = &g.view;
    v->phase = b.step == PAIRING || (b.step == CLEARING && !b.was_paired) ? BT_PAIRING
             : b.step || (g.again && !b.transport[0]) ? BT_CONNECTING
             : g.search ? BT_SEARCHING : b.transport[0] ? BT_CONNECTED : BT_IDLE;
    snprintf(v->name, sizeof v->name, "%s", name_of(b.step ? b.path : b.transport[0] ? b.owner : b.last));
    v->volume = b.transport[0] && b.volume >= 0 ? g.volume : -1;
    memcpy(v->charge, b.percent, sizeof v->charge);
    v->n = 0;
    for (int i = 0; i < b.n && v->n < BT_SHOWN; i++) {
        const device *d = &b.dev[i];
        if (!d->paired && !d->rssi) continue;
        bt_headset *h = &v->list[v->n++];
        h->id = d->id;
        h->signal = d->rssi;
        h->paired = d->paired + (b.transport[0] && !strcmp(b.owner, d->path));
        snprintf(h->name, sizeof h->name, "%s", name_of(d->path));
    }
    g.takes = b.transport[0] != 0;
    if (g.takes) memcpy(g.conf, b.conf, sizeof g.conf);
    pthread_mutex_unlock(&g.mu);
}

static int stopping(void) {
    pthread_mutex_lock(&g.mu);
    const int off = g.off;
    pthread_mutex_unlock(&g.mu);
    return off;
}

static int bus_open(void) {
    static void *so;
    if (!so) {
        if (!(so = dlopen("libdbus.so", RTLD_NOW))) return -1;
#define LOAD(ret, name, args) if (!(d_##name = (ret (*) args)dlsym(so, "dbus_" #name))) { so = NULL; return -1; }
        DBUS(LOAD)
    }
    if (!(b.bus = d_bus_get_private(1, NULL))) return -1;
    d_connection_set_exit_on_disconnect(b.bus, 0);
    d_bus_add_match(b.bus, "type='signal',sender='" BLUEZ "'", NULL);
    d_bus_add_match(b.bus, "type='signal',member='NameOwnerChanged',arg0='" BLUEZ "'", NULL);
    return 0;
}

/* until the radio is on and our endpoint known to BlueZ; bluetoothd takes a moment after its start */
static int radio_on(void) {
    const unsigned yes = 1;
    const char *name = TG_BT_NAME;
    for (int i = 0; i < 50 && !stopping(); i++) {
        if (objects() == 0 && b.adapter && done(ask(set(HCI, ADAPTER, "Powered", 'b', &yes), 10000))) {
            done(ask(set(HCI, ADAPTER, "Alias", 's', &name), 3000));
            return done(ask(endpoint_offer(), 3000)) ? 0 : -1;
        }
        usleep(200000);
    }
    return -1;
}

/* 0 when told to stop, -1 when BlueZ is gone */
static int serve(void) {
    int bus;
    if (!d_connection_get_unix_fd(b.bus, &bus)) return -1;
    for (b.dirty = 1; !stopping();) {
        struct pollfd p[3] = { { bus, POLLIN, 0 }, { g_wake[0], POLLIN, 0 }, { b.keys, POLLIN, 0 } };
        char drain[16];
        poll(p, b.keys >= 0 ? 3 : 2, 200);
        if (p[1].revents & POLLIN && read(g_wake[0], drain, sizeof drain) < 0) {}
        if (b.keys >= 0 && p[2].revents) {
            const int key = bt_keys_read(b.keys);
            if (key < 0) close(b.keys), b.keys = -1;
            else if (key && g.on_key) g.on_key(key);
        }
        if (!d_connection_read_write(b.bus, 0)) return -1;
        for (DBusMessage *m; (m = d_connection_pop_message(b.bus)); d_message_unref(m)) message(m);
        if (b.dirty && tgc_mono_ms() - b.read_at >= 250) {
            b.dirty = 0;
            if (objects() < 0) return -1;
            b.read_at = tgc_mono_ms();
        }
        const int64_t now = tgc_mono_ms();
        tick_headset(now);
        if (b.transport[0]) {
            tick_stream(now);
            if (b.control) tick_volume(now);
            tick_more(now);
        }
        show();
    }
    return 0;
}

static void *work(void *arg) {
    (void)arg;
    char store[TGC_PATH_MAX], why[96] = "";
    snprintf(store, sizeof store, "%s/bluetooth", getenv("TG_DATA_DIR"));
    memset(&b, 0, sizeof b);
    b.keys = b.charge = b.volume = -1;
    last_load();
    if (bt_stack_up(store, why, sizeof why) == 0) {
        if ((bus_open() < 0 || radio_on() < 0 || serve() < 0) && !stopping()) {
            snprintf(why, sizeof why, "Bluetooth stopped answering. Turn the goggles off and on, then try again.");
            say("bluetooth: %s", b.error);
        }
        stream_close();
        if (b.bus) {
            const unsigned no = 0;  /* the services stay (bt_stack.c); this also disconnects the headset */
            done(ask(set(HCI, ADAPTER, "Powered", 'b', &no), 700));
            d_connection_close(b.bus);
            d_connection_unref(b.bus);
        }
        if (b.keys >= 0) close(b.keys);
        if (b.charge >= 0) close(b.charge);
    }
    if (why[0]) say("bluetooth: %s", why);
    pthread_mutex_lock(&g.mu);
    memset(&g.view, 0, sizeof g.view);
    g.view.phase = why[0] ? BT_FAILED : BT_OFF;
    g.view.volume = -1;
    snprintf(g.view.why, sizeof g.view.why, "%s", why);
    g.running = g.takes = g.search = g.again = 0;
    pthread_mutex_unlock(&g.mu);
    return NULL;
}

/* with g.mu held */
static void start(void) {
    pthread_t t;
    if (g.running || g.off) return;
    if (g_wake[0] < 0 && pipe(g_wake) < 0) return;
    fcntl(g_wake[0], F_SETFL, O_NONBLOCK);
    fcntl(g_wake[1], F_SETFL, O_NONBLOCK);
    fcntl(g_wake[0], F_SETFD, FD_CLOEXEC);
    fcntl(g_wake[1], F_SETFD, FD_CLOEXEC);
    setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/dev/socket/" TG_BT_BUS, 0);
    g.view.phase = BT_STARTING;
    g.view.why[0] = 0;
    g.running = pthread_create(&t, NULL, work, NULL) == 0;
    if (g.running) pthread_detach(t);
}

/* ---- for the rest of the program ----------------------------------------------------------------- */

void bt_look(bt_view *v) {
    pthread_mutex_lock(&g.mu);
    *v = g.view;
    pthread_mutex_unlock(&g.mu);
}

void bt_search(int on) {
    pthread_mutex_lock(&g.mu);
    g.search = on;
    if (on) {
        g.view.why[0] = 0;
        start();
    }
    pthread_mutex_unlock(&g.mu);
    wake();
}

void bt_choose(unsigned id) {
    pthread_mutex_lock(&g.mu);
    g.choose = id;
    g.view.why[0] = 0;
    pthread_mutex_unlock(&g.mu);
    wake();
}

void bt_reconnect(void) {
    char p[TGC_PATH_MAX];
    last_file(p, sizeof p);
    if (!tgc_exists(p)) return;     /* never paired: the radio stays off */
    pthread_mutex_lock(&g.mu);
    g.again = AGAIN;
    start();
    pthread_mutex_unlock(&g.mu);
    wake();
}

void bt_volume(int percent) {
    pthread_mutex_lock(&g.mu);
    g.volume = percent;
    g.volume_new = 1;
    if (g.view.volume >= 0) g.view.volume = percent;
    pthread_mutex_unlock(&g.mu);
    wake();
}

void bt_on_key(void (*fn)(int key)) { g.on_key = fn; }

void bt_off(void) {
    pthread_mutex_lock(&g.mu);
    g.off = 1;
    for (int i = 0; g.running && i < 100; i++) {
        pthread_mutex_unlock(&g.mu);
        wake();
        usleep(10000);
        pthread_mutex_lock(&g.mu);
    }
    pthread_mutex_unlock(&g.mu);
}

int bt_rate(void) {
    pthread_mutex_lock(&g.mu);
    const int rate = g.takes ? a2dp_rate(g.conf) : 44100;
    pthread_mutex_unlock(&g.mu);
    return rate;
}

/* ---- sound ---------------------------------------------------------------------------------------- */

/* libsbc.so, also by name */
typedef struct {
    unsigned long flags;
    uint8_t frequency, blocks, subbands, mode, allocation, bitpool, endian;
    void *priv, *priv_alloc_base;
    char spare[64];
} sbc_t;
static int (*sbc_init)(sbc_t *, unsigned long);
static ssize_t (*sbc_encode)(sbc_t *, const void *, size_t, void *, size_t, ssize_t *);
static void (*sbc_finish)(sbc_t *);

static int encoder(sbc_t *s, const uint8_t conf[4]) {
    if (!sbc_encode) {
        void *so = dlopen("libsbc.so", RTLD_NOW);
        if (!so) return -1;
        sbc_init = (int (*)(sbc_t *, unsigned long))dlsym(so, "sbc_init");
        sbc_finish = (void (*)(sbc_t *))dlsym(so, "sbc_finish");
        sbc_encode = (ssize_t (*)(sbc_t *, const void *, size_t, void *, size_t, ssize_t *))dlsym(so, "sbc_encode");
        if (!sbc_init || !sbc_finish || !sbc_encode) { sbc_encode = NULL; return -1; }
    }
    if (s->priv) sbc_finish(s);
    memset(s, 0, sizeof *s);
    if (sbc_init(s, 0)) return -1;
    s->frequency = a2dp_rate(conf) == 44100 ? 2 : 3;
    s->blocks = 3;                  /* 16 */
    s->subbands = 1;                /* 8 */
    s->mode = conf[0] & 1 ? 3 : 2;  /* joint stereo, stereo */
    s->allocation = 0;              /* loudness */
    s->bitpool = conf[3];
    return 0;
}

/* One packet, or -1. The socket never blocks: on a bad link this waits outside the lock. */
static int packet(const uint8_t *p, int n) {
    for (const int64_t end = tgc_mono_ms() + 10000;; usleep(4000)) {
        pthread_mutex_lock(&g.mu);
        const ssize_t w = g.fd < 0 || g.off ? -1 : send(g.fd, p, (size_t)n, MSG_DONTWAIT | MSG_NOSIGNAL);
        const int retry = w < 0 && g.fd >= 0 && !g.off && (errno == EAGAIN || errno == EINTR || errno == ENOBUFS);
        const int lost = w < 0 && (!retry || tgc_mono_ms() > end);
        g.wanted = lost ? 0 : tgc_mono_ms();
        if (lost && g.fd >= 0) {
            close(g.fd);
            g.fd = -1;
        }
        pthread_mutex_unlock(&g.mu);
        if (lost) wake();
        if (lost || w >= 0) return lost ? -1 : 0;
    }
}

int bt_write(const int16_t *stereo, int frames) {
    static sbc_t sbc;
    static unsigned stream;
    static uint8_t out[2048], conf[4];
    static int used, k, fit;
    static uint16_t seq;
    static uint32_t time;           /* in sound frames, as the packets carry it */
    static int64_t clock0;          /* when the frame `start` was due */
    static uint32_t start;
    pthread_mutex_lock(&g.mu);
    g.wanted = tgc_mono_ms();
    for (int i = 0; g.takes && g.fd < 0 && !g.off && i < 500; i++) {
        pthread_mutex_unlock(&g.mu);
        if (!i) wake();
        usleep(10000);
        pthread_mutex_lock(&g.mu);
        g.wanted = tgc_mono_ms();
    }
    const int ready = g.fd >= 0, fresh = ready && g.stream != stream;
    if (fresh) {
        stream = g.stream;
        memcpy(conf, g.conf, sizeof conf);
        fit = a2dp_fit(conf, g.mtu);
    }
    pthread_mutex_unlock(&g.mu);
    if (!ready) return -1;
    if (fresh) {
        if (fit < 1 || encoder(&sbc, conf) < 0) { say("bluetooth: no encoder"); stream = 0; return -1; }
        k = 0;
        clock0 = 0;
    }
    const int rate = a2dp_rate(conf);
    for (; frames >= A2DP_BLOCK; frames -= A2DP_BLOCK, stereo += 2 * A2DP_BLOCK) {
        ssize_t w = 0;
        if (!k) used = A2DP_HEAD;
        if (sbc_encode(&sbc, stereo, 4 * A2DP_BLOCK, out + used, sizeof out - (size_t)used, &w) != 4 * A2DP_BLOCK || w <= 0) return -1;
        used += (int)w;
        if (++k < fit) continue;
        const int64_t now = tgc_mono_ms();
        int64_t due = clock0 + (int64_t)(time - start) * 1000 / rate - AHEAD_MS;
        if (!clock0 || now - due > STALL_MS) {
            clock0 = now;
            start = time;
            due = now;
        }
        if (due > now) usleep((useconds_t)(due - now) * 1000);
        a2dp_head(out, seq++, time, k);
        time += (uint32_t)k * A2DP_BLOCK;
        k = 0;
        if (packet(out, used) < 0) return -1;
    }
    return 0;
}
