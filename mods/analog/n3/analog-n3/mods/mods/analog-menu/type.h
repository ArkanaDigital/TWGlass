// SPDX-License-Identifier: GPL-3.0-or-later
// Atkinson Hyperlegible, SIL OFL 1.1. Include the license with the two G3 atlases.
#pragma once
// Give each atlas its own hidden ELF symbol. AArch64 GOT relocations to
// assembly-local labels can otherwise resolve both font pointers to small.
#define AM_EMBED(name, file) \
    __asm__(".pushsection .rodata\n.balign 4\n.global " #name "\n.hidden " #name \
            "\n" #name ":\n.incbin \"" AM_FONTS "/" file "\"\n.popsection\n")
AM_EMBED(am_small, "small.tgf");
AM_EMBED(am_strong, "strong.tgf");
AM_EMBED(am_ofl, "OFL.txt");

// TGF1 layout in device/lib/ui/font/gen_font.py. Printable ASCII is contiguous.
typedef struct {
    uint32_t code;
    uint16_t w, h;
    int16_t x, y;
    uint16_t advance, pad;
    uint32_t offset;
} am_glyph_t;
typedef struct {
    char magic[4];
    uint16_t size, height, ascent, count;
    uint32_t reserved;
    am_glyph_t glyphs[];
} am_font_t;
_Static_assert(sizeof(am_glyph_t) == 20 && sizeof(am_font_t) == 16, "TGF1");
extern const am_font_t am_small, am_strong;

static inline uint32_t am_mix_rgb(uint32_t c1, uint32_t c2, int t256)
{
    uint32_t t = (uint32_t)(t256 < 0 ? 0 : t256 > 256 ? 256 : t256);
    uint32_t it = 256u - t;
    uint32_t rb = (((c1 & 0x00ff00ffu) * it + (c2 & 0x00ff00ffu) * t) >> 8) & 0x00ff00ffu;
    uint32_t g  = (((c1 & 0x0000ff00u) * it + (c2 & 0x0000ff00u) * t) >> 8) & 0x0000ff00u;
    return 0xFF000000u | rb | g;
}

static const am_glyph_t *am_next_glyph(const am_font_t *f, const char **p)
{
    unsigned ch = (unsigned char)*(*p)++;
    if (ch >= 32 && ch < 127) return &f->glyphs[ch - 32];
    // Additional symbols used in the console, including degrees and ellipses.
    if (ch >= 0xc2 && ch <= 0xef) {
        unsigned n = ch < 0xe0 ? 1 : 2;
        ch &= n == 1 ? 31 : 15;
        while (n-- && (**p & 0xc0) == 0x80) ch = ch * 64 + (*(*p)++ & 63);
        for (unsigned i = 95; i < f->count; ++i)
            if (f->glyphs[i].code == ch) return &f->glyphs[i];
    }
    return &f->glyphs['?' - 32];
}

static int am_text_w(const char *s, int scale)
{
    const am_font_t *f = scale == 3 ? &am_strong : &am_small;
    int w = 0;
    while (*s) w += am_next_glyph(f, &s)->advance;
    return w;
}

static void am_label(uint32_t *fb, int stride, int x, int cy, const char *s,
                     int scale, uint32_t c, int max_w)
{
    const am_font_t *f = scale == 3 ? &am_strong : &am_small;
    const uint8_t *atlas = (const uint8_t *)(f->glyphs + f->count);
    int right = x + max_w;
    if (right > AM_FRAME_W) right = AM_FRAME_W;
    // The glyph origin is the line top. Centre the capital height on cy.
    int y = cy - f->ascent + f->size * 7 / 20;
    int truncate = am_text_w(s, scale) > max_w;
    const char *dots = "…";
    const am_glyph_t *ellipsis = truncate ? am_next_glyph(f, &dots) : NULL;
    while (*s) {
        const am_glyph_t *g = am_next_glyph(f, &s);
        if (ellipsis && x + g->advance + ellipsis->advance > right) {
            g = ellipsis;
            s = "";
        }
        if (x + g->advance > right) break;
        for (int j = 0; j < g->h; ++j) {
            int yy = y + g->y + j;
            if ((unsigned)yy >= AM_FRAME_H) continue;
            const uint8_t *coverage = atlas + g->offset + j*g->w;
            for (int i = 0; i < g->w; ++i) {
                int xx = x + g->x + i;
                unsigned a = coverage[i];
                if (!a || xx < 0 || xx >= right) continue;
                uint32_t *px = fb + (long)yy*stride + xx;
                *px = a == 255 ? c : am_mix_rgb(*px, c, a);
            }
        }
        x += g->advance;
    }
}

static inline void am_text_clipped(uint32_t *fb, int stride, int x, int y,
                            const char *s, int scale, uint32_t c, int max_w)
{
    am_label(fb, stride, x, y + scale*7/2, s, scale, c, max_w);
}

static inline void am_text(uint32_t *fb, int stride, int x, int y, const char *s, int scale, uint32_t c)
{
    am_text_clipped(fb, stride, x, y, s, scale, c, AM_FRAME_W - x);
}
