/* Compare each incremental frame with a fresh pane and a full alpha conversion.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "ui_internal.h"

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
    tg_ui *ui = tg_ui_open_pane("settings", &s);
    assert(ui && ui->popup && ui->popup_map->seq == 2);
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
        tg_popup_write(ref, ui->px, TG_UI_W);
        assert(!memcmp(tg_popup_pixels(ref), tg_popup_pixels(ui->popup_map), ui->popup_len - sizeof *ref));
    }
    free(ref);
    tg_ui_close(ui);
}
