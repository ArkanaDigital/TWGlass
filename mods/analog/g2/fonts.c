// SPDX-License-Identifier: AGPL-3.0-or-later
/* Keep the same five G3 atlases in the verified receiver. The standalone
 * G2 install has no separate settings directory from which to load fonts. */
#include "ui_internal.h"
#include "console.h"

#define ATLAS(name) \
    __asm__(".pushsection .rodata\n" \
            "tg_" #name ":\n.incbin \"" G2_FONT_DIR "/" #name ".tgf\"\n" \
            "tg_" #name "_end:\n.popsection\n"); \
    extern const uint8_t tg_##name[], tg_##name##_end[]

ATLAS(body);
ATLAS(strong);
ATLAS(small);
ATLAS(title);
ATLAS(mono);

int g2_fonts_load(tg_ui *ui) {
#define FONT(id, name) ui_font_init(&ui->font[id], tg_##name, (uintptr_t)tg_##name##_end - (uintptr_t)tg_##name)
    return FONT(TG_FONT_BODY, body) || FONT(TG_FONT_STRONG, strong) || FONT(TG_FONT_SMALL, small) ||
           FONT(TG_FONT_TITLE, title) || FONT(TG_FONT_MONO, mono);
}
