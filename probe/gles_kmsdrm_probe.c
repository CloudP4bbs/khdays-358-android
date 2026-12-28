/* gles_kmsdrm_probe.c - valida EGL + OpenGL ES 3 sobre KMSDRM/GBM no R36S (dArkOSen/ArkOS).
 * Compilar no PC (cross aarch64, ver docs/progresso-build.md), copiar com o script
 * gles-probe.sh para /roms/ports/ do cartao e rodar pelo menu Ports (a ES sai e libera o DRM).
 * Escreve tudo em stdout/err (o script redireciona para /roms/ports/gles-probe.log). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static const char *err_str(GLenum e)
{
    switch (e) {
    case GL_NO_ERROR: return "NO_ERROR";
    case GL_INVALID_ENUM: return "INVALID_ENUM";
    case GL_INVALID_VALUE: return "INVALID_VALUE";
    case GL_INVALID_OPERATION: return "INVALID_OPERATION";
    case GL_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
    default: return "?";
    }
}

static int find_connector(int fd, uint32_t *conn_out, uint32_t *crtc_out, drmModeModeInfo *mode_out)
{
    drmModeRes *res = drmModeGetResources(fd);
    if (!res) {
        fprintf(stderr, "drm: drmModeGetResources falhou: %s\n", strerror(errno));
        return 0;
    }
    int ok = 0;
    fprintf(stderr, "drm: %d conectores, %d crtcs, %d encoders\n", res->count_connectors, res->count_crtcs, res->count_encoders);
    for (int i = 0; i < res->count_connectors && !ok; ++i) {
        drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
        if (!c) continue;
        fprintf(stderr, "drm: conector %u: status=%s modes=%d\n", c->connector_id,
                c->connection == DRM_MODE_CONNECTED ? "conectado" : "desconectado", c->count_modes);
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
            drmModeEncoder *enc = c->encoder_id ? drmModeGetEncoder(fd, c->encoder_id) : NULL;
            uint32_t crtc = enc ? enc->crtc_id : 0;
            if (enc) drmModeFreeEncoder(enc);
            if (!crtc && res->count_crtcs > 0) crtc = res->crtcs[0];
            *conn_out = c->connector_id;
            *crtc_out = crtc;
            *mode_out = c->modes[0]; /* modo preferido primeiro */
            ok = 1;
            fprintf(stderr, "drm: usando conector %u, crtc %u, modo %s %ux%u@%uHz\n", *conn_out, *crtc_out,
                    mode_out->name, mode_out->hdisplay, mode_out->vdisplay, mode_out->vrefresh);
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    return ok;
}

static const char *const vs_src =
    "#version 300 es\n"
    "layout(location=0) in vec2 pos;\n"
    "layout(location=1) in vec3 col;\n"
    "out vec3 vcol;\n"
    "void main(){ vcol = col; gl_Position = vec4(pos, 0.0, 1.0); }\n";
static const char *const fs_src =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec3 vcol; out vec4 o;\n"
    "uniform float u_t;\n"
    "void main(){ o = vec4(vcol * (0.5 + 0.5 * abs(sin(u_t))), 1.0); }\n";

static GLuint mk_shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof(log) - 1, &n, log);
        log[n < (GLsizei)sizeof(log) ? n : (GLsizei)sizeof(log) - 1] = 0;
        fprintf(stderr, "gles: shader (%s) falhou: %s\n", type == GL_VERTEX_SHADER ? "VS" : "FS", log);
        return 0;
    }
    return s;
}

int main(void)
{
    fprintf(stderr, "== gles_kmsdrm_probe\n");
    const char *cards[] = {"/dev/dri/card0", "/dev/dri/card1"};
    int fd = -1;
    for (int i = 0; i < 2 && fd < 0; ++i) {
        fd = open(cards[i], O_RDWR | O_CLOEXEC);
        if (fd >= 0) fprintf(stderr, "drm: aberto %s\n", cards[i]);
    }
    if (fd < 0) {
        fprintf(stderr, "drm: nao abriu /dev/dri/card0/1: %s\n", strerror(errno));
        return 1;
    }
    if (drmSetMaster(fd) != 0) {
        fprintf(stderr, "drm: drmSetMaster falhou (%s) - a ES ainda segura o DRM?\n", strerror(errno));
        return 2;
    }
    uint32_t conn_id = 0, crtc_id = 0;
    drmModeModeInfo mode;
    memset(&mode, 0, sizeof(mode));
    if (!find_connector(fd, &conn_id, &crtc_id, &mode)) {
        fprintf(stderr, "drm: nenhum conector conectado\n");
        return 3;
    }
    drmModeCrtc *saved = drmModeGetCrtc(fd, crtc_id);

    struct gbm_device *gbm = gbm_create_device(fd);
    if (!gbm) {
        fprintf(stderr, "gbm: gbm_create_device falhou: %s\n", strerror(errno));
        return 4;
    }
    fprintf(stderr, "gbm: backend '%s'\n", gbm_device_get_backend_name(gbm));
    struct gbm_surface *gs = gbm_surface_create(gbm, mode.hdisplay, mode.vdisplay, GBM_FORMAT_XRGB8888,
                                                GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!gs) {
        fprintf(stderr, "gbm: gbm_surface_create falhou: %s\n", strerror(errno));
        return 5;
    }

    /* EGL: tenta eglGetPlatformDisplay(GBM) e cai no eglGetDisplay classico */
    EGLDisplay dpy = EGL_NO_DISPLAY;
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get_platform) {
        dpy = get_platform(EGL_PLATFORM_GBM_KHR, gbm, NULL);
        fprintf(stderr, "egl: eglGetPlatformDisplayEXT(GBM) -> %p\n", (void *)dpy);
    }
    if (dpy == EGL_NO_DISPLAY) {
        dpy = eglGetDisplay((EGLNativeDisplayType)gbm);
        fprintf(stderr, "egl: eglGetDisplay(gbm) -> %p\n", (void *)dpy);
    }
    if (dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "egl: sem display: 0x%x\n", eglGetError());
        return 6;
    }
    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        fprintf(stderr, "egl: eglInitialize falhou: 0x%x\n", eglGetError());
        return 7;
    }
    fprintf(stderr, "egl: versao %d.%d\n", major, minor);
    fprintf(stderr, "egl: vendor   = %s\n", eglQueryString(dpy, EGL_VENDOR));
    fprintf(stderr, "egl: version  = %s\n", eglQueryString(dpy, EGL_VERSION));
    fprintf(stderr, "egl: client apis = %s\n", eglQueryString(dpy, EGL_CLIENT_APIS));
    {
        const char *e = eglQueryString(dpy, EGL_EXTENSIONS);
        fprintf(stderr, "egl: extensoes = %s\n", e ? e : "(nula)");
    }
    EGLint ncfg = 0;
    eglGetConfigs(dpy, NULL, 0, &ncfg);
    fprintf(stderr, "egl: %d configs\n", ncfg);

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        fprintf(stderr, "egl: eglBindAPI(ES) falhou: 0x%x\n", eglGetError());
        return 8;
    }
    EGLint cfg_attribs[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig cfg = NULL;
    EGLint n = 0;
    EGLint try_attrs[2][64];
    int tries = 0;
    /* tenta ES3, depois ES2 com renderable default */
    memcpy(try_attrs[tries], cfg_attribs, sizeof(cfg_attribs));
    tries++;
    EGLint cfg2[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    memcpy(try_attrs[tries], cfg2, sizeof(cfg2));
    tries++;
    int chosen = -1;
    for (int t = 0; t < tries && chosen < 0; ++t) {
        n = 0;
        EGLBoolean ok = eglChooseConfig(dpy, try_attrs[t], &cfg, 1, &n);
        fprintf(stderr, "egl: eglChooseConfig tentativa %d: ok=%d n=%d err=0x%x\n", t, ok, n, eglGetError());
        if (ok && n > 0) chosen = t;
    }
    if (chosen < 0) {
        fprintf(stderr, "egl: nenhuma config EGL\n");
        return 9;
    }
    EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)gs, NULL);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "egl: eglCreateWindowSurface falhou: 0x%x\n", eglGetError());
        return 10;
    }
    EGLint ctx_attribs[3] = {EGL_CONTEXT_CLIENT_VERSION, chosen == 0 ? 3 : 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "egl: eglCreateContext falhou: 0x%x\n", eglGetError());
        return 11;
    }
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "egl: eglMakeCurrent falhou: 0x%x\n", eglGetError());
        return 12;
    }
    fprintf(stderr, "gl: vendor   = %s\n", glGetString(GL_VENDOR));
    fprintf(stderr, "gl: renderer = %s\n", glGetString(GL_RENDERER));
    fprintf(stderr, "gl: version  = %s\n", glGetString(GL_VERSION));
    fprintf(stderr, "gl: slang    = %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));
    {
        GLint next = 0, num = 0;
        GLint maj = 0, min = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &maj);
        glGetIntegerv(GL_MINOR_VERSION, &min);
        fprintf(stderr, "gl: GL_MAJOR_VERSION=%d GL_MINOR_VERSION=%d\n", maj, min);
        glGetIntegerv(GL_NUM_EXTENSIONS, &num);
        fprintf(stderr, "gl: %d extensoes\n", num);
        char buf[8192];
        size_t used = 0;
        for (int i = 0; i < num; ++i) {
            const char *e = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
            if (!e) continue;
            int len = snprintf(buf + used, sizeof(buf) - used, "%s ", e);
            if (len > 0 && used + (size_t)len < sizeof(buf)) used += (size_t)len;
        }
        fprintf(stderr, "gl: extensoes: %s\n", buf);
    }

    /* Pipeline simples: shader + VBO + clear, 200 quadros, mede fps */
    GLuint vs = mk_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = mk_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) return 13;
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024];
        GLsizei ln = 0;
        glGetProgramInfoLog(prog, sizeof(log) - 1, &ln, log);
        fprintf(stderr, "gl: link falhou: %s\n", log);
        return 14;
    }
    glUseProgram(prog);
    GLint tloc = glGetUniformLocation(prog, "u_t");
    glUniform1f(tloc, 0.0f);
    float verts[] = {-0.8f, -0.8f, 1, 0, 0, 0.8f, -0.8f, 0, 1, 0, 0.0f, 0.8f, 0, 0, 1};
    GLuint vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);
    glViewport(0, 0, mode.hdisplay, mode.vdisplay);
    glClearColor(0.1f, 0.1f, 0.2f, 1.0f);

    struct gbm_bo *prev_bo = NULL;
    uint32_t prev_fb = 0;
    int displayed = 0;
    const int N = 200;
    double t0 = now_s();
    for (int i = 0; i < N; ++i) {
        glUniform1f(tloc, (float)i * 0.05f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        GLenum err = glGetError();
        if (err != GL_NO_ERROR) {
            fprintf(stderr, "gl: erro %s no quadro %d\n", err_str(err), i);
            break;
        }
        if (!eglSwapBuffers(dpy, surf)) {
            fprintf(stderr, "egl: eglSwapBuffers falhou no quadro %d: 0x%x\n", i, eglGetError());
            break;
        }
        /* apresenta 1 vez por segundo (e no ultimo) para medir o pipeline sem lock de flip */
        if (i == N - 1 || (i % 20) == 0) {
            struct gbm_bo *bo = gbm_surface_lock_front_buffer(gs);
            if (bo) {
                uint32_t fb = prev_fb;
                if (!displayed) {
                    uint32_t h = gbm_bo_get_handle(bo).u32;
                    uint32_t stride = gbm_bo_get_stride(bo);
                    uint32_t w = gbm_bo_get_width(bo), ht = gbm_bo_get_height(bo);
                    if (drmModeAddFB(fd, w, ht, 24, 32, stride, h, &fb) != 0) {
                        fprintf(stderr, "drm: drmModeAddFB falhou: %s\n", strerror(errno));
                    } else if (drmModeSetCrtc(fd, crtc_id, fb, 0, 0, &conn_id, 1, &mode) != 0) {
                        fprintf(stderr, "drm: drmModeSetCrtc falhou: %s\n", strerror(errno));
                    } else {
                        displayed = 1;
                        fprintf(stderr, "drm: primeiro quadro GLES na tela (%ux%u)\n", w, ht);
                    }
                } else if (prev_bo && fb) {
                    drmModePageFlip(fd, crtc_id, fb, 0, NULL);
                }
                if (prev_bo) gbm_surface_release_buffer(gs, prev_bo);
                prev_bo = bo;
            }
        }
    }
    double dt = now_s() - t0;
    fprintf(stderr, "gl: %d quadros em %.2f s = %.1f fps (%.2f ms/quadro)\n", N, dt, (double)N / dt, dt * 1000.0 / N);

    fprintf(stderr, "gles_kmsdrm_probe: OK (imagem na tela por 5 s)\n");
    fflush(stderr);
    sleep(5);

    /* limpeza: restore do CRTC anterior */
    if (saved) {
        drmModeSetCrtc(fd, saved->crtc_id, saved->buffer_id, saved->x, saved->y, &conn_id, 1, &saved->mode);
        drmModeFreeCrtc(saved);
    }
    drmDropMaster(fd);
    close(fd);
    return 0;
}
