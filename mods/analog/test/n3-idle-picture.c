// SPDX-License-Identifier: AGPL-3.0-or-later
// The N3's idle screen slides its picture left: whatever its size, it must cover the screen from the first step to the last.
#include <assert.h>
#include "../n3/analog-n3/mods/mods/background/background.c"

enum { W = 1920, H = 1080, SLIDE = 30000 / 80 };       /* DJI's timers: a pixel every 80 ms, a new picture every 30 s */

typedef struct { char pad[0x28]; void *surface; char pad2[8]; bg_point size; } bitmap_t;     /* the UI's bitmap */
static _Alignas(16) char dialog[0x200];
static int image_class, canvas_class, memory = 1;
static bitmap_t picture, canvas;
static bg_rect part;
#define SHOWN (*(bitmap_t **)(dialog + 0xb0 + 0x68))

static void *new_object(const void *class, void *arg)
{
    assert(class == &canvas_class && !arg);
    canvas = (bitmap_t){0};
    return &canvas;
}
static void set_size(void *c, bg_point size) { assert(c == &canvas); canvas.size = size; }
static void scale(void *c, bg_rect clip, void *from, int frame, bg_rect to, bg_rect src,
                  unsigned tl, unsigned tr, unsigned br, unsigned bl, char blend, char filter)
{
    const bg_rect all = { 0, 0, canvas.size.x, canvas.size.y };
    assert(c == &canvas && from == &picture && !frame && !blend && filter);
    assert(!memcmp(&clip, &all, sizeof all) && !memcmp(&to, &all, sizeof all));
    assert((tl & tr & br & bl) == 0xffffffffu);
    if (memory) canvas.surface = &memory;
    part = src;
}
static void set_bitmap(void *image, void *bitmap) { assert(image == dialog + 0xb0); SHOWN = bitmap; }

static const bg_ui_t ui = { &image_class, &canvas_class, new_object, set_size, scale, set_bitmap };

static void load(int w, int h, const bg_ui_t *u)
{
    picture = (bitmap_t){ .surface = &picture, .size = {w, h} };
    SHOWN = &picture;
    bg_cover_slide(dialog, u);
}

int main(void)
{
    static const int sizes[][2] = { {1920, 1080}, {1280, 720}, {1080, 1920}, {6000, 1000}, {3840, 2160}, {2304, 1000} };
    *(void **)(dialog + 0xb0) = &image_class;

    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        const int w = sizes[i][0], h = sizes[i][1];
        load(w, h, &ui);
        /* DJI draws it unscaled from the left edge. */
        assert(SHOWN == &canvas && canvas.size.x - SLIDE >= W && canvas.size.y == H);
        const int pw = part.x2 - part.x1, ph = part.y2 - part.y1;
        const double stretch = (double)canvas.size.x / pw / ((double)canvas.size.y / ph);
        assert(part.x1 >= 0 && part.y1 >= 0 && part.x2 <= w && part.y2 <= h);
        assert(pw == w || ph == h);                                             /* no more cut off than needed, */
        assert(part.x1 - (w - part.x2) <= 1 && part.y1 - (h - part.y2) <= 1);   /* on both sides alike */
        assert(stretch > 0.997 && stretch < 1.003);
    }
    load(1920, 1080, &ui);
    assert(part.x1 == 0 && part.x2 == 1920 && part.y1 == 90 && part.y2 == 990);

    /* DJI's own pictures stay as they are, and so does everything when something is not as expected. */
    load(2304, 1080, &ui);
    assert(SHOWN == &picture);
    load(0, 0, &ui);
    assert(SHOWN == &picture);
    memory = 0;
    load(1920, 1080, &ui);
    assert(SHOWN == &picture);
    memory = 1;
    bg_ui_t other = ui;
    other.set_size = 0;
    load(1920, 1080, &other);
    assert(SHOWN == &picture);
    *(void **)(dialog + 0xb0) = dialog;
    load(1920, 1080, &ui);
    assert(SHOWN == &picture);
    return 0;
}
