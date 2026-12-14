// SPDX-License-Identifier: AGPL-3.0-or-later
/* Read the application's own SDL surface just before presentation. */
#include <SDL.h>
#include <assert.h>
#include <stdio.h>

void __real_SDL_RenderPresent(SDL_Renderer *renderer);

static int level(SDL_Renderer *renderer, int x) {
    SDL_Rect rect = {x, 360, 1, 1};
    Uint32 pixel = 0;
    assert(SDL_RenderReadPixels(renderer, &rect, SDL_PIXELFORMAT_ARGB8888, &pixel, 4) == 0);
    return (int)(pixel & 255);
}

void __wrap_SDL_RenderPresent(SDL_Renderer *renderer) {
    static int stage;
    int left = level(renderer, 240);
    int right = level(renderer, 720);
    int picture = left > 175 && right < 75;
    int clear = left < 8 && right < 8;
    if ((!stage && clear) || (stage == 1 && picture) || (stage == 2 && clear) ||
        (stage == 3 && picture)) {
        puts(picture ? "PICTURE" : "CLEAR");
        if (++stage == 4) {
            SDL_Event quit = { .type = SDL_QUIT };
            assert(SDL_PushEvent(&quit) == 1);
        }
    }
    __real_SDL_RenderPresent(renderer);
}
