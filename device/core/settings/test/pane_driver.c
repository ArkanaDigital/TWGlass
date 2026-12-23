/* Compare each incremental frame with a fresh premultiplied pane.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/mman.h>
#include <stdlib.h>
#include <string.h>

#include "ui_internal.h"
#include "tgc.h"
#include "tg_popup_share.h"
#include "tg_channel_grid.h"
#include "../../display/uisound.h"

/* core.display's wait on its read-only mapping: a new frame ends it long before the 10 s */
static void *wait_frame(void *arg) {
    const tg_popup_hdr *view = arg;
    const struct timespec t = { 10, 0 };
    int64_t t0 = tgc_mono_ms();
    for (uint32_t seen = view->seq; __atomic_load_n(&view->seq, __ATOMIC_ACQUIRE) == seen && tgc_mono_ms() - t0 < 9000;)
        tg_popup_wait(&view->seq, seen, &t);
    return tgc_mono_ms() - t0 < 5000 ? arg : NULL;
}

/* The channel pickers' opaque card: a moved selection leaves the pixels of a full paint. */
static void pickers(const tg_ui_tab *tab) {
    static char label[14][16];
    tg_ui_item it[16] = { { .label = "Search again", .detail = "All channels", .kind = TG_ITEM_ACTION },
                          { .label = "CHANNELS", .kind = TG_ITEM_HEADER } };
    for (int i = 0; i < 14; i++) {
        snprintf(label[i], sizeof label[i], "R%d", i + 1);
        it[i + 2] = (tg_ui_item){ .label = label[i], .detail = "Video", .kind = i < 13 ? TG_ITEM_ACTION : TG_ITEM_SUBMENU,
                                  .dot = i & 1 ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY, .tag = i == 1 ? "last" : NULL };
    }
    tg_ui_screen s = { .head.title = "Channels", .focus = 1, .tabs = tab, .ntabs = 1, .hint = "BACK  close", .items = it, .n = 16 };
    tg_ui *ui = tg_ui_open_popup("analog");
    assert(ui && ui->popup && !ui->console);
    tg_popup_hdr *ref = calloc(1, ui->popup_len);
    assert(ref);
    *ref = *ui->popup_map;
    const size_t bytes = ui->popup_len - sizeof *ref;
    tg_ui_pane(ui, &s);
    tg_ui_present(ui);
    for (int k = 0; k < 30; k++) {              /* down to the last row and back up */
        const int old = s.sel, at = k < 15 ? k : 29 - k;
        s.sel = at ? at + 1 : 0;
        tg_ui_reselect(ui, &s, old);
        tg_ui_present(ui);
        tg_ui_pane(ui, &s);
        tg_popup_write(ref, ui->px, TG_UI_W);
        assert(!memcmp(tg_popup_pixels(ref), tg_popup_pixels(ui->popup_map), bytes));
    }
    for (int bands = 5; bands <= 11; bands += 6) {
        tg_channel ch[88];
        const int n = bands * 8;
        for (int i = 0; i < n; i++)
            ch[i] = (tg_channel){ .band = i / 8, .ch = i % 8, .freq = 5470 + 37 * i % 500, .dbm = -i, .hit = i % 5 == 0, .unseen = i % 3 == 0 };
        int was = -1;
        for (int at = 0; at < n; at = at * 2 + 1) {
            tg_grid_draw(ui, ch, n, at, was, NULL, 0);
            memset(ui->px, 0, (size_t)TG_UI_W * TG_UI_H * 4);
            tg_grid_paint(ui, ch, n, at, "Channel grid", NULL, NULL, 0);
            tg_popup_write(ref, ui->px, TG_UI_W);
            assert(!memcmp(tg_popup_pixels(ref), tg_popup_pixels(ui->popup_map), bytes));
            was = at;
        }
    }
    free(ref);
    tg_ui_close(ui);
}

int main(void) {
    unsigned down = 0;
    assert(!ui_key_fresh(&down, TG_UI_LEFT, 2));
    assert(ui_key_fresh(&down, TG_UI_DOWN, 1));
    assert(!ui_key_fresh(&down, TG_UI_LEFT, 2));
    assert(ui_key_fresh(&down, TG_UI_DOWN, 2));
    assert(ui_key_fresh(&down, TG_UI_DOWN, 0));
    assert(!ui_key_fresh(&down, TG_UI_DOWN, 2));

    tg_ui_tab tab = { .label = "Mods", .icon = TG_ICON_APPS };
    tg_ui_item rows[] = {
        { .label = "One", .kind = TG_ITEM_SUBMENU, .icon = TG_ICON_DISPLAY },
        { .label = "Two", .kind = TG_ITEM_SUBMENU, .detail = "Subtitle" },
        { .label = "Settings", .kind = TG_ITEM_HEADER },
        { .label = "Three", .kind = TG_ITEM_TOGGLE, .value = "1" },
        { .label = "Four", .kind = TG_ITEM_PICKER, .value = "Choice" },
        { .label = "Five", .kind = TG_ITEM_SLIDER, .pos = 3, .max = 10 },
        { .label = "Six", .kind = TG_ITEM_CHOICE, .value = "Off" },
        { .label = "Seven", .kind = TG_ITEM_ACTION, .danger = 1 },
        { .label = "Status", .kind = TG_ITEM_ROW, .value = "Ready" },
        { .label = "Apply", .kind = TG_ITEM_BAR, .value = "1" }
    };
    tg_ui_screen s = { .head.title = "Mods", .focus = 1, .tabs = &tab, .ntabs = 1, .hint = "BACK  mods",
                       .items = rows, .n = sizeof rows / sizeof rows[0], .pinned = 1 };
    char path[TGC_PATH_MAX];
    tgc_join(path, sizeof path, TG_PATH_RUN, TG_FILE_POPUP_SOCKET);
    int server = ui_datagram_open(path);
    assert(server >= 0);
    tg_ui *ui = tg_ui_open_pane("settings", &s);
    assert(ui && ui->popup && ui->popup_map->seq == 2);
    struct stat st;
    assert(!fstat(ui->popup_fd, &st) && st.st_size == 0);
    int fd = tg_popup_receive(server, st.st_ino);
    assert(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
    assert(ftruncate(fd, 0) < 0);
    tg_popup_hdr *view = mmap(NULL, ui->popup_len, PROT_READ, MAP_SHARED, fd, 0);
    assert(view != MAP_FAILED);
    close(fd);
    tg_popup_hdr *ref = calloc(1, ui->popup_len);
    assert(ref);
    *ref = *ui->popup_map;
    ref->seq = 0;
    int order[] = {1, 3, 4, 5, 6, 7, 9, 0, 9, 7, 6, 5, 4, 3, 1, 0};
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        int old = s.sel;
        s.sel = order[i];
        tg_ui_reselect(ui, &s, old);
        if (!i) assert(ui->damage.y1 - ui->damage.y0 < ui->pop_h / 2);
        tg_ui_present(ui);
        int box[4];
        memcpy(box, ui->row_box, sizeof box);
        tg_ui_pane(ui, &s);
        assert(ui->row_box_ok && !memcmp(box, ui->row_box, sizeof box));
        tg_popup_write_card(ref, ui->px + view->y * TG_UI_W + view->x, TG_UI_W, 1);
        assert(!memcmp(tg_popup_pixels(ref), tg_popup_pixels(view), ui->popup_len - sizeof *ref));
    }
    /* Go back to the rail and open again. The gap and the closed sheet must be
     * transparent. A repeated paint must not accumulate alpha. */
    for (int i = 0; i < 4; i++) {
        s.focus = i >= 2;
        assert(ui_key_fresh(&ui->pressed, TG_UI_LEFT, 1));
        tg_ui_pane(ui, &s);
        assert(ui_key_fresh(&ui->pressed, TG_UI_LEFT, 2) == (i % 2));
        tg_ui_present(ui);
        const uint32_t *line = tg_popup_pixels(view) + 80 * view->w;
        assert(view->x + view->w == TG_UI_W - 128 && view->y == 90);
        assert(view->y + view->h <= 970);
        assert(line[view->w - CONSOLE_RAIL - 1] == 0);
        assert(line[view->w - 24] == 0xd007101fu);   /* #091426 at alpha 208 */
        assert((line[24] >> 24) == (s.focus ? 208 : 0));
        tg_popup_write_card(ref, ui->px + view->y * TG_UI_W + view->x, TG_UI_W, 1);
        assert(!memcmp(tg_popup_pixels(ref), tg_popup_pixels(view), ui->popup_len - sizeof *ref));
    }
    for (int i = 0; i < view->w * view->h; i++) {
        uint32_t p = tg_popup_pixels(view)[i], a = p >> 24;
        assert((p & 255) <= a && (p >> 8 & 255) <= a && (p >> 16 & 255) <= a);
    }
    pthread_t waiter;
    void *woken;
    assert(!pthread_create(&waiter, NULL, wait_frame, view));
    tgc_sleep_ms(50);
    tg_ui_message(ui, "Applying…", NULL);
    tg_ui_present(ui);
    assert(!pthread_join(waiter, &woken) && woken);
    int letters = 0;
    for (int y = 60; y < 140; y++) for (int x = 154; x < 450; x++)
        letters += tg_popup_pixels(view)[y * view->w + x] == 0xfff6f3ecu;
    assert(letters > 100);
    free(ref);
    munmap(view, ui->popup_len);
    tg_ui_close(ui);
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    assert(tg_popup_send(pair[0], server, 1));
    assert(tg_popup_receive(pair[1], 1) == -1);  /* not a fixed-size frame */
    close(pair[1]);
    close(pair[0]);
    close(server);
    ui = tg_ui_open_pane("settings", &s);
    assert(ui && ui->popup && !fstat(ui->popup_fd, &st) && (size_t)st.st_size == ui->popup_len);
    tg_ui_close(ui);
    pickers(&tab);
}
