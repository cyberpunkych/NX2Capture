#include <SDL.h>
#include "nx2/capture_sdl.h"

#include <string.h>

nx2_cap_status nx2_cap_sdl_read(SDL_Renderer *renderer, SDL_Window *window, uint8_t *dst,
                                uint32_t dst_bytes, nx2_cap_frame *frame)
{
    int w = 0, h = 0;
    uint32_t need;
    int y;

    if (!renderer || !dst || !frame)
        return NX2_CAP_BAD_ARG;
    if (SDL_GetRendererOutputSize(renderer, &w, &h) != 0 || w <= 0 || h <= 0)
        return NX2_CAP_DEVICE;

    need = (uint32_t)w * (uint32_t)h * 4u;
    if (dst_bytes < need)
        return NX2_CAP_BAD_ARG;

    if (SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_RGBA32, dst, w * 4) == 0) {
        memset(frame, 0, sizeof(*frame));
        frame->width = (uint32_t)w;
        frame->height = (uint32_t)h;
        frame->pitch = (uint32_t)w * 4u;
        frame->format = NX2_CAP_FMT_RGBA8;
        frame->pixels = dst;
        frame->pixels_bytes = need;
        return NX2_CAP_OK;
    }

    if (window) {
        SDL_Surface *surf = SDL_GetWindowSurface(window);
        SDL_Surface *conv;
        if (!surf)
            return NX2_CAP_UNAVAILABLE;
        conv = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_RGBA32, 0);
        if (!conv)
            return NX2_CAP_DEVICE;
        if (conv->w != w || conv->h != h) {
            SDL_FreeSurface(conv);
            return NX2_CAP_DEVICE;
        }
        for (y = 0; y < h; y++) {
            memcpy(dst + (size_t)y * (size_t)w * 4u,
                   (uint8_t *)conv->pixels + (size_t)y * (size_t)conv->pitch, (size_t)w * 4u);
        }
        SDL_FreeSurface(conv);
        memset(frame, 0, sizeof(*frame));
        frame->width = (uint32_t)w;
        frame->height = (uint32_t)h;
        frame->pitch = (uint32_t)w * 4u;
        frame->format = NX2_CAP_FMT_RGBA8;
        frame->pixels = dst;
        frame->pixels_bytes = need;
        return NX2_CAP_OK;
    }

    return NX2_CAP_UNAVAILABLE;
}
