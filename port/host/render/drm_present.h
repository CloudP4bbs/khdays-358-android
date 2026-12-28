#ifndef KHDAYS_DRM_PRESENT_H
#define KHDAYS_DRM_PRESENT_H

#include <SDL3/SDL.h>
#include <stdint.h>

#if defined(__linux__) && !defined(__ANDROID__)
/* Optional CPU presentation directly to Linux DRM/KMS dumb buffers (KHDAYS_PRESENT=drm).
 * Used on handhelds without Wayland / Vulkan WSI (e.g. dArkOSen on R36S with llvmpipe).
 * libdrm.so.2 is loaded dynamically via dlopen so no extra DT_NEEDED entry is added. */
int khdays_drm_present_enabled(void);
int khdays_drm_present_open(void);
void khdays_drm_present_screens(const uint32_t *upper, const uint32_t *lower, int w, int h);
void khdays_drm_present_close(void);
#else
static inline int khdays_drm_present_enabled(void) { return 0; }
static inline int khdays_drm_present_open(void) { return 0; }
static inline void khdays_drm_present_screens(const uint32_t *upper, const uint32_t *lower, int w, int h)
{
    (void)upper;
    (void)lower;
    (void)w;
    (void)h;
}
static inline void khdays_drm_present_close(void) {}
#endif

#endif
