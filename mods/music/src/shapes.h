/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Shapes with smooth edges, each told by the distance to its edge: negative inside, in pixels. */
#ifndef MUSIC_SHAPES_H
#define MUSIC_SHAPES_H

#include <math.h>
#include <stdint.h>

#include "tg_ui.h"

static inline float unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static inline uint32_t fade(uint32_t argb, float k) {
    return (uint32_t)((float)(argb >> 24) * unit(k) + .5f) << 24 | (argb & 0xffffff);
}

/* COLOR wherever D is negative, looked for from X0, Y0 to X1, Y1. D is told from x and y, a pixel's place; all of
 * them are seen from (CX, CY). */
#define AREA(ui, CX, CY, X0, Y0, X1, Y1, COLOR, D) do { \
    for (int y_ = (Y0); y_ < (Y1); y_++) for (int x_ = (X0); x_ < (X1); x_++) { \
        const float x = (float)x_ + .5f, y = (float)y_ + .5f, in_ = .5f - (D); \
        (void)x; (void)y; \
        if (in_ > 0) tg_ui_rect(ui, (int)(CX) + x_, (int)(CY) + y_, 1, 1, 0, fade(COLOR, in_)); \
    } } while (0)
#define SHAPE(ui, CX, CY, R, COLOR, D) do { \
    const int r_ = (int)(R) + 1; \
    AREA(ui, CX, CY, -r_, -r_, r_, r_, COLOR, D); } while (0)

static inline float d_disc(float x, float y, float r) { return hypotf(x, y) - r; }

static inline float d_line(float x, float y, float ax, float ay, float bx, float by, float r) {
    const float dx = bx - ax, dy = by - ay, t = unit(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy));
    return hypotf(x - ax - t * dx, y - ay - t * dy) - r;
}

/* half its width and height, the corners' radius */
static inline float d_box(float x, float y, float w, float h, float r) {
    const float qx = fabsf(x) - w + r, qy = fabsf(y) - h + r;
    return hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - r;
}

/* a round-ended arc: `half` to both sides of the direction `mid`, in radians clockwise from the right */
static inline float d_arc(float x, float y, float r, float mid, float half, float thick) {
    const float c = cosf(mid), s = sinf(mid), u = x * c + y * s, v = fabsf(y * c - x * s);
    return (atan2f(v, u) <= half ? fabsf(hypotf(u, v) - r) : hypotf(u - r * cosf(half), v - r * sinf(half))) - thick;
}

/* pointing right, its corners `r` from the middle */
static inline float d_triangle(float x, float y, float r, float round) {
    const float k = sqrtf(3), a = r * k / 2;
    float p = fabsf(y) - a, q = x + a / k;
    if (p + k * q > 0) { const float t = p; p = (t - k * q) / 2; q = (-k * t - q) / 2; }
    p -= fminf(fmaxf(p, -2 * a), 0);
    return -hypotf(p, q) * (q < 0 ? -1 : 1) - round;
}

enum { G_NONE, G_PLAY, G_PAUSE, G_NEXT, G_PREVIOUS, G_FORWARD, G_BACK, G_MORE, G_LESS, G_UP, G_DOWN, G_LEFT, G_RIGHT, G_HEADPHONES,
       G_EARBUDS, G_PHONE, G_CHECK };

/* a sign drawn in 20 units */
static inline float d_sign(int sign, float x, float y) {
    switch (sign) {
    case G_PLAY: return d_triangle(x + 1, y, 8.5f, 1.2f);
    case G_PAUSE: return d_box(fabsf(x) - 4.2f, y, 2.3f, 7.8f, 1.4f);
    case G_PREVIOUS: x = -x; /* fall through */
    case G_NEXT: return fminf(d_triangle(x + 2, y, 7.5f, .8f), d_box(x - 6.4f, y, 1.5f, 6.9f, 1.2f));
    case G_BACK: x = -x; /* fall through */
    case G_FORWARD: return fminf(d_triangle(x + 4.6f, y, 5.6f, .8f), d_triangle(x - 3.6f, y, 5.6f, .8f));
    case G_MORE: return fminf(d_box(x, y, 7, 1.5f, 1.5f), d_box(x, y, 1.5f, 7, 1.5f));
    case G_LESS: return d_box(x, y, 7, 1.5f, 1.5f);
    case G_LEFT: x = -x; /* fall through */
    case G_RIGHT: return d_line(x, fabsf(y), 3, 0, -3, 6, 1.5f);
    case G_UP: y = -y; /* fall through */
    case G_DOWN: return d_line(fabsf(x), y, 0, 3, 6, -3, 1.5f);
    case G_HEADPHONES:
        return fminf(d_arc(x, y - 1, 7.6f, -(float)M_PI / 2, 1.75f, 1.1f), d_box(fabsf(x) - 6.9f, y - 4.6f, 2.2f, 4, 1.6f));
    case G_EARBUDS: {
        x = fabsf(x) - 6.6f;
        const float head = d_disc(x, y + 4.6f, 4), bud = fminf(head, d_line(x, y, 2.3f, -4, 2.3f, 7.8f, 1.7f));
        return fminf(fmaxf(bud, 1 - hypotf(x - .2f, y + 4.8f)), fmaxf(d_disc(x + 3.6f, y + 3.9f, 2.6f), .9f - head));
    }
    case G_PHONE: return fminf(fmaxf(d_box(x, y, 5.8f, 9.8f, 2.2f), -d_box(x, y, 4.6f, 8.6f, 1.1f)), d_box(x, y - 6.8f, 1.5f, .4f, .4f));
    case G_CHECK: return fminf(d_line(x, y, -6.5f, .5f, -2, 5, 1.6f), d_line(x, y, -2, 5, 6.8f, -5, 1.6f));
    default: return 1;
    }
}

static inline void sign(tg_ui *ui, int which, float cx, float cy, float size, uint32_t argb) {
    const float k = size / 20;
    SHAPE(ui, cx, cy, size * .7f, argb, d_sign(which, x / k, y / k) * k);
}
#endif
