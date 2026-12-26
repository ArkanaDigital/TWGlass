// SPDX-License-Identifier: AGPL-3.0-or-later
/* A browser may read any part of a file its user has chosen, but it takes no calls. So the page asks which piece of the
 * film is wanted, sends it, and has the next one's number for an answer; a few such rounds at once keep the Wi-Fi busy.
 * Whoever is in the same network can ask this server for anything: every number and name is checked. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "music.h"
#include "phone.h"
#include "tg_music_contract.h"
#include "tgc.h"

#define CONNS 12
#define HEAD_MAX 4096
#define TEXT_MAX (2u << 20)         /* a subtitle file */
#define PARKED_MS 15000             /* so long a question waits for its answer: some browsers give up after 30 s */
#define LATE_MS 8000                /* a piece that has not come by then is asked for anew */
#define HERE_MS 4000                /* the page asks how the film is doing twice a second */

enum { R_NONE, R_PAGE, R_FILM, R_TAKE, R_PIECE, R_DO, R_NOW };

typedef struct {
    int fd;                         /* -1: free */
    size_t n;
    char head[HEAD_MAX];
    int route, film;                /* what is being answered, and the film it names */
    uint64_t left;                  /* of its body */
    size_t got;
    uint8_t *to;                    /* where that goes, NULL: nowhere */
    int piece;                      /* the place in p.piece that is being filled, -1: none */
    int64_t parked;                 /* since when it has waited to be told a piece's number, 0: it does not */
    int64_t last;                   /* when something came */
    char name[256], text[256];      /* of the film and its subtitles */
    uint64_t size;
} conn;

static struct {
    pthread_mutex_t mu;
    pthread_t thread;
    int listener, stop;
    char *page;
    size_t page_n;
    uint32_t page_is;               /* tells one page from another: phones keep it, to open it without the goggles too */
    int64_t heard;
    phone_view v;
    uint64_t size;
    int over, through;              /* the number of the last film that has ended, and whether it was seen to its end */
    char why[128];
    film_link *link;
    film_pieces *here;
    struct { int64_t is, asked; int full, comes; } piece[PIECES];       /* is -1: free */
    conn c[CONNS];
} p = { .mu = PTHREAD_MUTEX_INITIALIZER, .listener = -1 };

/* ---- the pieces ----------------------------------------------------------------------------------------------- */

static int64_t pieces(void) { return (int64_t)((p.size + PIECE - 1) / PIECE); }

static size_t piece_size(int64_t is) {
    const uint64_t rest = p.size - (uint64_t)is * PIECE;
    return rest < PIECE ? (size_t)rest : PIECE;
}

static void let_go(int i) {
    if (p.here) atomic_store(&p.here->piece[i].is, -1);
    p.piece[i].is = -1;
    p.piece[i].full = p.piece[i].comes = 0;
}

/* Takes a place for the next piece the film will need, and returns its number; -1: it has enough. */
static int64_t next_piece(int64_t now) {
    const int64_t near[2] = { atomic_load(&p.here->near[0]), atomic_load(&p.here->near[1]) };
    for (int k = 0; k <= PIECES_AHEAD; k++)
        for (int s = 0; s < 2; s++) {
            const int64_t is = near[s] + k;
            int place = -1, held = is < 0 || is >= pieces();
            for (int i = 0; i < PIECES && !held; i++) {
                const int64_t has = p.piece[i].is;
                held = has == is;
                const int of_use = (has >= near[0] - 1 && has <= near[0] + PIECES_AHEAD) || (has >= near[1] - 1 && has <= near[1] + PIECES_AHEAD);
                if (has < 0 || (!of_use && p.piece[i].full)) place = i;
            }
            if (held || place < 0) continue;
            let_go(place);
            p.piece[place].is = is;
            p.piece[place].asked = now;
            return is;
        }
    return -1;
}

/* ---- answers ------------------------------------------------------------------------------------------------------ */

static void drop(conn *c) {
    if (c->piece >= 0) let_go(c->piece);
    else if (c->route == R_FILM) free(c->to - c->got);
    close(c->fd);
    memset(c, 0, sizeof *c);
    c->fd = c->piece = -1;
}

#ifndef MSG_MORE
#define MSG_MORE 0
#endif

static void answer(conn *c, int code, const char *type, const void *body, size_t n) {
    char head[256];
    const size_t k = (size_t)snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                                      "Cache-Control: %s\r\nX-Content-Type-Options: nosniff\r\n%s\r\n", code, code == 200 ? "OK" : "No",
                                      type, n, body == p.page ? "max-age=31536000" : "no-store",
                                      code == 200 ? "" : "Connection: close\r\n");
    c->route = R_NONE;
    c->parked = 0;
    for (size_t i = 0; i < 2; i++) {
        const char *from = i ? body : head;
        for (size_t left = i ? n : k; left;) {
            const ssize_t r = send(c->fd, from, left, MSG_DONTWAIT | MSG_NOSIGNAL | (i || !n ? 0 : MSG_MORE));
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) { drop(c); return; }            /* it leaves its answers lying: welcome() has made room for one */
            from += r;
            left -= (size_t)r;
        }
    }
    if (code != 200) drop(c);
}

static void refuse(conn *c, int code) { answer(c, code, "text/plain", "", 0); }

static void say_number(conn *c, long long n) {
    char text[24];
    answer(c, 200, "text/plain", text, (size_t)snprintf(text, sizeof text, "%lld", n));
}

static void say_now(conn *c) {
    char text[512], why[2 * sizeof p.why];
    size_t n = 0;
    for (const char *s = p.why; *s; s++) {
        if (*s == '"' || *s == '\\') why[n++] = '\\';
        why[n++] = *s;
    }
    why[n] = 0;
    film_link *l = p.link;
    const int k = snprintf(text, sizeof text, "{\"page\":\"%08x\",\"film\":%d,\"over\":%s,\"through\":%s,\"playing\":%s,\"at\":%.2f,\"length\":%.2f,\"waits\":%s,\"volume\":%d,\"why\":\"%s\"}",
                           p.page_is, p.v.film, p.over == p.v.film ? "true" : "false", p.over == p.v.film && p.through ? "true" : "false",
                           l && atomic_load(&l->state) == FILM_PLAYING ? "true" : "false",
                           l ? (double)atomic_load(&l->at) / 1e6 : 0, l ? (double)atomic_load(&l->length) / 1e6 : 0,
                           p.here && atomic_load(&p.here->waits) ? "true" : "false", l ? atomic_load(&l->volume) : 0, why);
    answer(c, 200, "application/json", text, (size_t)k);
}

/* ---- questions ------------------------------------------------------------------------------------------------------ */

/* the value of `key` in "a=1&b=x%20y", decoded; 0: it has none */
static int value(const char *query, const char *key, char *out, size_t n) {
    const size_t k = strlen(key);
    size_t at = 0;
    for (const char *q = query; q; q = strchr(q, '&') ? strchr(q, '&') + 1 : NULL) {
        if (strncmp(q, key, k) || q[k] != '=') continue;
        for (q += k + 1; *q && *q != '&' && at < n - 1; q++) {
            unsigned char c = (unsigned char)*q;
            if (c == '%' && isxdigit((unsigned char)q[1]) && isxdigit((unsigned char)q[2])) {
                const char hex[3] = { q[1], q[2], 0 };
                c = (unsigned char)strtoul(hex, NULL, 16);
                q += 2;
            }
            out[at++] = (char)c;
        }
        out[at] = 0;
        return at > 0;
    }
    return 0;
}

/* -1: it is none */
static long long number(const char *s) {
    char *end;
    if (!isdigit((unsigned char)s[0])) return -1;
    errno = 0;
    const long long n = strtoll(s, &end, 10);
    return *end || errno ? -1 : n;
}

static long long number_of(const char *query, const char *key) {
    char v[24];
    return value(query, key, v, sizeof v) ? number(v) : -1;
}

/* a name from a phone as one of a file here */
static void file_name(char *s) {
    for (char *c = s; *c; c++) if (*c == '/' || (unsigned char)*c < 32) *c = ' ';
    while (*s == '.' || *s == ' ') *s++ = '_';
}

static void empty_folder(void) {
    DIR *d = opendir(TG_MUSIC_PHONE);
    for (struct dirent *e; d && (e = readdir(d));) if (e->d_name[0] != '.') unlinkat(dirfd(d), e->d_name, 0);
    if (d) closedir(d);
}

/* Another film: its subtitles lie where the film would, so they are found as those beside a film on the card are. */
static void film_chosen(conn *c, const uint8_t *text, size_t n) {
    char path[sizeof p.v.path + sizeof c->text];
    empty_folder();
    if (n && c->text[0]) {
        snprintf(path, sizeof path, TG_MUSIC_PHONE "/%s", c->text);
        const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0 || write(fd, text, n) != (ssize_t)n) say("phone: the subtitles could not be kept: %s", strerror(errno));
        if (fd >= 0) close(fd);
    }
    snprintf(p.v.path, sizeof p.v.path, TG_MUSIC_PHONE "/%s", c->name);
    p.size = c->size;
    p.why[0] = 0;
    p.v.film++;
    if (p.link) atomic_store(&p.link->leave, 1);
    if (p.here) atomic_store(&p.here->gone, 1);
    say("phone: a film of %llu MB", (unsigned long long)c->size >> 20);
}

static void do_it(const char *query) {
    char what[16];
    film_link *l = p.link;
    if (!l) return;
    const long long to = number_of(query, "to");           /* ms */
    if (to >= 0 && to < 1000000000) atomic_store(&l->jump, to * 1000 + 1);
    if (!value(query, "what", what, sizeof what)) return;
    if (!strcmp(what, "play")) atomic_store(&l->state, FILM_PLAYING);
    else if (!strcmp(what, "pause")) atomic_store(&l->state, FILM_PAUSED);
    else if (!strcmp(what, "on")) atomic_fetch_add(&l->skips, 1);
    else if (!strcmp(what, "back")) atomic_fetch_sub(&l->skips, 1);
    else if (!strcmp(what, "louder")) atomic_fetch_add(&l->louder, 5);
    else if (!strcmp(what, "softer")) atomic_fetch_sub(&l->louder, 5);
    else if (!strcmp(what, "stop")) atomic_store(&l->leave, 1);
}

/* all of it is here */
static void finish(conn *c, int64_t now) {
    if (c->piece >= 0) {
        const int i = c->piece;
        c->piece = -1;
        p.piece[i].comes = 0;
        p.piece[i].full = 1;
        if (p.here) atomic_store(&p.here->piece[i].is, p.piece[i].is);
    }
    if (c->route == R_FILM) {
        uint8_t *text = c->to ? c->to - c->got : NULL;
        film_chosen(c, text, c->got);
        free(text);
        c->to = NULL;
        say_number(c, p.v.film);
    } else if (c->route == R_TAKE || c->route == R_PIECE) {
        c->parked = now;
    } else {
        say_number(c, 0);
    }
}

static void took(conn *c, size_t n, int64_t now) {
    c->got += n;
    c->left -= n;
    if (c->to) c->to += n;
    if (!c->left) finish(c, now);
}

static const char *header(const char *head, const char *name, char *out, size_t n) {
    const size_t k = strlen(name);
    out[0] = 0;
    for (const char *l = strstr(head, "\r\n"); l; l = strstr(l + 2, "\r\n")) {
        if (strncasecmp(l + 2, name, k) || l[2 + k] != ':') continue;
        const char *v = l + 3 + k;
        while (*v == ' ') v++;
        snprintf(out, n, "%.*s", (int)strcspn(v, "\r"), v);
        break;
    }
    return out;
}

/* c->head has a whole head, and the body from `rest` on */
static void asked(conn *c, char *rest, int64_t now) {
    static const struct { const char *line; int route; } routes[] = {
        { "GET / ", R_PAGE }, { "GET /now ", R_NOW }, { "POST /film?", R_FILM }, { "POST /take?", R_TAKE }, { "POST /piece?", R_PIECE }, { "POST /do?", R_DO },
    };
    char host[64], v[80];
    size_t extra = c->n - (size_t)(rest - c->head);
    int route = R_NONE;
    header(c->head, "host", host, sizeof host);
    header(c->head, "origin", v, sizeof v);
    /* Only this server's own page, opened by its address: no other site the phone has open may start a film here. */
    if (!host[0] || strspn(host, "0123456789.:") != strlen(host) || (v[0] && (strncmp(v, "http://", 7) || strcmp(v + 7, host)))) { refuse(c, 403); return; }
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) if (!strncmp(c->head, routes[i].line, strlen(routes[i].line))) route = routes[i].route;
    if (route == R_NONE) { refuse(c, 404); return; }
    const long long told = header(c->head, "content-length", v, sizeof v)[0] ? number(v) : 0;
    const size_t length = told < 0 ? 0 : (size_t)told;
    if (told < 0 || header(c->head, "transfer-encoding", host, sizeof host)[0]) { refuse(c, 411); return; }
    if (extra > length) { refuse(c, 400); return; }
    p.heard = now;
    if (route == R_PAGE || route == R_NOW) {
        c->n = 0;
        if (length) refuse(c, 400);
        else if (route == R_NOW) say_now(c);
        else answer(c, 200, "text/html; charset=utf-8", p.page, p.page_n);
        return;
    }
    char *query = strchr(c->head, '?') + 1;         /* the other routes all have one */
    query[strcspn(query, " \r")] = 0;
    c->route = route;
    c->left = length;
    c->got = 0;
    c->to = NULL;
    c->film = (int)number_of(query, "film");
    const int current = c->film == p.v.film;
    if (route == R_FILM) {
        const long long size = number_of(query, "size");
        if (length > TEXT_MAX || size <= 0 || !value(query, "name", c->name, sizeof c->name) || (length && !(c->to = malloc(length)))) { refuse(c, 400); return; }
        if (!value(query, "text", c->text, sizeof c->text)) c->text[0] = 0;
        file_name(c->name);
        file_name(c->text);
        c->size = (uint64_t)size;
    } else if (route == R_PIECE) {
        const long long is = number_of(query, "n");
        for (int i = 0; i < PIECES && is >= 0 && current && p.here; i++) {
            if (p.piece[i].is != is || p.piece[i].full || p.piece[i].comes || length != piece_size(is)) continue;
            c->piece = i;
            c->to = p.here->piece[i].data;
            p.piece[i].comes = 1;
        }
        if (length > PIECE) { refuse(c, 400); return; }
    } else if (route == R_DO && current) {
        do_it(query);
    }
    if (c->to) memcpy(c->to, rest, extra);
    c->n = 0;
    took(c, extra, now);
}

static void hear(conn *c, int64_t now) {
    static uint8_t nowhere[64 << 10];
    if (c->parked) { drop(c); return; }                 /* it has gone, or asks anew before it has its answer */
    const int body = c->left > 0;
    uint8_t *to = !body ? (uint8_t *)c->head + c->n : c->to ? c->to : nowhere;
    size_t most = !body ? sizeof c->head - 1 - c->n : c->to || c->left < sizeof nowhere ? (size_t)c->left : sizeof nowhere;
    const ssize_t r = recv(c->fd, to, most, MSG_DONTWAIT);
    if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (r <= 0) { drop(c); return; }
    c->last = now;
    if (body) { took(c, (size_t)r, now); return; }
    c->n += (size_t)r;
    c->head[c->n] = 0;
    char *end = memmem(c->head, c->n, "\r\n\r\n", 4);
    if (end) { end[2] = 0; asked(c, end + 4, now); }
    else if (c->n == sizeof c->head - 1) refuse(c, 431);
}

/* ---- the thread ------------------------------------------------------------------------------------------------------- */

static void welcome(int64_t now) {
    const int fd = accept(p.listener, NULL, NULL), one = 1, room = 64 << 10;
    conn *c = NULL;
    if (fd < 0) return;
    for (int i = 0; i < CONNS; i++) {               /* a free one, else the one that has been silent the longest */
        conn *k = &p.c[i];
        if (k->fd < 0) { c = k; break; }
        if (now - k->last > 1000 && (!c || k->last < c->last)) c = k;
    }
    if (!c) { close(fd); return; }
    if (c->fd >= 0) drop(c);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    c->fd = fd;
    c->last = now;
}

/* every page that has asked is told a piece's number: -1: none for now, -2: not of that film any more */
static void tell_pieces(int64_t now) {
    for (int i = 0; i < PIECES; i++)
        if (p.piece[i].is >= 0 && !p.piece[i].full && !p.piece[i].comes && now - p.piece[i].asked > LATE_MS) let_go(i);
    for (int i = 0; i < CONNS; i++) {
        conn *c = &p.c[i];
        if (c->fd >= 0 && c->left && now - c->last > LATE_MS) drop(c);      /* the phone has left the Wi-Fi */
        if (c->fd < 0 || !c->parked) continue;
        if (c->film != p.v.film || p.over == p.v.film) { say_number(c, -2); continue; }
        const int64_t is = p.here && !atomic_load(&p.here->gone) ? next_piece(now) : -1;
        if (is >= 0 || now - c->parked > PARKED_MS) say_number(c, is);
    }
}

static void *serve(void *arg) {
    (void)arg;
    for (;;) {
        struct pollfd f[CONNS + 1];
        int waits = 0;
        pthread_mutex_lock(&p.mu);
        if (p.stop) break;
        f[CONNS] = (struct pollfd){ p.listener, POLLIN, 0 };
        for (int i = 0; i < CONNS; i++) {
            f[i] = (struct pollfd){ p.c[i].fd, POLLIN, 0 };
            waits |= p.c[i].parked != 0;
        }
        waits &= p.here != NULL;
        pthread_mutex_unlock(&p.mu);
        poll(f, CONNS + 1, waits ? 5 : 100);
        pthread_mutex_lock(&p.mu);
        const int64_t now = tgc_mono_ms();
        for (int i = 0; i < CONNS; i++) if (f[i].revents && p.c[i].fd == f[i].fd) hear(&p.c[i], now);
        if (f[CONNS].revents) welcome(now);
        tell_pieces(now);
        pthread_mutex_unlock(&p.mu);
    }
    for (int i = 0; i < CONNS; i++) if (p.c[i].fd >= 0) drop(&p.c[i]);
    pthread_mutex_unlock(&p.mu);
    return NULL;
}

int phone_on(int port, const char *page) {
    const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    const int one = 1, fd = socket(AF_INET, SOCK_STREAM, 0);
    struct stat st;
    FILE *f = fopen(page, "re");
    free(p.page);
    p.page = f && fstat(fileno(f), &st) == 0 && st.st_size > 0 ? malloc((size_t)st.st_size + 1) : NULL;
    p.page_n = p.page ? fread(p.page, 1, (size_t)st.st_size, f) : 0;
    if (f) fclose(f);
    p.page_is = 2166136261u;
    for (size_t i = 0; i < p.page_n; i++) p.page_is = (p.page_is ^ (uint8_t)p.page[i]) * 16777619u;
    if (p.page_n) {
        p.page[p.page_n] = 0;
        char *own = strstr(p.page, "data-page=\"00000000\""), is[9];
        snprintf(is, sizeof is, "%08x", p.page_is);
        if (own) memcpy(own + strlen("data-page=\""), is, 8);       /* the page knows which one it is by what it got here */
    }
    mkdir(TG_MUSIC_PHONE, 0700);
    empty_folder();
    for (int i = 0; i < CONNS; i++) p.c[i].fd = p.c[i].piece = -1;
    p.stop = 0;
    p.heard = 0;
    p.why[0] = 0;
    /* a page that is still open from an earlier run of this program must not take a new film for its own */
    if (!p.v.film) p.v.film = 1 + (int)(tgc_mono_ms() % 1000000000);
    p.over = p.v.film;
    p.listener = fd;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (p.page_n && fd >= 0 && bind(fd, (const struct sockaddr *)&a, sizeof a) == 0 && listen(fd, CONNS) == 0 &&
        pthread_create(&p.thread, NULL, serve, NULL) == 0) return 0;
    const int error = errno;
    if (fd >= 0) close(fd);
    p.listener = -1;
    errno = error;
    return -1;
}

void phone_off(void) {
    if (p.listener < 0) return;
    pthread_mutex_lock(&p.mu);
    p.stop = 1;
    pthread_mutex_unlock(&p.mu);
    pthread_join(p.thread, NULL);
    close(p.listener);
    p.listener = -1;
    empty_folder();
}

void phone_look(phone_view *v) {
    pthread_mutex_lock(&p.mu);
    *v = p.v;
    v->film = p.over == p.v.film ? 0 : p.v.film;
    v->here = p.heard && tgc_mono_ms() - p.heard < HERE_MS;
    pthread_mutex_unlock(&p.mu);
}

void phone_shows(film_link *l, const char *path) {
    film_pieces *here = (film_pieces *)(l + 1);
    pthread_mutex_lock(&p.mu);
    p.link = l;
    p.here = here;
    here->size = p.size;
    atomic_store(&here->near[1], pieces() - 1);     /* phones and most programs write a film's index at its end */
    for (int i = 0; i < PIECES; i++) let_go(i);
    if (strcmp(path, p.v.path)) atomic_store(&here->gone, 1);       /* another one was chosen just now */
    pthread_mutex_unlock(&p.mu);
}

void phone_ended(const char *why) {
    pthread_mutex_lock(&p.mu);
    for (int i = 0; i < CONNS; i++) if (p.c[i].piece >= 0) { p.c[i].piece = -1; p.c[i].to = NULL; }
    /* it was not the last one chosen when that has just stopped it; without p.here it never began */
    if (!p.here || !atomic_load(&p.here->gone)) p.over = p.v.film;
    snprintf(p.why, sizeof p.why, "%s", why);
    p.through = p.link && atomic_load(&p.link->through);
    p.link = NULL;
    p.here = NULL;
    pthread_mutex_unlock(&p.mu);
}
