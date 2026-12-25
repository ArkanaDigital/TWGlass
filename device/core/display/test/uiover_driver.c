/* A picture under the canvas (tg_ui_present_over) against the same sum worked out exactly, for canvases that cover
 * nothing, everything and any part of a pixel. Prints by how much the frame is off at most. */
#define _GNU_SOURCE                 /* ui.c asks for it too, but after these */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.c"

static uint8_t picture[FRAME_BYTES];

static uint32_t any(void) { static uint32_t s = 1; s ^= s << 13; s ^= s >> 17; return s ^= s << 5; }

static void draw(void *user, int from, int n, uint8_t *luma, uint8_t *chroma, int stride) {
    (void)user;
    for (int y = 0; y < n; y++) memcpy(luma + y * stride, picture + (from + y) * STRIDE, TG_UI_W);
    for (int y = 0; y < n / 2; y++) memcpy(chroma + y * stride, picture + LUMA + (from / 2 + y) * STRIDE, TG_UI_W);
}

int main(void) {
    enum { TOP = 296 };             /* nothing is drawn above, and the app says so */
    static const double weight[3][3] = { { 47, 157, 16 }, { -26, -87, 112 }, { 112, -102, -10 } };
    tg_ui *ui = tg_ui_open("test");
    double worst[2] = { 0, 0 };
    if (!ui) return 1;
    uint32_t *px = tg_ui_pixels(ui);
    for (size_t i = 0; i < sizeof picture; i++) picture[i] = (uint8_t)(16 + any() % 220);
    for (int y = 0; y < TG_UI_H; y++)
        for (int x = 0; x < TG_UI_W; x++) {
            const uint32_t colour = any(), alpha = y < TOP ? 0 : y < 500 ? (x < 700 ? 0 : 255) : y < 700 ? (uint32_t)x * 255 / (TG_UI_W - 1) : any() & 255;
            px[y * TG_UI_W + x] = (colour & 0xffffff) | alpha << 24;
        }
    if (tg_ui_present_over(ui, draw, NULL, TOP, TG_UI_H, 0) < 0) return 1;
    for (int y = 0; y < TG_UI_H; y++)
        for (int x = 0; x < TG_UI_W; x++)
            for (int c = 0; c < (y & 1 ? 1 : 2); c++) {
                double covered = 0, colour = 0;             /* of the one pixel, or of the four that share a colour */
                const int n = c ? 4 : 1, at = c ? LUMA + y / 2 * STRIDE + x : y * STRIDE + x;
                for (int k = 0; k < n; k++) {
                    const uint32_t p = c ? px[(y + k / 2) * TG_UI_W + (x & ~1) + k % 2] : px[y * TG_UI_W + x];
                    const double *w = weight[c ? 1 + (x & 1) : 0], a = (p >> 24) / 255. / n;
                    covered += a;
                    colour += a * ((c ? 128 : 16) + (w[0] * (p >> 16 & 255) + w[1] * (p >> 8 & 255) + w[2] * (p & 255)) / 256);
                }
                worst[c] = fmax(worst[c], fabs(picture[at] * (1 - covered) + colour - ui->va[0][at]));
            }
    for (int i = 0; i < TG_UI_W * TG_UI_H; i++) px[i] = 0xffc83c5a;
    if (tg_ui_present_over(ui, draw, NULL, 0, TG_UI_H, 0) < 0) return 1;       /* its dump: what a screenshot shows */
    tg_ui_close(ui);
    printf("%s %s\n", worst[0] < 1.01 ? "luma" : "luma off", worst[1] < 1.01 ? "chroma" : "chroma off");
    return 0;
}
