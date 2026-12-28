/* gles_gpu.h -- helpers of the GLES 3.2 SDL_GPU backend (host/render/gles/gles_gpu.c), for the port's
 * Linux aarch64 GLES build (KHDAYS_GPU_GLES). Nothing here is for Windows or Android. */
#ifndef KHDAYS_GLES_GPU_H
#define KHDAYS_GLES_GPU_H

#include <SDL3/SDL.h>

/* The GL texture name behind an SDL_GPUTexture (the SDL_Texture the GLES2 renderer draws is made from it). */
unsigned int khdays_gles_texture_name(SDL_GPUTexture *texture);

/* 1 when the GLES backend is the one running (the device came from gles_gpu.c). */
int khdays_gles_active(void);

#endif
