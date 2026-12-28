/* Direct Linux DRM/KMS dumb-buffer presentation for systems without Wayland/Vulkan WSI
 * (e.g. dArkOSen on R36S running with SDL_VIDEODRIVER=offscreen + llvmpipe).
 *
 * Activated only when KHDAYS_PRESENT=drm or KHDAYS_PRESENT=cpu is set in the environment.
 * Loads libdrm.so.2 dynamically via SDL_LoadObject so the binary keeps only libc/libm/libstdc++/libgcc_s
 * in DT_NEEDED and continues to run cleanly on Arch R (Wayland) as well. */
#include "drm_present.h"

#if defined(__linux__) && !defined(__ANDROID__)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

typedef struct {
    int (*set_master)(int fd);
    int (*drop_master)(int fd);
    int (*handle_event)(int fd, drmEventContextPtr evctx);
    drmModeResPtr (*get_resources)(int fd);
    void (*free_resources)(drmModeResPtr ptr);
    drmModeConnectorPtr (*get_connector)(int fd, uint32_t connector_id);
    void (*free_connector)(drmModeConnectorPtr ptr);
    drmModeEncoderPtr (*get_encoder)(int fd, uint32_t encoder_id);
    void (*free_encoder)(drmModeEncoderPtr ptr);
    drmModeCrtcPtr (*get_crtc)(int fd, uint32_t crtc_id);
    int (*set_crtc)(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y,
                    uint32_t *connectors, int count, drmModeModeInfoPtr mode);
    void (*free_crtc)(drmModeCrtcPtr ptr);
    int (*add_fb)(int fd, uint32_t width, uint32_t height, uint8_t depth, uint8_t bpp,
                  uint32_t pitch, uint32_t bo_handle, uint32_t *buf_id);
    int (*rm_fb)(int fd, uint32_t buffer_id);
    int (*page_flip)(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void *user_data);
} DrmApi;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t handle;
    uint32_t fb_id;
    uint8_t *map;
} DumbBuf;

static SDL_SharedObject *drm_so;
static DrmApi drm;
static int drm_fd = -1;
static uint32_t conn_id;
static uint32_t crtc_id;
static drmModeModeInfo mode;
static drmModeCrtcPtr saved_crtc;
static DumbBuf bufs[2];
static int front_buf;
static int crtc_set;
static int flip_pending;
static int use_page_flip = 1;
static int drm_ready;
static int enabled_cached = -1;
static Uint64 fps_start_ns;
static unsigned fps_frames;

static void page_flip_handler(int fd, unsigned int frame, unsigned int sec,
                              unsigned int usec, void *data)
{
    (void)fd;
    (void)frame;
    (void)sec;
    (void)usec;
    *(int *)data = 0;
}

static int load_drm_api(void)
{
    drm_so = SDL_LoadObject("libdrm.so.2");
    if (drm_so == NULL) {
        fprintf(stderr, "drm_present: cannot load libdrm.so.2: %s\n", SDL_GetError());
        return 0;
    }
#define LOAD(field, sym)                                                                           \
    do {                                                                                           \
        *(void **)&drm.field = (void *)SDL_LoadFunction(drm_so, sym);                              \
        if (drm.field == NULL) {                                                                   \
            fprintf(stderr, "drm_present: missing symbol %s\n", sym);                              \
            return 0;                                                                              \
        }                                                                                          \
    } while (0)
    LOAD(set_master, "drmSetMaster");
    LOAD(drop_master, "drmDropMaster");
    LOAD(handle_event, "drmHandleEvent");
    LOAD(get_resources, "drmModeGetResources");
    LOAD(free_resources, "drmModeFreeResources");
    LOAD(get_connector, "drmModeGetConnector");
    LOAD(free_connector, "drmModeFreeConnector");
    LOAD(get_encoder, "drmModeGetEncoder");
    LOAD(free_encoder, "drmModeFreeEncoder");
    LOAD(get_crtc, "drmModeGetCrtc");
    LOAD(set_crtc, "drmModeSetCrtc");
    LOAD(free_crtc, "drmModeFreeCrtc");
    LOAD(add_fb, "drmModeAddFB");
    LOAD(rm_fb, "drmModeRmFB");
    LOAD(page_flip, "drmModePageFlip");
#undef LOAD
    return 1;
}

static int create_dumb(DumbBuf *b, uint32_t w, uint32_t h)
{
    struct drm_mode_create_dumb creq;
    struct drm_mode_map_dumb mreq;
    struct drm_mode_destroy_dumb dreq;
    memset(&creq, 0, sizeof(creq));
    creq.width = w;
    creq.height = h;
    creq.bpp = 32;
    if (ioctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        fprintf(stderr, "drm_present: CREATE_DUMB failed: %s\n", strerror(errno));
        return 0;
    }
    b->width = w;
    b->height = h;
    b->pitch = creq.pitch;
    b->size = (uint32_t)creq.size;
    b->handle = creq.handle;
    if (drm.add_fb(drm_fd, w, h, 24, 32, b->pitch, b->handle, &b->fb_id) != 0) {
        fprintf(stderr, "drm_present: drmModeAddFB failed: %s\n", strerror(errno));
        goto fail_dumb;
    }
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = b->handle;
    if (ioctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
        fprintf(stderr, "drm_present: MAP_DUMB failed: %s\n", strerror(errno));
        goto fail_fb;
    }
    b->map = (uint8_t *)mmap(0, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, (off_t)mreq.offset);
    if (b->map == MAP_FAILED) {
        fprintf(stderr, "drm_present: mmap failed: %s\n", strerror(errno));
        b->map = NULL;
        goto fail_fb;
    }
    memset(b->map, 0, b->size);
    return 1;
fail_fb:
    drm.rm_fb(drm_fd, b->fb_id);
    b->fb_id = 0;
fail_dumb:
    memset(&dreq, 0, sizeof(dreq));
    dreq.handle = b->handle;
    ioctl(drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    b->handle = 0;
    return 0;
}

static void destroy_dumb(DumbBuf *b)
{
    struct drm_mode_destroy_dumb dreq;
    if (b->map != NULL) {
        munmap(b->map, b->size);
        b->map = NULL;
    }
    if (b->fb_id != 0) {
        drm.rm_fb(drm_fd, b->fb_id);
        b->fb_id = 0;
    }
    if (b->handle != 0) {
        memset(&dreq, 0, sizeof(dreq));
        dreq.handle = b->handle;
        ioctl(drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        b->handle = 0;
    }
}

int khdays_drm_present_enabled(void)
{
    if (enabled_cached < 0) {
        const char *v = SDL_getenv("KHDAYS_PRESENT");
        enabled_cached = v != NULL && (SDL_strcmp(v, "drm") == 0 || SDL_strcmp(v, "cpu") == 0);
    }
    return enabled_cached;
}

int khdays_drm_present_open(void)
{
    static const char *const cards[] = {"/dev/dri/card0", "/dev/dri/card1", "/dev/dri/card2", "/dev/dri/card3"};
    if (!khdays_drm_present_enabled()) {
        return 0;
    }
    if (drm_ready) {
        return 1;
    }
    if (!load_drm_api()) {
        khdays_drm_present_close();
        return 0;
    }
    for (int i = 0; i < 4; ++i) {
        int fd = open(cards[i], O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        drmModeResPtr res = drm.get_resources(fd);
        if (res == NULL) {
            close(fd);
            continue;
        }
        int found = 0;
        for (int c = 0; c < res->count_connectors; ++c) {
            drmModeConnectorPtr conn = drm.get_connector(fd, res->connectors[c]);
            if (conn == NULL) {
                continue;
            }
            if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
                drmModeEncoderPtr enc = conn->encoder_id ? drm.get_encoder(fd, conn->encoder_id) : NULL;
                uint32_t chosen_crtc = 0;
                if (enc != NULL && enc->crtc_id != 0) {
                    chosen_crtc = enc->crtc_id;
                } else {
                    for (int e = 0; e < conn->count_encoders && chosen_crtc == 0; ++e) {
                        drmModeEncoderPtr cand = drm.get_encoder(fd, conn->encoders[e]);
                        if (cand != NULL) {
                            for (int cr = 0; cr < res->count_crtcs; ++cr) {
                                if (cand->possible_crtcs & (1u << cr)) {
                                    chosen_crtc = res->crtcs[cr];
                                    break;
                                }
                            }
                            drm.free_encoder(cand);
                        }
                    }
                }
                if (enc != NULL) {
                    drm.free_encoder(enc);
                }
                if (chosen_crtc != 0) {
                    drmModeModeInfo *best = &conn->modes[0];
                    for (int m = 0; m < conn->count_modes; ++m) {
                        if (conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                            best = &conn->modes[m];
                            break;
                        }
                    }
                    drm_fd = fd;
                    conn_id = conn->connector_id;
                    crtc_id = chosen_crtc;
                    mode = *best;
                    found = 1;
                    fprintf(stderr, "drm_present: using %s conn=%u crtc=%u mode=%ux%u@%uHz\n",
                            cards[i], conn_id, crtc_id, mode.hdisplay, mode.vdisplay, mode.vrefresh);
                }
            }
            drm.free_connector(conn);
            if (found) {
                break;
            }
        }
        drm.free_resources(res);
        if (found) {
            break;
        }
        close(fd);
    }
    if (drm_fd < 0) {
        fprintf(stderr, "drm_present: no connected DRM display found\n");
        khdays_drm_present_close();
        return 0;
    }
    if (drm.set_master(drm_fd) != 0) {
        fprintf(stderr, "drm_present: drmSetMaster failed (%s); is another compositor holding DRM?\n",
                strerror(errno));
    }
    saved_crtc = drm.get_crtc(drm_fd, crtc_id);
    if (!create_dumb(&bufs[0], mode.hdisplay, mode.vdisplay) ||
        !create_dumb(&bufs[1], mode.hdisplay, mode.vdisplay)) {
        khdays_drm_present_close();
        return 0;
    }
    front_buf = 0;
    crtc_set = 0;
    flip_pending = 0;
    use_page_flip = 1;
    drm_ready = 1;
    fps_start_ns = SDL_GetTicksNS();
    fps_frames = 0;
    fprintf(stderr, "drm_present: ready (double-buffered dumb buffers %ux%u XRGB8888)\n",
            mode.hdisplay, mode.vdisplay);
    return 1;
}

static void wait_flip(void)
{
    while (flip_pending) {
        struct pollfd pfd;
        drmEventContext ev;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = drm_fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 100) <= 0) {
            break;
        }
        if (pfd.revents & POLLIN) {
            memset(&ev, 0, sizeof(ev));
            ev.version = 2;
            ev.page_flip_handler = page_flip_handler;
            drm.handle_event(drm_fd, &ev);
        }
    }
}

static void log_mem_brief(void)
{
    FILE *f = fopen("/proc/self/smaps_rollup", "r");
    if (f == NULL) {
        return;
    }
    char line[128];
    unsigned long rss_kb = 0, anon_kb = 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "Rss: %lu kB", &rss_kb) == 1) continue;
        if (sscanf(line, "Anonymous: %lu kB", &anon_kb) == 1) continue;
    }
    fclose(f);
    fprintf(stderr, "drm_present: mem rss=%.1fMB anon=%.1fMB\n",
            (double)rss_kb / 1024.0, (double)anon_kb / 1024.0);
    fflush(stderr);
}

static void blit_screens_to_dumb(const uint32_t *upper, const uint32_t *lower,
                                 int sw, int sh, int upper_only, DumbBuf *dst)
{
    const int src_h = upper_only ? sh : (sh * 2);
    const int dw = (int)dst->width, dh = (int)dst->height;
    const int pitch_px = (int)(dst->pitch / 4);
    uint32_t *out = (uint32_t *)dst->map;

    int rw = dw, rh = dh;
    if ((int64_t)sw * dh > (int64_t)src_h * dw) {
        rh = (int)((int64_t)src_h * dw / sw);
    } else {
        rw = (int)((int64_t)sw * dh / src_h);
    }
    if (rw < 1) rw = 1;
    if (rh < 1) rh = 1;
    const int ox = (dw - rw) / 2;
    const int oy = (dh - rh) / 2;

    static int prev_ox = -1, prev_oy = -1, prev_rw = -1, prev_rh = -1;
    if (ox != prev_ox || oy != prev_oy || rw != prev_rw || rh != prev_rh) {
        memset(bufs[0].map, 0, bufs[0].size);
        memset(bufs[1].map, 0, bufs[1].size);
        prev_ox = ox;
        prev_oy = oy;
        prev_rw = rw;
        prev_rh = rh;
    }

    for (int y = 0; y < rh; ++y) {
        const int sy = (int)((int64_t)y * src_h / rh);
        const uint32_t *srow = (sy < sh) ? (upper + (size_t)sy * (size_t)sw)
                                         : (lower + (size_t)(sy - sh) * (size_t)sw);
        uint32_t *drow = out + (size_t)(oy + y) * (size_t)pitch_px + (size_t)ox;
        for (int x = 0; x < rw; ++x) {
            const int sx = (int)((int64_t)x * sw / rw);
            drow[x] = srow[sx];
        }
    }
}

void khdays_drm_present_screens(const uint32_t *upper, const uint32_t *lower, int w, int h)
{
    static int upper_only = -1;
    if (!drm_ready || upper == NULL || lower == NULL) {
        return;
    }
    if (upper_only < 0) {
        const char *layout = SDL_getenv("KHDAYS_DRM_LAYOUT");
        /* Default to one screen (upper, 256x192 scaled to 640x480 4:3). Set KHDAYS_DRM_LAYOUT=both for two. */
        upper_only = (layout == NULL || SDL_strcmp(layout, "both") != 0);
    }
    if (!crtc_set) {
        blit_screens_to_dumb(upper, lower, w, h, upper_only, &bufs[front_buf]);
        if (drm.set_crtc(drm_fd, crtc_id, bufs[front_buf].fb_id, 0, 0, &conn_id, 1, &mode) != 0) {
            fprintf(stderr, "drm_present: drmModeSetCrtc failed: %s\n", strerror(errno));
            fflush(stderr);
            return;
        }
        crtc_set = 1;
        fprintf(stderr, "drm_present: first DS frame presented (%dx%d %s -> %ux%u)\n",
                w, upper_only ? h : h * 2, upper_only ? "upper" : "both",
                mode.hdisplay, mode.vdisplay);
        fflush(stderr);
    } else {
        const int back = front_buf ^ 1;
        if (use_page_flip) {
            wait_flip();
        }
        blit_screens_to_dumb(upper, lower, w, h, upper_only, &bufs[back]);
        if (use_page_flip) {
            int rc = drm.page_flip(drm_fd, crtc_id, bufs[back].fb_id, DRM_MODE_PAGE_FLIP_EVENT, &flip_pending);
            if (rc == 0) {
                flip_pending = 1;
                front_buf = back;
            } else {
                use_page_flip = 0;
                fprintf(stderr, "drm_present: page_flip unavailable (%s), falling back to set_crtc\n",
                        strerror(errno));
                fflush(stderr);
                drm.set_crtc(drm_fd, crtc_id, bufs[back].fb_id, 0, 0, &conn_id, 1, &mode);
                front_buf = back;
            }
        } else {
            drm.set_crtc(drm_fd, crtc_id, bufs[back].fb_id, 0, 0, &conn_id, 1, &mode);
            front_buf = back;
        }
    }

    ++fps_frames;
    const Uint64 now = SDL_GetTicksNS();
    const Uint64 elapsed = now - fps_start_ns;
    if (elapsed >= 5000000000ULL) {
        const double fps = (double)fps_frames * 1e9 / (double)elapsed;
        fprintf(stderr, "drm_present: %.1f fps (%u frames in %.2fs)\n",
                fps, fps_frames, (double)elapsed / 1e9);
        fflush(stderr);
        log_mem_brief();
        fps_start_ns = now;
        fps_frames = 0;
    }
}

void khdays_drm_present_close(void)
{
    if (drm_fd >= 0) {
        wait_flip();
        if (saved_crtc != NULL) {
            drm.set_crtc(drm_fd, saved_crtc->crtc_id, saved_crtc->buffer_id,
                         saved_crtc->x, saved_crtc->y, &conn_id, 1, &saved_crtc->mode);
            drm.free_crtc(saved_crtc);
            saved_crtc = NULL;
        }
        destroy_dumb(&bufs[0]);
        destroy_dumb(&bufs[1]);
        if (drm.drop_master != NULL) {
            drm.drop_master(drm_fd);
        }
        close(drm_fd);
        drm_fd = -1;
    }
    if (drm_so != NULL) {
        SDL_UnloadObject(drm_so);
        drm_so = NULL;
    }
    drm_ready = 0;
    crtc_set = 0;
    flip_pending = 0;
}

#endif
