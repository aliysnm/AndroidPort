#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <SDL2/SDL.h>

void show_window(const void *pixelData, int widthPx, int heightPx, int sure_ms, const wchar_t *title)
{
    char narrow[128] = "Preview";
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    Uint32 start;
    if (!pixelData || widthPx <= 0 || heightPx <= 0)
        return;
    if (title)
        wcstombs(narrow, title, sizeof(narrow) - 1);
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return;
    win = SDL_CreateWindow(narrow, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, widthPx, heightPx, SDL_WINDOW_SHOWN);
    if (!win) {
        SDL_Quit();
        return;
    }
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, widthPx, heightPx) : NULL;
    if (tex) {
        SDL_UpdateTexture(tex, NULL, pixelData, widthPx * 4);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }
    start = SDL_GetTicks();
    for (;;) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE))
                goto done;
        }
        if (sure_ms > 0 && (int) (SDL_GetTicks() - start) >= sure_ms)
            break;
        SDL_Delay(16);
    }
done:
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
}
