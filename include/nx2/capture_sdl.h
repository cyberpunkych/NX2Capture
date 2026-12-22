/**
 * @file capture_sdl.h
 * @brief SDL2 renderer readback for an in-process screenshot.
 *
 * Prefer SDL_RenderReadPixels on the current target, before
 * SDL_RenderPresent. If that fails and the window has a software surface,
 * read that surface. Include SDL.h before this header.
 */
#ifndef NX2_CAPTURE_SDL_H
#define NX2_CAPTURE_SDL_H

#include "nx2/capture.h"

#ifndef SDL_MAJOR_VERSION
#error "Include SDL.h before nx2/capture_sdl.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Read the current renderer target into `dst` as RGBA8.
 * `dst_bytes` must be at least width * height * 4.
 * `window` may be NULL. Returns NX2_CAP_OK on success.
 */
nx2_cap_status nx2_cap_sdl_read(SDL_Renderer *renderer, SDL_Window *window, uint8_t *dst,
                                uint32_t dst_bytes, nx2_cap_frame *frame);

#ifdef __cplusplus
}
#endif

#endif /* NX2_CAPTURE_SDL_H */
