/* Open Avatar control state adapted for TWGlass. SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef AVATAR_MENU_H
#define AVATAR_MENU_H
#include <stddef.h>
#include <stdint.h>
#include "tg_ui.h"
#include "ml_channel.h"
#include "ml_heat.h"
#include "ml_rec.h"

#define AV_FEED_Y  976              /* the feed row: AV_FEED_H lines of the whole width */
#define AV_FEED_H  104
#define AV_BAR_Y   742              /* the quick bar, down to the feed row's end */
#define AV_BAR_H   (AV_FEED_Y + AV_FEED_H - AV_BAR_Y)

#define AV_CHANNELS MLC_CHANNELS         /* ml_channels[]; which of them, and their names, by av_live.fcc */

/* what the receiver said last (its ml-status lines) and what the session knows; -1 or 0 where nothing is known */
typedef struct {
    char    link[12];               /* off, wait, silent, pair, link, video */
    int     ok, kbps, fps, ms, dist, bars, level;
    int     mv, temp, snr, standby, armed; int tel;     /* the VTX's report; tel: there is one */
    int     mv_top;                                     /* the most it had since it is linked */
    int     rec, room;              /* its recording as it says: 0 idle, 1 records, 2 no card or a full one, -1 not known; free on its card, tenths of a GB */
    int     rec_vtx, rec_gog, rec_s;  /* the VTX, the goggles are recording (the session, ml_rec.h), for so many seconds */
    char    say[48]; uint32_t say_tone;                 /* a word to the pilot for some seconds, in the feed row (the session) */
    int     rad, amp, chip, heat, hot;                  /* the goggles' own radio: known; its amplifiers and its chip, C; MLH_*: fine, hot, land; the temperature that is said (ml_heat.h) */
    char    vtx[12];                /* its number, "" */
    int     size, cam;              /* 1080, 720; 60, 100 */
    int     mod;                    /* bits of a tone asked for now: 2, 4, 6; less than chosen while the signal is weak */
    int     wide;                   /* the 40 MHz channel, 50 Mbit/s: 0 not asked for, 1 in use, 2 it did not work or hold, 3 being changed to or from */
    int     cmd_id, cmd_state;      /* AV_SENDING.. of the last order */
    char    bound[12];              /* the VTX just paired with */
    int     bind;                   /* a step of pairing (AV_BIND_*), 0: none */
    int     two;                    /* two VTXs answer at the same time */
    int     fresh;                  /* the VTX being bound gives a picture */
    char    saved[96];              /* every VTX that was bound, the last used first: "1902abcd, 19021234" (the session) */
    int     battery, charging;      /* the goggles', % */
    int     channel;                /* index */
    int     fcc;                    /* the FCC channels and powers are allowed (the setting) */
    int     scanning, scanned;
    int     hunt, hunted;           /* the VTX is called on this channel (index + 1), 0 no; how it ended: 1 found, 2 no answer */
    int     hold;                   /* seconds until the VTX takes another size or rate */
    int     to_size, to_fps;        /* the size and rate it has been told and does not have yet, 0 none (the session, from av_menu) */
    struct { double db, low; int busy, have; } scan[AV_CHANNELS];
    int     link_s;                 /* seconds with a picture */
    int     gap;                    /* ms since the VTX's last good block, -1 unknown */
    int     osd;                    /* the flight controller's OSD is over the picture */
    unsigned long long osd_top, osd_low;      /* the columns it uses in its first and last row, a bit each */
    int     lost;                   /* the picture was there and is gone for so many seconds + 1 (the session); 0: it is not lost */
} av_live;
enum { AV_SENDING = 1, AV_DONE, AV_NO_ANSWER, AV_REFUSED = 8 };
enum { AV_BIND_WAIT = 1, AV_BIND_HEARD, AV_BIND_NAME, AV_BIND_AGAIN, AV_BIND_LINK, AV_BIND_OK, AV_BIND_FAILED };

/* the mod's own settings */
typedef struct {
    int quality;                    /* the most asked for: 0 QPSK, 1 16-QAM, 2 64-QAM, 3 64-QAM in the 40 MHz channel, where the VTX has one */
    int overlay, feed, debug, ranging, weak;
    int lowbat;                     /* hundredths of a volt a cell, 0 off */
    int antennas;                   /* 0 all four, 1 two */
    int osd;                        /* show the flight controller's OSD */
    int fcc, autoch;                /* the FCC channels and powers; the channel is chosen by itself */
    int recdev, takeoff;            /* what records (MLV_*); arming starts and disarming stops it */
} av_config;

typedef struct {
    int  (*order)(const char *text);                                  /* to the receiver, "cam 20 400": its number, or 0 */
    void (*config)(const char *key, const char *value, int restart);  /* store a setting; restart: the receiver starts again with it */
    void (*channel)(int index);
    void (*scan)(int find);                                           /* find: call the VTX channel by channel, and stay where it answers; else how busy they are */
    void (*record)(void);                                             /* starts, or stops what runs */
    void (*bind)(void);
    void (*bind_stop)(void);
    int  (*log_tail)(char *out, size_t n);                            /* the end of the session's log */
    const char *data_dir;                                             /* where the values sent to each VTX are kept */
    const char *version;
} av_host;

/* the settings a VTX is sent. It never tells its values: shown is what was last sent from here and answered (a file for each VTX) */
enum { AVS_SCENE, AVS_EV, AVS_SAT, AVS_SHARP, AVS_WB, AVS_ROTATE, AVS_RATIO, AVS_DNR3, AVS_SHUTTER, AVS_ISO, AVS_ISOMODE, AVS_DNR2, AVS_RECSIZE, AVS_LOOP,
       AVS_EIS, AVS_RECTIME, AVS_RSAT, AVS_RSHARP, AVS_FLICKER, AVS_POWER, AVS_STANDBY, AVS_SIZE, AVS_FPS, AVS_TYPE, AVS_COUNT };      /* (AVS_TYPE: which VTX it is, told by the user; not sent) */

typedef struct {
    int     bind_ran; int64_t bound_at;       /* the bind page: a binding has begun since it was opened; when the VTX was bound */
    int     page, row, edit, pick;       /* edit: a value is being chosen, pick: which */
    int     quick, tile;                      /* the quick bar instead of the menu; its tile */
    int     ask, ask_sel, ask_arg;            /* a question over the menu */
    int     scroll;
    char    note[64]; uint32_t note_tone; int64_t note_until;
    int     back_row[8]; int64_t confirm_until;
    /* the order under way */
    int     sent_id, sent_what, sent_value; int64_t sent_at;
    int     mode_q;                           /* a mode under way: its bitrate, when the picture has its size and rate (index + 1) */
    int     big_id, big_size, big_fps; int64_t big_at, big_late;   /* a size or rate under way: the VTX may take it only 20 s later */
    int     was_hunt;
    int64_t still;                            /* the VTX was told something that stops its picture for some seconds: until then that is no lost signal */
    /* camera settings are tried on the picture while they are being chosen: what the VTX is to have (option + 1, 0 nothing to do), from when; what it had */
    int     goal[AVS_COUNT]; int64_t due[AVS_COUNT]; int orig;
    /* values known for the VTX */
    char    vtx[12]; int value[AVS_COUNT], known[AVS_COUNT];
    int     dirty;
    int     low; int64_t low_at;              /* without FCC: the VTX is told 25 mW once a link: 0 to do (not before), 1 sent, 2 done */
} av_menu;

void av_init(av_menu *m);
void av_open(av_menu *m, int quick);
enum { AV_STAY, AV_CLOSE, AV_EXIT };
int  av_key(av_menu *m, const av_host *h, const av_live *l, const av_config *c, int key, int64_t now_ms);
/* the menu goes away: a value being tried and not kept goes back */
void av_leave(av_menu *m, int64_t now_ms);
/* after each new status, the menu open or not: answers to orders, the values of another VTX. 1: something shown changed */
int  av_track(av_menu *m, const av_host *h, const av_live *l, int64_t now_ms);
/* the whole menu, or the quick bar with the feed row, on a cleared canvas */
void av_draw(av_menu *m, tg_ui *ui, const av_live *l, const av_config *c, const av_host *h, int64_t now_ms);
/* -1 while waiting or on a different page, 255 while showing success, 0 to close */
int av_bound(av_menu *m, const av_live *l, int64_t now_ms);
/* the feed row at AV_FEED_Y, on a cleared part of the canvas */
void av_feed(tg_ui *ui, const av_live *l, const av_config *c);
/* the same beside the flight controller's OSD (20 rows of 54 lines): in its last row, or in its first one (AV_FEED_H lines from the top) if only that is free; if
 * neither is, in the last one without what stands in the OSD's way */
enum { AV_FEED_USUAL, AV_FEED_LOW, AV_FEED_TOP };
int  av_feed_where(const av_live *l, const av_config *c);
void av_feed_at(tg_ui *ui, const av_live *l, const av_config *c, int where);
/* the OSD's rows that nothing of the menu covers, a bit each */
unsigned av_osd_rows(const av_menu *m, int open);
/* the same under the open menu, whose canvas is drawn already: the feed row alone */
void av_feed_again(const av_menu *m, tg_ui *ui, const av_live *l, const av_config *c);
/* a short message, alpha 0..255, in the box x, y, w, h */
void av_hello(tg_ui *ui, int x, int y, int w, int h, int alpha, const char *text);
/* the picture is gone: a red box, brighter with `lit` */
void av_warning(tg_ui *ui, int x, int y, int w, int h, const char *title, const char *text, int lit);
void av_clear(tg_ui *ui, int x, int y, int w, int h);
/* one line for the status box and its colour */
const char *av_status(const av_live *l, const av_config *c, uint32_t *tone, char *buf, size_t n);
/* key=value ... of an ml-status line */
void av_parse(av_live *l, const char *line);
#endif
