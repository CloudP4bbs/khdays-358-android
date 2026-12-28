/* gles_gpu.c -- the SDL_GPU API the port uses, over OpenGL ES 3.2 on SDL's own GL context.
 *
 * Built only for the GLES backend (KHDAYS_GPU_GLES: Linux aarch64 handhelds whose GLES is the only GPU
 * path -- the Mali-G31 on the R36S under dArkOSen/ArkOS/AmberELEC): the SDL_*GPU* names the port calls are
 * defined here instead of in SDL3's Vulkan/D3D12/Metal backends. The renderer comes from SDL's own
 * "opengles2" SDL_Renderer on the same context (gpu_present.c), so the textures the compute passes write
 * are the ones SDL_RenderTexture draws (SDL_PROP_TEXTURE_CREATE_OPENGLES2_TEXTURE_NUMBER).
 *
 * Shaders: the port hands SDL_CreateGPUComputePipeline/SDL_CreateGPUShader the SPIR-V it already carries; the
 * GLSL ES 3.20 that spirv-cross made of that same SPIR-V is looked up by size and FNV-1a hash in
 * generated/gles_shaders.h (port/tools/build_shaders_gles.py).
 *
 * Commands run as they are recorded: the port records into one command buffer and submits once a frame, on
 * one thread, and SDL's calls are already ordered the way GL needs. Barriers are emitted at each pass's end.
 * Graphics pipelines (the native HD 3D and the animated pictures) are not made here: SDL_CreateGPUGraphicsPipeline
 * returns NULL, and the port falls back to its compute paths (raster3d.hlsl; onescreen.hlsl's shapes). */
#include <SDL3/SDL.h>
#include "gles_gpu.h"
#include "../generated/gles_shaders.h"

#include <GLES3/gl3.h>
#include <GLES3/gl31.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ GL entry points (SDL's loader) */
static struct {
#define P(fn) __typeof__(&fn) fn
    P(glGetString);
    P(glGetStringi);
    P(glGetIntegerv);
    P(glGetError);
    P(glGetShaderiv);
    P(glGetShaderInfoLog);
    P(glGetProgramiv);
    P(glGetProgramInfoLog);
    P(glGenTextures);
    P(glDeleteTextures);
    P(glBindTexture);
    P(glActiveTexture);
    P(glTexImage2D);
    P(glTexSubImage2D);
    P(glTexSubImage3D);
    P(glTexStorage2D);
    P(glTexStorage3D);
    P(glProgramBinary);
    P(glGetProgramBinary);
    P(glTexParameteri);
    P(glPixelStorei);
    P(glGenBuffers);
    P(glDeleteBuffers);
    P(glBindBuffer);
    P(glBufferData);
    P(glBufferSubData);
    P(glBindBufferBase);
    P(glBindBufferRange);
    P(glMapBufferRange);
    P(glUnmapBuffer);
    P(glCopyBufferSubData);
    P(glGenFramebuffers);
    P(glDeleteFramebuffers);
    P(glBindFramebuffer);
    P(glFramebufferTexture2D);
    P(glFramebufferTextureLayer);
    P(glCheckFramebufferStatus);
    P(glReadPixels);
    P(glReadBuffer);
    P(glDrawBuffers);
    P(glBlitFramebuffer);
    P(glClearColor);
    P(glClear);
    P(glClearBufferfv);
    P(glClearBufferuiv);
    P(glClearBufferiv);
    P(glEnable);
    P(glDisable);
    P(glScissor);
    P(glViewport);
    P(glGenSamplers);
    P(glDeleteSamplers);
    P(glBindSampler);
    P(glSamplerParameteri);
    P(glSamplerParameterf);
    P(glCreateShader);
    P(glShaderSource);
    P(glCompileShader);
    P(glDeleteShader);
    P(glCreateProgram);
    P(glAttachShader);
    P(glLinkProgram);
    P(glUseProgram);
    P(glDeleteProgram);
    P(glDispatchCompute);
    P(glDispatchComputeIndirect);
    P(glMemoryBarrier);
    P(glBindImageTexture);
    P(glGenVertexArrays);
    P(glBindVertexArray);
    P(glDeleteVertexArrays);
    P(glFenceSync);
    P(glClientWaitSync);
    P(glDeleteSync);
    P(glFinish);
    P(glFlush);
    P(glDrawArrays);
    P(glDrawArraysInstanced);
    P(glVertexAttribPointer);
    P(glVertexAttribIPointer);
    P(glEnableVertexAttribArray);
    P(glDisableVertexAttribArray);
    P(glVertexAttribDivisor);
    P(glBindAttribLocation);
    P(glBlendEquationSeparate);
    P(glBlendFuncSeparate);
    P(glColorMask);
    P(glStencilFuncSeparate);
    P(glStencilOpSeparate);
    P(glStencilMask);
    P(glDepthFunc);
    P(glDepthMask);
    P(glCullFace);
    P(glFrontFace);
    P(glPolygonOffset);
#undef P
    int loaded;
} gl;

#define LOAD(fn)                                                  \
    do {                                                          \
        gl.fn = (void *)SDL_GL_GetProcAddress(#fn);               \
        if (gl.fn == NULL) {                                      \
            fprintf(stderr, "gles: OpenGL ES has no %s\n", #fn);  \
            return 0;                                             \
        }                                                         \
    } while (0)

static int load_gl(void)
{
    LOAD(glGetString);
    LOAD(glGetStringi);
    LOAD(glGetIntegerv);
    LOAD(glGetError);
    LOAD(glGetShaderiv);
    LOAD(glGetShaderInfoLog);
    LOAD(glGetProgramiv);
    LOAD(glGetProgramInfoLog);
    LOAD(glGenTextures);
    LOAD(glDeleteTextures);
    LOAD(glBindTexture);
    LOAD(glActiveTexture);
    LOAD(glTexImage2D);
    LOAD(glTexSubImage2D);
    LOAD(glTexSubImage3D);
    LOAD(glTexStorage2D);
    LOAD(glTexStorage3D);
    LOAD(glProgramBinary);
    LOAD(glGetProgramBinary);
    LOAD(glTexParameteri);
    LOAD(glPixelStorei);
    LOAD(glGenBuffers);
    LOAD(glDeleteBuffers);
    LOAD(glBindBuffer);
    LOAD(glBufferData);
    LOAD(glBufferSubData);
    LOAD(glBindBufferBase);
    LOAD(glBindBufferRange);
    LOAD(glMapBufferRange);
    LOAD(glUnmapBuffer);
    LOAD(glCopyBufferSubData);
    LOAD(glGenFramebuffers);
    LOAD(glDeleteFramebuffers);
    LOAD(glBindFramebuffer);
    LOAD(glFramebufferTexture2D);
    LOAD(glFramebufferTextureLayer);
    LOAD(glCheckFramebufferStatus);
    LOAD(glReadPixels);
    LOAD(glReadBuffer);
    LOAD(glDrawBuffers);
    LOAD(glBlitFramebuffer);
    LOAD(glClearColor);
    LOAD(glClear);
    LOAD(glClearBufferfv);
    LOAD(glClearBufferuiv);
    LOAD(glClearBufferiv);
    LOAD(glEnable);
    LOAD(glDisable);
    LOAD(glScissor);
    LOAD(glViewport);
    LOAD(glGenSamplers);
    LOAD(glDeleteSamplers);
    LOAD(glBindSampler);
    LOAD(glSamplerParameteri);
    LOAD(glSamplerParameterf);
    LOAD(glCreateShader);
    LOAD(glShaderSource);
    LOAD(glCompileShader);
    LOAD(glDeleteShader);
    LOAD(glCreateProgram);
    LOAD(glAttachShader);
    LOAD(glLinkProgram);
    LOAD(glUseProgram);
    LOAD(glDeleteProgram);
    LOAD(glDispatchCompute);
    LOAD(glDispatchComputeIndirect);
    LOAD(glMemoryBarrier);
    LOAD(glBindImageTexture);
    LOAD(glGenVertexArrays);
    LOAD(glBindVertexArray);
    LOAD(glDeleteVertexArrays);
    LOAD(glFenceSync);
    LOAD(glClientWaitSync);
    LOAD(glDeleteSync);
    LOAD(glFinish);
    LOAD(glFlush);
    LOAD(glDrawArrays);
    LOAD(glDrawArraysInstanced);
    LOAD(glVertexAttribPointer);
    LOAD(glVertexAttribIPointer);
    LOAD(glEnableVertexAttribArray);
    LOAD(glDisableVertexAttribArray);
    LOAD(glVertexAttribDivisor);
    LOAD(glBindAttribLocation);
    LOAD(glBlendEquationSeparate);
    LOAD(glBlendFuncSeparate);
    LOAD(glColorMask);
    LOAD(glStencilFuncSeparate);
    LOAD(glStencilOpSeparate);
    LOAD(glStencilMask);
    LOAD(glDepthFunc);
    LOAD(glDepthMask);
    LOAD(glCullFace);
    LOAD(glFrontFace);
    LOAD(glPolygonOffset);
    gl.loaded = 1;
    return 1;
}
#undef LOAD

/* ------------------------------------------------------------------ the resources */
#define MAX_UNIFORMS 4
#define MAX_UNIFORM_BYTES 4096
#define MAX_IMAGES 16
#define MAX_STORAGE_BUFFERS 16

struct SDL_GPUTexture {
    GLuint tex;
    SDL_GPUTextureFormat format;
    GLenum internal, gformat, gtype;
    int w, h, layers, levels;
    int is_depth;
    int is_int;
};

struct SDL_GPUBuffer {
    GLuint buf;
    Uint32 size;
};

struct SDL_GPUTransferBuffer {
    Uint8 *ptr;
    Uint32 size;
};

struct SDL_GPUSampler {
    GLuint sampler;
};

struct SDL_GPUShader {
    GLuint shader;
    int stage; /* GL_VERTEX_SHADER / GL_FRAGMENT_SHADER */
};

struct SDL_GPUComputePipeline {
    GLuint prog;
    int img_access[MAX_IMAGES]; /* GL_READ_ONLY / GL_WRITE_ONLY / GL_READ_WRITE, by binding */
    int n_uniforms;
    int n_rw_textures;
    int ubound[MAX_UNIFORMS];
};

struct SDL_GPUGraphicsPipeline {
    int unused;
};

struct SDL_GPUFence {
    GLsync sync;
    int released;
};

struct SDL_GPUCommandBuffer {
    int active;
    SDL_GPUComputePipeline *pipeline;
    struct {
        Uint8 data[MAX_UNIFORM_BYTES];
        Uint32 size;
        int valid;
    } uniform[2][MAX_UNIFORMS]; /* 0 compute/vertex, 1 fragment */
    SDL_GPUTexture *img_tex[MAX_IMAGES]; /* the images bound to the current compute pass, by binding */
    Uint32 img_level[MAX_IMAGES];
    SDL_GPUBuffer *rw_buf[MAX_STORAGE_BUFFERS]; /* the pass's read-write storage buffers, by slot */
    Uint32 n_rw_buf;
    int saved_program;
    int saved_texunit;
    int saved_fbo;
    int saved_vao;
};

struct SDL_GPUCopyPass {
    SDL_GPUCommandBuffer *cmd;
};

struct SDL_GPUComputePass {
    SDL_GPUCommandBuffer *cmd;
};

struct SDL_GPURenderPass {
    SDL_GPUCommandBuffer *cmd;
};

struct SDL_GPUDevice {
    int active;
    int inited;
    SDL_PropertiesID props;
    SDL_Window *window;
    SDL_GLContext ctx;
    GLuint ubo[2][MAX_UNIFORMS]; /* [0 compute/vertex, 1 fragment][uniform slot] */
    GLuint fbo_r, fbo_d;
    char renderer[64];
};

static SDL_GPUDevice *current_device;

/* Frame statistics (logged every 60 submits): what the shim's calls cost on the CPU. */
static struct {
    Uint64 frames, dispatches, copies;
    Uint64 dispatch_ns, barrier_ns, copy_ns, submit_ns;
    Uint64 t_frame0;
    int debug;
} st = {0, 0, 0, 0, 0, 0, 0, 0, -1};

static void gl_chk(const char *where)
{
    if (st.debug) {
        const GLenum e = gl.glGetError();
        if (e != GL_NO_ERROR) {
            static int said;
            if (said++ < 24) {
                fprintf(stderr, "gles: GL error 0x%x at %s\n", (unsigned)e, where);
            }
        }
    }
}

static Uint64 ns_now(void)
{
    return (Uint64)SDL_GetPerformanceCounter() * 1000000000ULL / (Uint64)SDL_GetPerformanceFrequency();
}

static void stats_frame_done(void)
{
    st.frames++;
    if (st.frames % 60 == 0) {
        fprintf(stderr,
                "gles: 60 frames: %.1f dispatches/frame, %.1f copies/frame; per frame: dispatch+barrier %.2f ms, copy "
                "%.2f ms, submit %.2f ms\n",
                (double)st.dispatches / 60.0, (double)st.copies / 60.0, (double)st.dispatch_ns / 60.0e6,
                (double)st.copy_ns / 60.0e6, (double)st.submit_ns / 60.0e6);
        st.dispatches = st.copies = 0;
        st.dispatch_ns = st.barrier_ns = st.copy_ns = st.submit_ns = 0;
    }
}

/* ------------------------------------------------------------------ helpers */
static int format_gl(SDL_GPUTextureFormat f, GLenum *internal, GLenum *gformat, GLenum *gtype, int *is_depth,
                     int *is_int)
{
    *is_depth = 0;
    *is_int = 0;
    switch (f) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
        *internal = GL_RGBA8;
        *gformat = GL_RGBA;
        *gtype = GL_UNSIGNED_BYTE;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_R8_UNORM:
        *internal = GL_R8;
        *gformat = GL_RED;
        *gtype = GL_UNSIGNED_BYTE;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_R8G8_UNORM:
        *internal = GL_RG8;
        *gformat = GL_RG;
        *gtype = GL_UNSIGNED_BYTE;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_R32_FLOAT:
        *internal = GL_R32F;
        *gformat = GL_RED;
        *gtype = GL_FLOAT;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_R32_UINT:
        *internal = GL_R32UI;
        *gformat = GL_RED_INTEGER;
        *gtype = GL_UNSIGNED_INT;
        *is_int = 1;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
        *internal = GL_RGBA16F;
        *gformat = GL_RGBA;
        *gtype = GL_HALF_FLOAT;
        return 1;
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
        *internal = GL_DEPTH24_STENCIL8;
        *gformat = GL_DEPTH_STENCIL;
        *gtype = GL_UNSIGNED_INT_24_8;
        *is_depth = 1;
        return 1;
    default:
        return 0;
    }
}

static Uint64 fnv1a64(const void *data, size_t n)
{
    const unsigned char *b = (const unsigned char *)data;
    Uint64 h = 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

static const char *glsl_for(const Uint8 *code, size_t size)
{
    const Uint64 h = fnv1a64(code, size);
    for (size_t i = 0; i < KHDAYS_GLES_SHADER_COUNT; ++i) {
        if (khdays_gles_shaders[i].size == (unsigned)size && khdays_gles_shaders[i].hash == h) {
            return khdays_gles_shaders[i].glsl;
        }
    }
    fprintf(stderr, "gles: shader not in the GLSL table (spirv %u B, hash %016llx)\n", (unsigned)size,
            (unsigned long long)h);
    return NULL;
}

#include <time.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
/* Memory and time of each compile, for the logs (the Mali's compiler is what a 1 GB handheld runs out of). */
static long mem_avail_mb(void)
{
    FILE *f = fopen("/proc/meminfo", "r");
    char line[256];
    long kb = -1;
    if (f == NULL) {
        return -1;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, "MemAvailable:", 13) == 0) {
            kb = atol(line + 13);
            break;
        }
    }
    fclose(f);
    return kb / 1024;
}

static long self_mb(const char *key)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    size_t n = strlen(key);
    if (f == NULL) {
        return -1;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, key, n) == 0) {
            kb = atol(line + n);
            break;
        }
    }
    fclose(f);
    return kb / 1024;
}

static long ms_since(const struct timespec *t0)
{
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (long)((t1.tv_sec - t0->tv_sec) * 1000L + (t1.tv_nsec - t0->tv_nsec) / 1000000L);
}

/* The compiled programs kept on the card between starts (GL_OES_get_program_binary / ES 3.0 glGetProgramBinary):
 * the Mali's GLES compiler takes 5-6 s and up to 790 MB for the big shaders; loaded from the cache they cost
 * milliseconds. The file is named by the SPIR-V's size and hash and carries the driver's GL_VERSION hash, so a
 * driver change makes it miss (and the shader compile again). */
static int cache_state = -1;
static char cache_dir[256];
static GLenum cache_format;
static Uint32 cache_version_hash;

static void cache_init(void)
{
    GLint n = 0;
    if (cache_state >= 0) {
        return;
    }
    cache_state = 0;
    const char *dir = SDL_getenv("KHDAYS_GLES_CACHE");
    SDL_strlcpy(cache_dir, dir != NULL && dir[0] != '\0' ? dir : "saves/gles-cache", sizeof(cache_dir));
    SDL_CreateDirectory(cache_dir);
    {
        const char *ver = (const char *)gl.glGetString(GL_VERSION);
        cache_version_hash = (Uint32)fnv1a64(ver != NULL ? ver : "", ver != NULL ? strlen(ver) : 0);
    }
    gl.glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &n);
    if (n > 0) {
        GLint f = 0;
        gl.glGetIntegerv(GL_PROGRAM_BINARY_FORMATS, &f);
        cache_format = (GLenum)f;
        cache_state = cache_format != 0;
    }
    fprintf(stderr, "gles: program binary cache %s (%s, format 0x%x, %d formats)\n", cache_state ? "on" : "off",
            cache_dir, (unsigned)cache_format, (int)n);
}

static void cache_path(char *path, size_t size, const Uint8 *code, size_t code_size)
{
    SDL_snprintf(path, size, "%s/%u-%016llx.bin", cache_dir, (unsigned)code_size,
                 (unsigned long long)fnv1a64(code, code_size));
}

/* Loads the program binary for this SPIR-V into a new GL program: 1 when it was there and linked. */
static int cache_load(GLuint *prog_out, const Uint8 *code, size_t code_size)
{
    char path[512];
    Uint32 head[4];
    Uint8 *data = NULL;
    GLuint prog = 0;
    int ok = 0;
    SDL_IOStream *io;
    if (!cache_state) {
        return 0;
    }
    cache_path(path, sizeof(path), code, code_size);
    io = SDL_IOFromFile(path, "rb");
    if (io == NULL) {
        return 0;
    }
    if (SDL_ReadIO(io, head, sizeof(head)) == sizeof(head) && head[0] == 0x4250474bu /* "KGPB" */ &&
        head[1] == cache_version_hash && head[2] == (Uint32)cache_format && head[3] > 0 && head[3] < 64u * 1024u * 1024u) {
        data = (Uint8 *)SDL_malloc(head[3]);
        if (data != NULL && SDL_ReadIO(io, data, head[3]) == head[3]) {
            prog = gl.glCreateProgram();
            gl.glProgramBinary(prog, (GLenum)head[2], data, (GLsizei)head[3]);
            if (gl.glGetError() == GL_NO_ERROR) {
                GLint linked = 0;
                gl.glGetProgramiv(prog, GL_LINK_STATUS, &linked);
                if (linked) {
                    *prog_out = prog;
                    ok = 1;
                }
            }
            if (!ok) {
                gl.glDeleteProgram(prog);
            }
        }
        SDL_free(data);
    }
    SDL_CloseIO(io);
    return ok;
}

static void cache_save(GLuint prog, const Uint8 *code, size_t code_size)
{
    char path[512];
    Uint32 head[4];
    GLint len = 0;
    if (!cache_state) {
        return;
    }
    gl.glGetProgramiv(prog, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0 || len > 64 * 1024 * 1024) {
        return;
    }
    {
        Uint8 *buf = (Uint8 *)SDL_malloc((size_t)len);
        GLsizei got = 0;
        GLenum fmt = 0;
        if (buf == NULL) {
            return;
        }
        gl.glGetProgramBinary(prog, (GLsizei)len, &got, &fmt, buf);
        if (gl.glGetError() == GL_NO_ERROR && got > 0 && fmt == cache_format) {
            SDL_IOStream *io;
            cache_path(path, sizeof(path), code, code_size);
            head[0] = 0x4250474bu;
            head[1] = cache_version_hash;
            head[2] = (Uint32)fmt;
            head[3] = (Uint32)got;
            io = SDL_IOFromFile(path, "wb");
            if (io != NULL) {
                SDL_WriteIO(io, head, sizeof(head));
                SDL_WriteIO(io, buf, (size_t)got);
                SDL_CloseIO(io);
                fprintf(stderr, "gles: program binary saved: %s (%d B)\n", path, (int)got);
            }
        }
        SDL_free(buf);
    }
}

static GLuint compile_gl(GLenum type, const char *src, const char *name)
{
    struct timespec t0;
    long avail0 = mem_avail_mb();
    clock_gettime(CLOCK_MONOTONIC, &t0);
    GLuint s = gl.glCreateShader(type);
    gl.glShaderSource(s, 1, &src, NULL);
    gl.glCompileShader(s);
    GLint ok = 0;
    gl.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    fprintf(stderr, "gles: compile %s (%u B): %ld -> %ld MB free, rss %ld MB, peak %ld MB, %ld ms%s\n", name,
            (unsigned)strlen(src), avail0, mem_avail_mb(), self_mb("VmRSS:"), self_mb("VmHWM:"), ms_since(&t0),
            ok ? "" : " (REFUSED)");
    if (!ok) {
        static char log[4096];
        GLsizei n = 0;
        gl.glGetShaderInfoLog(s, sizeof(log) - 1, &n, log);
        log[n > 0 && n < (GLsizei)sizeof(log) ? n : (GLsizei)sizeof(log) - 1] = 0;
        fprintf(stderr, "gles: %s: the GLES compiler refused the shader: %s\n", name, log);
        gl.glDeleteShader(s);
    }
#if defined(__GLIBC__)
    /* the Mali's compiler takes a few hundred MB for a big shader and glibc keeps the freed heap: give it back
     * to the system before the next one (the R36S has 1 GB). */
    malloc_trim(0);
#endif
    if (!ok) {
        return 0;
    }
    return s;
}

static GLuint link_gl(GLuint vs, GLuint fs, GLuint cs, const char *name)
{
    GLuint p = gl.glCreateProgram();
    if (vs) {
        gl.glAttachShader(p, vs);
    }
    if (fs) {
        gl.glAttachShader(p, fs);
    }
    if (cs) {
        gl.glAttachShader(p, cs);
    }
    gl.glLinkProgram(p);
    GLint ok = 0;
    gl.glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        static char log[4096];
        GLsizei n = 0;
        gl.glGetProgramInfoLog(p, sizeof(log) - 1, &n, log);
        log[n > 0 && n < (GLsizei)sizeof(log) ? n : (GLsizei)sizeof(log) - 1] = 0;
        fprintf(stderr, "gles: %s: link failed: %s\n", name, log);
        gl.glDeleteProgram(p);
#if defined(__GLIBC__)
        malloc_trim(0);
#endif
        return 0;
    }
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
    return p;
}

/* What each image binding of the shader is declared as (readonly / writeonly / read-write) and its format
 * qualifier, read from the GLSL text spirv-cross wrote (layout(binding = N, <format>) uniform [readonly|writeonly]
 * ... image2D ...). */
static void scan_image_bindings(const char *glsl, SDL_GPUComputePipeline *p)
{
    const char *at = glsl;
    for (int i = 0; i < MAX_IMAGES; ++i) {
        p->img_access[i] = GL_READ_WRITE;
    }
    while ((at = strstr(at, "layout(binding = ")) != NULL) {
        const char *line_end = strchr(at, '\n');
        if (line_end == NULL) {
            break;
        }
        int binding = atoi(at + strlen("layout(binding = "));
        if (strstr(at, "image2D") != NULL && line_end > strstr(at, "image2D")) {
            if (binding >= 0 && binding < MAX_IMAGES) {
                const char *up_to = strstr(at, "image2D");
                if (strstr(at, "readonly") != NULL && strstr(at, "readonly") < up_to) {
                    p->img_access[binding] = GL_READ_ONLY;
                } else if (strstr(at, "writeonly") != NULL && strstr(at, "writeonly") < up_to) {
                    p->img_access[binding] = GL_WRITE_ONLY;
                } else {
                    p->img_access[binding] = GL_READ_WRITE;
                }
            }
        }
        at = line_end + 1;
    }
}

/* The GL context is SDL's GLES2 renderer's: the renderer created it on the main thread, the picture is drawn
 * on the host thread -- each command buffer makes it current on the thread that records it. */
static int ensure_active(SDL_GPUDevice *dev)
{
    if (dev == NULL || !dev->active) {
        return 0;
    }
    if (!dev->inited) {
        const char *r = NULL;
        if (dev->ctx == NULL) {
            dev->ctx = SDL_GL_GetCurrentContext();
        }
        if (dev->ctx == NULL) {
            return 0;
        }
        if (!gl.loaded && !load_gl()) {
            return 0;
        }
        gl.glGenBuffers(2 * MAX_UNIFORMS, &dev->ubo[0][0]);
        for (int i = 0; i < 2 * MAX_UNIFORMS; ++i) {
            gl.glBindBuffer(GL_UNIFORM_BUFFER, dev->ubo[0][0] + (GLuint)i);
            gl.glBufferData(GL_UNIFORM_BUFFER, MAX_UNIFORM_BYTES, NULL, GL_DYNAMIC_DRAW);
        }
        gl.glGenFramebuffers(1, &dev->fbo_r);
        gl.glGenFramebuffers(1, &dev->fbo_d);
        {
            const char *selftest = SDL_getenv("KHDAYS_GLES_SELFTEST");
            if (selftest != NULL) {
                GLuint t1 = 0, t2 = 0, t3 = 0;
                GLint v = 0;
                while (gl.glGetError() != GL_NO_ERROR) {
                }
                gl.glGetIntegerv(GL_MAX_IMAGE_UNITS, &v);
                fprintf(stderr, "selftest: MAX_IMAGE_UNITS=%d\n", v);
                gl.glGenTextures(1, &t1);
                gl.glBindTexture(GL_TEXTURE_2D, t1);
                gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
                fprintf(stderr, "selftest: texImage2D RGBA8 err=0x%x\n", gl.glGetError());
                gl.glBindImageTexture(0, t1, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
                fprintf(stderr, "selftest: bindImage(mutable RGBA8, WO) err=0x%x\n", gl.glGetError());
                gl.glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
                fprintf(stderr, "selftest: bindImage(0) err=0x%x\n", gl.glGetError());
                gl.glGenTextures(1, &t2);
                gl.glBindTexture(GL_TEXTURE_2D, t2);
                gl.glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64);
                fprintf(stderr, "selftest: texStorage2D RGBA8 err=0x%x\n", gl.glGetError());
                gl.glBindImageTexture(0, t2, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
                fprintf(stderr, "selftest: bindImage(immutable RGBA8, WO) err=0x%x\n", gl.glGetError());
                gl.glGenTextures(1, &t3);
                gl.glBindTexture(GL_TEXTURE_2D, t3);
                gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 64, 64, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, NULL);
                fprintf(stderr, "selftest: texImage2D R32UI err=0x%x\n", gl.glGetError());
                gl.glBindImageTexture(0, t3, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
                fprintf(stderr, "selftest: bindImage(mutable R32UI, RO) err=0x%x\n", gl.glGetError());
                {
                    GLuint t4 = 0;
                    gl.glGenTextures(1, &t4);
                    gl.glBindTexture(GL_TEXTURE_2D, t4);
                    gl.glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 64, 64);
                    fprintf(stderr, "selftest: texStorage2D R32UI err=0x%x\n", gl.glGetError());
                    gl.glBindImageTexture(0, t4, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
                    fprintf(stderr, "selftest: bindImage(immutable R32UI, RO) err=0x%x\n", gl.glGetError());
                }
                gl.glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
                while (gl.glGetError() != GL_NO_ERROR) {
                }
            }
        }
        dev->inited = 1;
        r = (const char *)gl.glGetString(GL_RENDERER);
        SDL_snprintf(dev->renderer, sizeof(dev->renderer), "%s", r != NULL ? r : "Mali");
        fprintf(stderr, "gles: %s, %s\n", dev->renderer, (const char *)gl.glGetString(GL_VERSION));
    }
    if (dev->window != NULL && dev->ctx != NULL) {
        SDL_GL_MakeCurrent(dev->window, dev->ctx);
    }
    return 1;
}

static void barrier_all(void)
{
    gl.glMemoryBarrier(GL_ALL_BARRIER_BITS);
}

/* A region of src (level, layer) copied to dst's region at (dx, dy), w x h, optionally scaled by out_w/out_h.
 * Same format only (the port's uses: screens to screens, pictures to pictures); the FBO pair is the device's. */
static int blit_regions(SDL_GPUDevice *dev, SDL_GPUTexture *src, GLint sx, GLint sy, SDL_GPUTexture *dst, GLint dx,
                        GLint dy, GLsizei w, GLsizei h, GLsizei out_w, GLsizei out_h, GLenum filter, int flip_y,
                        int clear)
{
    if (src == NULL || dst == NULL || src->is_depth || dst->is_depth) {
        return 0;
    }
    if (src->internal != dst->internal) {
        fprintf(stderr, "gles: blit between different formats (0x%x to 0x%x) is not supported\n", src->internal,
                dst->internal);
        return 0;
    }
    gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, dev->fbo_r);
    gl.glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src->tex, 0);
    gl.glReadBuffer(GL_COLOR_ATTACHMENT0);
    gl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dev->fbo_d);
    gl.glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst->tex, 0);
    if (clear) {
        gl.glEnable(GL_SCISSOR_TEST);
        gl.glScissor(dx, dy, w, h);
        if (dst->is_int) {
            GLuint zero[4] = {0, 0, 0, 0};
            gl.glClearBufferuiv(GL_COLOR, 0, zero);
        } else {
            GLfloat zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            gl.glClearBufferfv(GL_COLOR, 0, zero);
        }
        gl.glDisable(GL_SCISSOR_TEST);
    }
    const GLint sy0 = flip_y ? sy + h : sy;
    const GLint sy1 = flip_y ? sy : sy + h;
    gl.glBlitFramebuffer(sx, sy0, sx + w, sy1, dx, dy, dx + out_w, dy + out_h, GL_COLOR_BUFFER_BIT, filter);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    barrier_all();
    return 1;
}

/* ------------------------------------------------------------------ device */
int khdays_gles_active(void)
{
    return current_device != NULL && current_device->active;
}

unsigned int khdays_gles_texture_name(SDL_GPUTexture *texture)
{
    return texture != NULL ? (unsigned int)texture->tex : 0u;
}

SDL_GPUDevice *SDL_CreateGPUDeviceWithProperties(SDL_PropertiesID props)
{
    SDL_GPUDevice *d = (SDL_GPUDevice *)SDL_calloc(1, sizeof(*d));
    if (d == NULL) {
        return NULL;
    }
    d->active = 1;
    d->props = SDL_CreateProperties();
    current_device = d;
    return d;
}

SDL_GPUDevice *SDL_CreateGPUDevice(SDL_GPUShaderFormat formats, bool debug, const char *name)
{
    (void)formats;
    (void)debug;
    (void)name;
    return SDL_CreateGPUDeviceWithProperties(0);
}

void SDL_DestroyGPUDevice(SDL_GPUDevice *device)
{
    if (device == NULL) {
        return;
    }
    if (device->props != 0) {
        SDL_DestroyProperties(device->props);
    }
    if (current_device == device) {
        current_device = NULL;
    }
    SDL_free(device);
}

SDL_GPUShaderFormat SDL_GetGPUShaderFormats(SDL_GPUDevice *device)
{
    (void)device;
    return SDL_GPU_SHADERFORMAT_SPIRV;
}

const char *SDL_GetGPUDeviceDriver(SDL_GPUDevice *device)
{
    (void)device;
    return "opengles";
}

SDL_PropertiesID SDL_GetGPUDeviceProperties(SDL_GPUDevice *device)
{
    if (device == NULL) {
        return 0;
    }
    if (!device->inited) {
        ensure_active(device);
    }
    if (device->props == 0) {
        device->props = SDL_CreateProperties();
    }
    SDL_SetStringProperty(device->props, SDL_PROP_GPU_DEVICE_NAME_STRING, device->renderer[0] ? device->renderer : "GLES");
    SDL_SetStringProperty(device->props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "OpenGL ES");
    SDL_SetStringProperty(device->props, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, "3.2");
    return device->props;
}

bool SDL_ClaimWindowForGPUDevice(SDL_GPUDevice *device, SDL_Window *window)
{
    if (device == NULL || window == NULL) {
        return SDL_InvalidParamError("device");
    }
    device->window = window;
    return true;
}

void SDL_ReleaseWindowFromGPUDevice(SDL_GPUDevice *device, SDL_Window *window)
{
    (void)window;
    if (device != NULL) {
        device->window = NULL;
    }
}

bool SDL_SetGPUSwapchainParameters(SDL_GPUDevice *device, SDL_Window *window, SDL_GPUSwapchainComposition composition,
                                   SDL_GPUPresentMode present_mode)
{
    (void)device;
    (void)window;
    (void)composition;
    (void)present_mode;
    return true;
}

SDL_GPUTextureFormat SDL_GetGPUSwapchainTextureFormat(SDL_GPUDevice *device, SDL_Window *window)
{
    (void)device;
    (void)window;
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

bool SDL_SetGPUAllowedFramesInFlight(SDL_GPUDevice *device, Uint32 allowed_frames_in_flight)
{
    (void)device;
    (void)allowed_frames_in_flight;
    return true;
}

bool SDL_WaitForGPUIdle(SDL_GPUDevice *device)
{
    if (ensure_active(device)) {
        gl.glFinish();
    }
    return true;
}

/* ------------------------------------------------------------------ textures */
SDL_GPUTexture *SDL_CreateGPUTexture(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info)
{
    GLenum internal, gformat, gtype;
    int is_depth, is_int;
    if (device == NULL || info == NULL || !ensure_active(device)) {
        SDL_SetError("gles: no device");
        return NULL;
    }
    if (!format_gl(info->format, &internal, &gformat, &gtype, &is_depth, &is_int)) {
        SDL_SetError("gles: texture format %d is not mapped", (int)info->format);
        return NULL;
    }
    SDL_GPUTexture *t = (SDL_GPUTexture *)SDL_calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    t->format = info->format;
    t->internal = internal;
    t->gformat = gformat;
    t->gtype = gtype;
    t->is_depth = is_depth;
    t->is_int = is_int;
    t->w = (int)info->width;
    t->h = (int)info->height;
    t->layers = info->layer_count_or_depth > 1 ? (int)info->layer_count_or_depth : 1;
    t->levels = info->num_levels > 1 ? (int)info->num_levels : 1;
    gl.glGenTextures(1, &t->tex);
    const GLenum target = t->layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    gl.glBindTexture(target, t->tex);
    /* immutable storage (glTexStorage2D): the Mali's GLES only lets a texture with an immutable format be an
     * image (glBindImageTexture on a glTexImage2D texture is GL_INVALID_OPERATION there -- measured on the
     * R36S 27/12/2026). SDL's GLES2 renderer keeps the storage of the textures it wraps (third_party/sdl/
     * gles-external-texture.patch). */
    if (target == GL_TEXTURE_2D) {
        gl.glTexStorage2D(GL_TEXTURE_2D, t->levels, internal, t->w, t->h);
    } else {
        gl.glTexStorage3D(GL_TEXTURE_2D_ARRAY, t->levels, internal, t->w, t->h, t->layers);
    }
    gl.glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.glBindTexture(target, 0);
    return t;
}

void SDL_ReleaseGPUTexture(SDL_GPUDevice *device, SDL_GPUTexture *texture)
{
    if (device == NULL || texture == NULL) {
        return;
    }
    if (SDL_getenv("KHDAYS_GLES_DEBUG") != NULL) {
        fprintf(stderr, "gles: texture %u released (%d x %d)\n", (unsigned)texture->tex, texture->w, texture->h);
    }
    if (ensure_active(device) && texture->tex != 0) {
        gl.glDeleteTextures(1, &texture->tex);
    }
    SDL_free(texture);
}

bool SDL_GPUTextureSupportsFormat(SDL_GPUDevice *device, SDL_GPUTextureFormat format, SDL_GPUTextureType type,
                                  SDL_GPUTextureUsageFlags usage)
{
    (void)device;
    (void)usage;
    if (type != SDL_GPU_TEXTURETYPE_2D) {
        return false;
    }
    switch (format) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
    case SDL_GPU_TEXTUREFORMAT_R8_UNORM:
    case SDL_GPU_TEXTUREFORMAT_R8G8_UNORM:
    case SDL_GPU_TEXTUREFORMAT_R32_FLOAT:
    case SDL_GPU_TEXTUREFORMAT_R32_UINT:
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

bool SDL_GPUTextureSupportsSampleCount(SDL_GPUDevice *device, SDL_GPUTextureFormat format, SDL_GPUSampleCount sample_count)
{
    (void)device;
    (void)format;
    return sample_count == SDL_GPU_SAMPLECOUNT_1;
}

/* ------------------------------------------------------------------ buffers, transfer buffers */
SDL_GPUBuffer *SDL_CreateGPUBuffer(SDL_GPUDevice *device, const SDL_GPUBufferCreateInfo *info)
{
    if (device == NULL || info == NULL || !ensure_active(device)) {
        return NULL;
    }
    SDL_GPUBuffer *b = (SDL_GPUBuffer *)SDL_calloc(1, sizeof(*b));
    if (b == NULL) {
        return NULL;
    }
    b->size = info->size > 0 ? info->size : 4;
    gl.glGenBuffers(1, &b->buf);
    gl.glBindBuffer(GL_ARRAY_BUFFER, b->buf);
    gl.glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)b->size, NULL, GL_DYNAMIC_DRAW);
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    return b;
}

void SDL_ReleaseGPUBuffer(SDL_GPUDevice *device, SDL_GPUBuffer *buffer)
{
    if (device == NULL || buffer == NULL) {
        return;
    }
    if (ensure_active(device) && buffer->buf != 0) {
        gl.glDeleteBuffers(1, &buffer->buf);
    }
    SDL_free(buffer);
}

SDL_GPUTransferBuffer *SDL_CreateGPUTransferBuffer(SDL_GPUDevice *device, const SDL_GPUTransferBufferCreateInfo *info)
{
    (void)device;
    if (info == NULL) {
        return NULL;
    }
    SDL_GPUTransferBuffer *t = (SDL_GPUTransferBuffer *)SDL_calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    t->size = info->size > 0 ? info->size : 4;
    t->ptr = (Uint8 *)SDL_calloc(1, t->size);
    if (t->ptr == NULL) {
        SDL_free(t);
        return NULL;
    }
    return t;
}

void SDL_ReleaseGPUTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *transfer_buffer)
{
    (void)device;
    if (transfer_buffer == NULL) {
        return;
    }
    SDL_free(transfer_buffer->ptr);
    SDL_free(transfer_buffer);
}

void *SDL_MapGPUTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *transfer_buffer, bool cycle)
{
    (void)device;
    (void)cycle;
    return transfer_buffer != NULL ? transfer_buffer->ptr : NULL;
}

void SDL_UnmapGPUTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *transfer_buffer)
{
    (void)device;
    (void)transfer_buffer;
}

/* ------------------------------------------------------------------ samplers, shaders */
SDL_GPUSampler *SDL_CreateGPUSampler(SDL_GPUDevice *device, const SDL_GPUSamplerCreateInfo *info)
{
    if (device == NULL || info == NULL || !ensure_active(device)) {
        return NULL;
    }
    SDL_GPUSampler *s = (SDL_GPUSampler *)SDL_calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    gl.glGenSamplers(1, &s->sampler);
    const GLenum minf = info->min_filter == SDL_GPU_FILTER_LINEAR ? GL_LINEAR : GL_NEAREST;
    const GLenum magf = info->mag_filter == SDL_GPU_FILTER_LINEAR ? GL_LINEAR : GL_NEAREST;
    gl.glSamplerParameteri(s->sampler, GL_TEXTURE_MIN_FILTER, (GLint)(info->mipmap_mode == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                                                                              ? (minf == GL_LINEAR ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR)
                                                                              : (minf == GL_LINEAR ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST)));
    gl.glSamplerParameteri(s->sampler, GL_TEXTURE_MAG_FILTER, (GLint)magf);
    const GLint wrap = info->address_mode_u == SDL_GPU_SAMPLERADDRESSMODE_REPEAT ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    gl.glSamplerParameteri(s->sampler, GL_TEXTURE_WRAP_S, wrap);
    gl.glSamplerParameteri(s->sampler, GL_TEXTURE_WRAP_T,
                           info->address_mode_v == SDL_GPU_SAMPLERADDRESSMODE_REPEAT ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    return s;
}

void SDL_ReleaseGPUSampler(SDL_GPUDevice *device, SDL_GPUSampler *sampler)
{
    if (device == NULL || sampler == NULL) {
        return;
    }
    if (ensure_active(device)) {
        gl.glDeleteSamplers(1, &sampler->sampler);
    }
    SDL_free(sampler);
}

SDL_GPUShader *SDL_CreateGPUShader(SDL_GPUDevice *device, const SDL_GPUShaderCreateInfo *info)
{
    (void)info;
    /* only the graphics pipelines make SDL_GPUShader objects, and the GLES backend draws none: refuse at once,
     * before the Mali's compiler is given another big shader to chew on (1 GB of RAM). */
    if (device == NULL) {
        return NULL;
    }
    SDL_SetError("gles: the GLES backend draws no graphics pipelines (the compute paths are used)");
    return NULL;
}

__attribute__((unused)) static SDL_GPUShader *create_gpu_shader_unused(SDL_GPUDevice *device, const SDL_GPUShaderCreateInfo *info)
{
    if (device == NULL || info == NULL || !ensure_active(device)) {
        return NULL;
    }
    const char *src = glsl_for(info->code, info->code_size);
    if (src == NULL) {
        SDL_SetError("gles: shader not in the GLSL table");
        return NULL;
    }
    const GLenum type = info->stage == SDL_GPU_SHADERSTAGE_VERTEX     ? GL_VERTEX_SHADER
                        : info->stage == SDL_GPU_SHADERSTAGE_FRAGMENT ? GL_FRAGMENT_SHADER
                                                                      : GL_COMPUTE_SHADER;
    const GLuint sh = compile_gl(type, src, info->entrypoint != NULL ? info->entrypoint : "shader");
    if (sh == 0) {
        SDL_SetError("gles: the GLES compiler refused the shader");
        return NULL;
    }
    SDL_GPUShader *s = (SDL_GPUShader *)SDL_calloc(1, sizeof(*s));
    if (s == NULL) {
        gl.glDeleteShader(sh);
        return NULL;
    }
    s->shader = sh;
    s->stage = (int)type;
    return s;
}

void SDL_ReleaseGPUShader(SDL_GPUDevice *device, SDL_GPUShader *shader)
{
    if (device == NULL || shader == NULL) {
        return;
    }
    if (ensure_active(device)) {
        gl.glDeleteShader(shader->shader);
    }
    SDL_free(shader);
}

SDL_GPUComputePipeline *SDL_CreateGPUComputePipeline(SDL_GPUDevice *device,
                                                     const SDL_GPUComputePipelineCreateInfo *info)
{
    if (device == NULL || info == NULL || !ensure_active(device)) {
        return NULL;
    }
    const char *src = glsl_for(info->code, info->code_size);
    if (src == NULL) {
        SDL_SetError("gles: shader not in the GLSL table");
        return NULL;
    }
    cache_init();
    SDL_GPUComputePipeline *p = (SDL_GPUComputePipeline *)SDL_calloc(1, sizeof(*p));
    if (p == NULL) {
        return NULL;
    }
    if (cache_load(&p->prog, info->code, info->code_size)) {
        const Uint64 t0 = ns_now();
        fprintf(stderr, "gles: program from the cache: %u-%016llx (%u B), %.1f ms\n", (unsigned)info->code_size,
                (unsigned long long)fnv1a64(info->code, info->code_size), (unsigned)info->code_size,
                (double)(ns_now() - t0) / 1.0e6);
    } else {
        const GLuint cs = compile_gl(GL_COMPUTE_SHADER, src, info->entrypoint != NULL ? info->entrypoint : "compute");
        if (cs == 0) {
            SDL_free(p);
            SDL_SetError("gles: the GLES compiler refused the compute shader");
            return NULL;
        }
        p->prog = link_gl(0, 0, cs, info->entrypoint != NULL ? info->entrypoint : "compute");
        gl.glDeleteShader(cs);
        if (p->prog == 0) {
            SDL_free(p);
            SDL_SetError("gles: link failed");
            return NULL;
        }
        cache_save(p->prog, info->code, info->code_size);
    }
    p->n_uniforms = (int)info->num_uniform_buffers;
    if (p->n_uniforms > MAX_UNIFORMS) {
        p->n_uniforms = MAX_UNIFORMS;
    }
    p->n_rw_textures = (int)info->num_readwrite_storage_textures;
    scan_image_bindings(src, p);
    return p;
}

void SDL_ReleaseGPUComputePipeline(SDL_GPUDevice *device, SDL_GPUComputePipeline *compute_pipeline)
{
    if (device == NULL || compute_pipeline == NULL) {
        return;
    }
    if (ensure_active(device) && compute_pipeline->prog != 0) {
        gl.glDeleteProgram(compute_pipeline->prog);
    }
    SDL_free(compute_pipeline);
}

SDL_GPUGraphicsPipeline *SDL_CreateGPUGraphicsPipeline(SDL_GPUDevice *device,
                                                       const SDL_GPUGraphicsPipelineCreateInfo *info)
{
    (void)device;
    (void)info;
    SDL_SetError("gles: the GLES backend draws no graphics pipelines (the compute paths are used)");
    return NULL;
}

void SDL_ReleaseGPUGraphicsPipeline(SDL_GPUDevice *device, SDL_GPUGraphicsPipeline *graphics_pipeline)
{
    (void)device;
    SDL_free(graphics_pipeline);
}

/* ------------------------------------------------------------------ command buffers, fences */
SDL_GPUCommandBuffer *SDL_AcquireGPUCommandBuffer(SDL_GPUDevice *device)
{
    if (!ensure_active(device)) {
        SDL_SetError("gles: no device");
        return NULL;
    }
    SDL_GPUCommandBuffer *cmd = (SDL_GPUCommandBuffer *)SDL_calloc(1, sizeof(*cmd));
    if (cmd == NULL) {
        return NULL;
    }
    cmd->active = 1;
    GLint v = 0;
    gl.glGetIntegerv(GL_CURRENT_PROGRAM, &v);
    cmd->saved_program = v;
    gl.glGetIntegerv(GL_ACTIVE_TEXTURE, &v);
    cmd->saved_texunit = v;
    gl.glGetIntegerv(GL_FRAMEBUFFER_BINDING, &v);
    cmd->saved_fbo = v;
    gl.glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &v);
    cmd->saved_vao = v;
    gl_chk("acquire end");
    return cmd;
}

static void finish_cmd(SDL_GPUCommandBuffer *cmd)
{
    if (cmd == NULL) {
        return;
    }
    gl.glUseProgram((GLuint)cmd->saved_program);
    gl.glActiveTexture((GLenum)(cmd->saved_texunit ? cmd->saved_texunit : GL_TEXTURE0));
    gl.glBindVertexArray((GLuint)cmd->saved_vao);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)cmd->saved_fbo);
}

bool SDL_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer *command_buffer)
{
    if (command_buffer == NULL) {
        return false;
    }
    gl_chk("submit start");
    const Uint64 t0 = ns_now();
    finish_cmd(command_buffer);
    barrier_all();
    gl.glFlush();
    gl_chk("submit end");
    st.submit_ns += ns_now() - t0;
    stats_frame_done();
    command_buffer->active = 0;
    SDL_free(command_buffer);
    return true;
}

SDL_GPUFence *SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer *command_buffer)
{
    SDL_GPUFence *f = NULL;
    if (command_buffer == NULL) {
        return NULL;
    }
    finish_cmd(command_buffer);
    barrier_all();
    f = (SDL_GPUFence *)SDL_calloc(1, sizeof(*f));
    if (f != NULL) {
        f->sync = gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    }
    gl.glFlush();
    command_buffer->active = 0;
    SDL_free(command_buffer);
    return f;
}

bool SDL_CancelGPUCommandBuffer(SDL_GPUCommandBuffer *command_buffer)
{
    if (command_buffer == NULL) {
        return false;
    }
    finish_cmd(command_buffer);
    SDL_free(command_buffer);
    return true;
}

bool SDL_WaitForGPUFences(SDL_GPUDevice *device, bool wait_all, SDL_GPUFence *const *fences, Uint32 num_fences)
{
    (void)wait_all;
    if (!ensure_active(device) || fences == NULL) {
        return false;
    }
    for (Uint32 i = 0; i < num_fences; ++i) {
        if (fences[i] != NULL && fences[i]->sync != NULL && !fences[i]->released) {
            gl.glClientWaitSync(fences[i]->sync, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
        }
    }
    return true;
}

bool SDL_QueryGPUFence(SDL_GPUDevice *device, SDL_GPUFence *fence)
{
    if (!ensure_active(device) || fence == NULL || fence->sync == NULL) {
        return true;
    }
    const GLenum r = gl.glClientWaitSync(fence->sync, 0, 0);
    return r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED;
}

void SDL_ReleaseGPUFence(SDL_GPUDevice *device, SDL_GPUFence *fence)
{
    if (fence == NULL) {
        return;
    }
    if (ensure_active(device) && fence->sync != NULL) {
        gl.glDeleteSync(fence->sync);
    }
    SDL_free(fence);
}

/* ------------------------------------------------------------------ copy pass */
SDL_GPUCopyPass *SDL_BeginGPUCopyPass(SDL_GPUCommandBuffer *command_buffer)
{
    SDL_GPUCopyPass *p = (SDL_GPUCopyPass *)SDL_calloc(1, sizeof(*p));
    if (p != NULL) {
        p->cmd = command_buffer;
    }
    return p;
}

void SDL_EndGPUCopyPass(SDL_GPUCopyPass *copy_pass)
{
    if (copy_pass != NULL) {
        const Uint64 t0 = ns_now();
        barrier_all();
        st.copy_ns += ns_now() - t0;
        st.copies++;
        SDL_free(copy_pass);
    }
}

void SDL_UploadToGPUBuffer(SDL_GPUCopyPass *copy_pass, const SDL_GPUTransferBufferLocation *source,
                           const SDL_GPUBufferRegion *destination, bool cycle)
{
    (void)cycle;
    if (copy_pass == NULL || source == NULL || destination == NULL || source->transfer_buffer == NULL ||
        destination->buffer == NULL) {
        return;
    }
    gl.glBindBuffer(GL_ARRAY_BUFFER, destination->buffer->buf);
    gl.glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)destination->offset, (GLsizeiptr)destination->size,
                       source->transfer_buffer->ptr + source->offset);
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SDL_UploadToGPUTexture(SDL_GPUCopyPass *copy_pass, const SDL_GPUTextureTransferInfo *source,
                            const SDL_GPUTextureRegion *destination, bool cycle)
{
    (void)cycle;
    if (copy_pass == NULL || source == NULL || destination == NULL || destination->texture == NULL ||
        source->transfer_buffer == NULL) {
        return;
    }
    SDL_GPUTexture *t = destination->texture;
    const int bpp = t->format == SDL_GPU_TEXTUREFORMAT_R32_UINT || t->format == SDL_GPU_TEXTUREFORMAT_R32_FLOAT ? 4
                    : 4; /* every format the port uploads is 4 bytes a texel */
    const Uint32 pitch = source->pixels_per_row != 0 ? source->pixels_per_row : destination->w;
    (void)bpp;
    const GLenum target = t->layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    gl.glBindTexture(target, t->tex);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)pitch);
    const Uint8 *src = source->transfer_buffer->ptr + source->offset;
    if (target == GL_TEXTURE_2D) {
        gl.glTexSubImage2D(GL_TEXTURE_2D, (GLint)destination->mip_level, (GLint)destination->x, (GLint)destination->y,
                           (GLsizei)destination->w, (GLsizei)destination->h, t->gformat, t->gtype, src);
    } else {
        gl.glTexSubImage3D(GL_TEXTURE_2D_ARRAY, (GLint)destination->mip_level, (GLint)destination->x,
                           (GLint)destination->y, (GLint)(destination->layer + destination->z), (GLsizei)destination->w,
                           (GLsizei)destination->h, (GLsizei)(destination->d ? destination->d : 1), t->gformat, t->gtype,
                           src);
    }
    gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl.glBindTexture(target, 0);
}

void SDL_DownloadFromGPUTexture(SDL_GPUCopyPass *copy_pass, const SDL_GPUTextureRegion *source,
                                const SDL_GPUTextureTransferInfo *destination)
{
    if (copy_pass == NULL || source == NULL || destination == NULL || source->texture == NULL ||
        destination->transfer_buffer == NULL) {
        return;
    }
    SDL_GPUDevice *dev = current_device;
    SDL_GPUTexture *t = source->texture;
    if (dev == NULL || !ensure_active(dev) || t->is_depth) {
        return;
    }
    gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, dev->fbo_r);
    if (t->layers > 1) {
        gl.glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t->tex, (GLint)source->mip_level,
                                      (GLint)(source->layer + source->z));
    } else {
        gl.glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex,
                                  (GLint)source->mip_level);
    }
    gl.glReadBuffer(GL_COLOR_ATTACHMENT0);
    gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl.glPixelStorei(GL_PACK_ROW_LENGTH, (GLint)(destination->pixels_per_row != 0 ? destination->pixels_per_row : source->w));
    gl.glReadPixels((GLint)source->x, (GLint)source->y, (GLsizei)source->w, (GLsizei)source->h, t->gformat, t->gtype,
                    destination->transfer_buffer->ptr + destination->offset);
    gl.glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void SDL_DownloadFromGPUBuffer(SDL_GPUCopyPass *copy_pass, const SDL_GPUBufferRegion *source,
                               const SDL_GPUTransferBufferLocation *destination)
{
    if (copy_pass == NULL || source == NULL || destination == NULL || source->buffer == NULL ||
        destination->transfer_buffer == NULL) {
        return;
    }
    gl.glBindBuffer(GL_ARRAY_BUFFER, source->buffer->buf);
    const void *mapped = gl.glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)source->offset, (GLsizeiptr)source->size,
                                             GL_MAP_READ_BIT);
    if (mapped != NULL) {
        memcpy(destination->transfer_buffer->ptr + destination->offset, mapped, source->size);
        gl.glUnmapBuffer(GL_ARRAY_BUFFER);
    }
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SDL_CopyGPUBufferToBuffer(SDL_GPUCopyPass *copy_pass, const SDL_GPUBufferLocation *source,
                               const SDL_GPUBufferLocation *destination, Uint32 size, bool cycle)
{
    (void)cycle;
    if (copy_pass == NULL || source == NULL || destination == NULL || source->buffer == NULL ||
        destination->buffer == NULL) {
        return;
    }
    gl.glBindBuffer(GL_COPY_READ_BUFFER, source->buffer->buf);
    gl.glBindBuffer(GL_COPY_WRITE_BUFFER, destination->buffer->buf);
    gl.glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, (GLintptr)source->offset,
                           (GLintptr)destination->offset, (GLsizeiptr)size);
    gl.glBindBuffer(GL_COPY_READ_BUFFER, 0);
    gl.glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
}

void SDL_CopyGPUTextureToTexture(SDL_GPUCopyPass *copy_pass, const SDL_GPUTextureLocation *source,
                                 const SDL_GPUTextureLocation *destination, Uint32 w, Uint32 h, Uint32 d, bool cycle)
{
    (void)cycle;
    (void)d;
    if (copy_pass == NULL || source == NULL || destination == NULL || current_device == NULL) {
        return;
    }
    blit_regions(current_device, source->texture, (GLint)source->x, (GLint)source->y, destination->texture,
                 (GLint)destination->x, (GLint)destination->y, (GLsizei)w, (GLsizei)h, (GLsizei)w, (GLsizei)h,
                 GL_NEAREST, 0, 0);
}

void SDL_BlitGPUTexture(SDL_GPUCommandBuffer *command_buffer, const SDL_GPUBlitInfo *info)
{
    (void)command_buffer;
    if (info == NULL || current_device == NULL || info->source.texture == NULL || info->destination.texture == NULL) {
        return;
    }
    blit_regions(current_device, info->source.texture, (GLint)info->source.x, (GLint)info->source.y,
                 info->destination.texture, (GLint)info->destination.x, (GLint)info->destination.y,
                 (GLsizei)info->source.w, (GLsizei)info->source.h, (GLsizei)info->destination.w,
                 (GLsizei)info->destination.h, info->filter == SDL_GPU_FILTER_LINEAR ? GL_LINEAR : GL_NEAREST,
                 info->flip_mode != SDL_FLIP_NONE, info->load_op == SDL_GPU_LOADOP_CLEAR);
}

/* ------------------------------------------------------------------ compute pass */
/* The images the pass bound, at the access each one's GLSL declared (readonly / writeonly / read-write). */
static void apply_images(SDL_GPUCommandBuffer *cmd)
{
    SDL_GPUComputePipeline *p = cmd->pipeline;
    if (p == NULL) {
        return;
    }
    for (int i = 0; i < MAX_IMAGES; ++i) {
        SDL_GPUTexture *t = cmd->img_tex[i];
        if (t == NULL) {
            continue;
        }
        gl.glBindImageTexture((GLuint)i, t->tex, (GLint)cmd->img_level[i], GL_FALSE, 0, (GLenum)p->img_access[i],
                              t->internal);
        if (st.debug) {
            const GLenum e = gl.glGetError();
            if (e != GL_NO_ERROR) {
                static int said;
                if (said++ < 6) {
                    fprintf(stderr, "gles: bind image %d err 0x%x (tex %u %dx%d internal 0x%x access 0x%x level %u)\n", i,
                            (unsigned)e, t->tex, t->w, t->h, (unsigned)t->internal, (unsigned)p->img_access[i],
                            (unsigned)cmd->img_level[i]);
                }
            }
        }
    }
    for (Uint32 i = 0; i < cmd->n_rw_buf && i < MAX_STORAGE_BUFFERS; ++i) {
        if (cmd->rw_buf[i] != NULL) {
            gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, (GLuint)(p->n_rw_textures + (int)i), cmd->rw_buf[i]->buf);
            if (st.debug) {
                const GLenum e = gl.glGetError();
                if (e != GL_NO_ERROR) {
                    static int said;
                    if (said++ < 6) {
                        fprintf(stderr, "gles: bind rw buffer %u err 0x%x\n", i, (unsigned)e);
                    }
                }
            }
        }
    }
}

/* The pushed uniforms: SDL's slot k is the shader's uniform block at binding k (std140). */
static void apply_uniforms(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd)
{
    SDL_GPUComputePipeline *p = cmd->pipeline;
    const int n = p != NULL ? p->n_uniforms : MAX_UNIFORMS;
    for (int s = 0; s < n && s < MAX_UNIFORMS; ++s) {
        if (cmd->uniform[0][s].valid) {
            gl.glBindBuffer(GL_UNIFORM_BUFFER, dev->ubo[0][s]);
            gl.glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)cmd->uniform[0][s].size, cmd->uniform[0][s].data);
            cmd->uniform[0][s].valid = 0;
            if (p != NULL) {
                p->ubound[s] = 1;
            }
        }
        gl.glBindBufferBase(GL_UNIFORM_BUFFER, (GLuint)s, dev->ubo[0][s]);
        if (st.debug) {
            const GLenum e = gl.glGetError();
            if (e != GL_NO_ERROR) {
                static int said;
                if (said++ < 6) {
                    fprintf(stderr, "gles: uniform block %d err 0x%x\n", s, (unsigned)e);
                }
            }
        }
    }
}

SDL_GPUComputePass *SDL_BeginGPUComputePass(SDL_GPUCommandBuffer *command_buffer,
                                            const SDL_GPUStorageTextureReadWriteBinding *storage_texture_bindings,
                                            Uint32 num_storage_texture_bindings,
                                            const SDL_GPUStorageBufferReadWriteBinding *storage_buffer_bindings,
                                            Uint32 num_storage_buffer_bindings)
{
    SDL_GPUComputePass *p = (SDL_GPUComputePass *)SDL_calloc(1, sizeof(*p));
    if (p == NULL) {
        return NULL;
    }
    p->cmd = command_buffer;
    if (command_buffer != NULL) {
        memset(command_buffer->img_tex, 0, sizeof(command_buffer->img_tex));
        memset(command_buffer->img_level, 0, sizeof(command_buffer->img_level));
        command_buffer->n_rw_buf = num_storage_buffer_bindings < MAX_STORAGE_BUFFERS ? num_storage_buffer_bindings
                                                                                     : MAX_STORAGE_BUFFERS;
        for (Uint32 i = 0; i < num_storage_texture_bindings && i < MAX_IMAGES; ++i) {
            command_buffer->img_tex[i] = storage_texture_bindings[i].texture;
            command_buffer->img_level[i] = storage_texture_bindings[i].mip_level;
        }
        for (Uint32 i = 0; i < command_buffer->n_rw_buf; ++i) {
            command_buffer->rw_buf[i] = storage_buffer_bindings != NULL ? storage_buffer_bindings[i].buffer : NULL;
        }
    }
    return p;
}

void SDL_EndGPUComputePass(SDL_GPUComputePass *compute_pass)
{
    if (compute_pass != NULL) {
        barrier_all();
        gl_chk("end compute pass");
        if (compute_pass->cmd != NULL) {
            compute_pass->cmd->pipeline = NULL;
        }
        SDL_free(compute_pass);
    }
}

void SDL_BindGPUComputePipeline(SDL_GPUComputePass *compute_pass, SDL_GPUComputePipeline *compute_pipeline)
{
    if (compute_pass == NULL || compute_pass->cmd == NULL || compute_pipeline == NULL) {
        return;
    }
    compute_pass->cmd->pipeline = compute_pipeline;
    gl.glUseProgram(compute_pipeline->prog);
    gl_chk("use program");
}

void SDL_BindGPUComputeStorageBuffers(SDL_GPUComputePass *compute_pass, Uint32 first_slot,
                                      SDL_GPUBuffer *const *storage_buffers, Uint32 num_bindings)
{
    if (compute_pass == NULL || storage_buffers == NULL) {
        return;
    }
    for (Uint32 i = 0; i < num_bindings; ++i) {
        SDL_GPUBuffer *b = storage_buffers[i];
        if (b != NULL) {
            gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, first_slot + i, b->buf);
        }
    }
}

void SDL_BindGPUComputeStorageTextures(SDL_GPUComputePass *compute_pass, Uint32 first_slot,
                                       SDL_GPUTexture *const *storage_textures, Uint32 num_bindings)
{
    if (compute_pass == NULL || compute_pass->cmd == NULL || storage_textures == NULL) {
        return;
    }
    for (Uint32 i = 0; i < num_bindings && first_slot + i < MAX_IMAGES; ++i) {
        compute_pass->cmd->img_tex[first_slot + i] = storage_textures[i];
        compute_pass->cmd->img_level[first_slot + i] = 0;
    }
}

void SDL_PushGPUComputeUniformData(SDL_GPUCommandBuffer *command_buffer, Uint32 slot, const void *data, Uint32 length)
{
    if (command_buffer == NULL || data == NULL || slot >= MAX_UNIFORMS || length > MAX_UNIFORM_BYTES) {
        return;
    }
    memcpy(command_buffer->uniform[0][slot].data, data, length);
    command_buffer->uniform[0][slot].size = length;
    command_buffer->uniform[0][slot].valid = 1;
}

void SDL_DispatchGPUCompute(SDL_GPUComputePass *compute_pass, Uint32 groupcount_x, Uint32 groupcount_y,
                            Uint32 groupcount_z)
{
    SDL_GPUDevice *dev = current_device;
    if (compute_pass == NULL || compute_pass->cmd == NULL || dev == NULL || !ensure_active(dev)) {
        return;
    }
    if (st.debug < 0) {
        st.debug = SDL_getenv("KHDAYS_GLES_DEBUG") != NULL;
    }
    gl_chk("dispatch start");
    const Uint64 t0 = ns_now();
    apply_images(compute_pass->cmd);
    gl_chk("after images");
    apply_uniforms(dev, compute_pass->cmd);
    gl_chk("after uniforms");
    if (st.debug) {
        GLenum e = gl.glGetError();
        if (e != GL_NO_ERROR) {
            fprintf(stderr, "gles: error 0x%x before dispatch (prog %u)\n", (unsigned)e, compute_pass->cmd->pipeline->prog);
        }
    }
    gl.glDispatchCompute(groupcount_x, groupcount_y, groupcount_z);
    gl_chk("after dispatch");
    if (st.debug) {
        static int shown[8];
        const GLenum e = gl.glGetError();
        if (e != GL_NO_ERROR && shown[0] < 8) {
            const int k = shown[0]++;
            fprintf(stderr, "gles: dispatch error 0x%x (prog %u, groups %u,%u,%u, imgs %d/%d/%d/%d/%d/%d/%d, access %d %d %d %d %d %d %d)\n",
                    (unsigned)e, compute_pass->cmd->pipeline->prog, groupcount_x, groupcount_y, groupcount_z,
                    compute_pass->cmd->img_tex[0] != NULL, compute_pass->cmd->img_tex[1] != NULL,
                    compute_pass->cmd->img_tex[2] != NULL, compute_pass->cmd->img_tex[3] != NULL,
                    compute_pass->cmd->img_tex[4] != NULL, compute_pass->cmd->img_tex[5] != NULL,
                    compute_pass->cmd->img_tex[6] != NULL, compute_pass->cmd->pipeline->img_access[0],
                    compute_pass->cmd->pipeline->img_access[1], compute_pass->cmd->pipeline->img_access[2],
                    compute_pass->cmd->pipeline->img_access[3], compute_pass->cmd->pipeline->img_access[4],
                    compute_pass->cmd->pipeline->img_access[5], compute_pass->cmd->pipeline->img_access[6]);
            (void)k;
        }
    }
    gl.glMemoryBarrier(GL_ALL_BARRIER_BITS);
    st.dispatches++;
    st.dispatch_ns += ns_now() - t0;
}

void SDL_DispatchGPUComputeIndirect(SDL_GPUComputePass *compute_pass, SDL_GPUBuffer *buffer, Uint32 offset)
{
    SDL_GPUDevice *dev = current_device;
    if (compute_pass == NULL || compute_pass->cmd == NULL || dev == NULL || !ensure_active(dev) || buffer == NULL) {
        return;
    }
    apply_images(compute_pass->cmd);
    apply_uniforms(dev, compute_pass->cmd);
    gl.glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, buffer->buf);
    gl.glDispatchComputeIndirect((GLintptr)offset);
    gl.glMemoryBarrier(GL_ALL_BARRIER_BITS);
    st.dispatches++;
}

/* ------------------------------------------------------------------ render pass (only the stubs the port's
 * compute paths touch; the pipelines it would draw with are refused above) */
SDL_GPURenderPass *SDL_BeginGPURenderPass(SDL_GPUCommandBuffer *command_buffer,
                                          const SDL_GPUColorTargetInfo *color_target_infos, Uint32 num_color_targets,
                                          const SDL_GPUDepthStencilTargetInfo *depth_stencil_target_info)
{
    (void)command_buffer;
    (void)color_target_infos;
    (void)num_color_targets;
    (void)depth_stencil_target_info;
    SDL_SetError("gles: render passes are not implemented in the GLES backend");
    return NULL;
}

void SDL_EndGPURenderPass(SDL_GPURenderPass *render_pass)
{
    SDL_free(render_pass);
}

void SDL_BindGPUGraphicsPipeline(SDL_GPURenderPass *render_pass, SDL_GPUGraphicsPipeline *graphics_pipeline)
{
    (void)render_pass;
    (void)graphics_pipeline;
}

void SDL_BindGPUVertexBuffers(SDL_GPURenderPass *render_pass, Uint32 first_slot,
                              const SDL_GPUBufferBinding *bindings, Uint32 num_bindings)
{
    (void)render_pass;
    (void)first_slot;
    (void)bindings;
    (void)num_bindings;
}

void SDL_BindGPUVertexStorageBuffers(SDL_GPURenderPass *render_pass, Uint32 first_slot,
                                     SDL_GPUBuffer *const *storage_buffers, Uint32 num_bindings)
{
    (void)render_pass;
    (void)first_slot;
    (void)storage_buffers;
    (void)num_bindings;
}

void SDL_BindGPUFragmentSamplers(SDL_GPURenderPass *render_pass, Uint32 first_slot,
                                 const SDL_GPUTextureSamplerBinding *texture_sampler_bindings, Uint32 num_bindings)
{
    (void)render_pass;
    (void)first_slot;
    (void)texture_sampler_bindings;
    (void)num_bindings;
}

void SDL_BindGPUFragmentStorageTextures(SDL_GPURenderPass *render_pass, Uint32 first_slot,
                                        SDL_GPUTexture *const *storage_textures, Uint32 num_bindings)
{
    (void)render_pass;
    (void)first_slot;
    (void)storage_textures;
    (void)num_bindings;
}

void SDL_BindGPUFragmentStorageBuffers(SDL_GPURenderPass *render_pass, Uint32 first_slot,
                                       SDL_GPUBuffer *const *storage_buffers, Uint32 num_bindings)
{
    (void)render_pass;
    (void)first_slot;
    (void)storage_buffers;
    (void)num_bindings;
}

void SDL_PushGPUVertexUniformData(SDL_GPUCommandBuffer *command_buffer, Uint32 slot, const void *data, Uint32 length)
{
    if (command_buffer == NULL || data == NULL || slot >= MAX_UNIFORMS || length > MAX_UNIFORM_BYTES) {
        return;
    }
    memcpy(command_buffer->uniform[0][slot].data, data, length);
    command_buffer->uniform[0][slot].size = length;
    command_buffer->uniform[0][slot].valid = 1;
}

void SDL_PushGPUFragmentUniformData(SDL_GPUCommandBuffer *command_buffer, Uint32 slot, const void *data, Uint32 length)
{
    if (command_buffer == NULL || data == NULL || slot >= MAX_UNIFORMS || length > MAX_UNIFORM_BYTES) {
        return;
    }
    memcpy(command_buffer->uniform[1][slot].data, data, length);
    command_buffer->uniform[1][slot].size = length;
    command_buffer->uniform[1][slot].valid = 1;
}

void SDL_SetGPUScissor(SDL_GPURenderPass *render_pass, const SDL_Rect *scissor)
{
    (void)render_pass;
    (void)scissor;
}

void SDL_SetGPUStencilReference(SDL_GPURenderPass *render_pass, Uint8 reference)
{
    (void)render_pass;
    (void)reference;
}

void SDL_DrawGPUPrimitives(SDL_GPURenderPass *render_pass, Uint32 num_vertices, Uint32 num_instances,
                           Uint32 first_vertex, Uint32 first_instance)
{
    (void)render_pass;
    (void)num_vertices;
    (void)num_instances;
    (void)first_vertex;
    (void)first_instance;
}
