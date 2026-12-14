// SPDX-License-Identifier: AGPL-3.0-or-later
/* Optional local SDL2 window. Only draw in the application's own surface.
 * Display each field as it arrives, with no frame queue or opposite-field wait. */
#include "display.h"
#include <SDL.h>

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *texture;
static uint8_t uv[2][CVBS_OUT_H_MAX / 2][CVBS_OUT_W / 2];

void display_clear(void) {
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);
}

int display_open(void) {
    if (SDL_Init(SDL_INIT_VIDEO)) return -1;
    window = SDL_CreateWindow("TWGlass G2 | bench", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              960, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) return -1;
    renderer = SDL_CreateRenderer(window, -1, 0);
    if (!renderer || SDL_RenderSetLogicalSize(renderer, 640, 480)) return -1;
    SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT709);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING,
                                CVBS_OUT_W, CVBS_OUT_H_MAX);
    if (!texture) return -1;
    display_clear();
    return 0;
}

int display_quit(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e))
        if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE))
            return 1;
    return 0;
}

int display_field(const fm_cvbs_demod_t *field) {
    /* The demodulator already emits BT.709 YUV422. Average adjacent rows
     * of chroma for I420, passing the luma plane through unchanged. */
    for (int c = 0; c < 2; c++)
        for (int y = 0; y < field->out_h / 2; y++)
            for (int x = 0; x < CVBS_OUT_W / 2; x++)
                uv[c][y][x] = (field->out_c[c][2*y][x] + field->out_c[c][2*y+1][x] + 1) / 2;
    SDL_Rect src = {0, 0, CVBS_OUT_W, field->out_h};
    SDL_Rect dst = {0, 0, 640, 480};
    if (SDL_UpdateYUVTexture(texture, &src, field->out_y[0], CVBS_OUT_W,
                             uv[0][0], CVBS_OUT_W/2, uv[1][0], CVBS_OUT_W/2) ||
        SDL_RenderClear(renderer) || SDL_RenderCopy(renderer, texture, &src, &dst)) return -1;
    SDL_RenderPresent(renderer);
    return 0;
}

void display_close(void) {
    if (texture) SDL_DestroyTexture(texture);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
}
