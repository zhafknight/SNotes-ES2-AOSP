/*
 * libsnshim.so: GLES 3.0 front end for the S Pen renderer on a GLES 2.0
 * driver (Mesa lima, Mali-400). Replaces libGLESv3.so in the renderer's
 * DT_NEEDED. GLES 2.0 entry points forward to the system libGLESv2;
 * GLES 3.0 features are mapped onto GLES 2.0 + extensions, all rendering
 * stays on the GPU.
 */
#define GL_GLEXT_PROTOTYPES 0
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>

#include "xlate.h"

#define EXPORT __attribute__((visibility("default")))
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "snshim", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "snshim", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "snshim", __VA_ARGS__)

/* GLES 3.0 enums used here */
#define GL_READ_FRAMEBUFFER_ 0x8CA8
#define GL_DRAW_FRAMEBUFFER_ 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING_ 0x8CAA
#define GL_UNIFORM_BUFFER_ 0x8A11
#define GL_UNIFORM_BUFFER_BINDING_ 0x8A28
#define GL_PIXEL_PACK_BUFFER_ 0x88EB
#define GL_PIXEL_UNPACK_BUFFER_ 0x88EC
#define GL_COPY_READ_BUFFER_ 0x8F36
#define GL_COPY_WRITE_BUFFER_ 0x8F37
#define GL_TRANSFORM_FEEDBACK_BUFFER_ 0x8C8E
#define GL_MAJOR_VERSION_ 0x821B
#define GL_MINOR_VERSION_ 0x821C
#define GL_NUM_EXTENSIONS_ 0x821D
#define GL_MAX_UNIFORM_BUFFER_BINDINGS_ 0x8A2F
#define GL_MAX_UNIFORM_BLOCK_SIZE_ 0x8A30
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT_ 0x8A34
#define GL_MAX_COMBINED_UNIFORM_BLOCKS_ 0x8A2E
#define GL_MAX_FRAGMENT_UNIFORM_BLOCKS_ 0x8A2D
#define GL_MAX_VERTEX_UNIFORM_BLOCKS_ 0x8A2B
#define GL_MAX_SAMPLES_ 0x8D57
#define GL_MAX_COLOR_ATTACHMENTS_ 0x8CDF
#define GL_MAX_DRAW_BUFFERS_ 0x8824
#define GL_SAMPLER_BINDING_ 0x8919
#define GL_MAX_3D_TEXTURE_SIZE_ 0x8073
#define GL_MAX_ARRAY_TEXTURE_LAYERS_ 0x88FF
#define GL_PIXEL_PACK_BUFFER_BINDING_ 0x88ED
#define GL_PIXEL_UNPACK_BUFFER_BINDING_ 0x88EF
#define GL_ACTIVE_UNIFORM_BLOCKS_ 0x8A36
#define GL_PROGRAM_BINARY_LENGTH_ 0x8741
#define GL_NUM_PROGRAM_BINARY_FORMATS_ 0x87FE
#define GL_VERTEX_ATTRIB_ARRAY_DIVISOR_ 0x88FE
#define GL_HALF_FLOAT_ 0x140B
#define GL_RED_ 0x1903
#define GL_RG_ 0x8227
#define GL_R8_ 0x8229
#define GL_RG8_ 0x822B
#define GL_R16F_ 0x822D
#define GL_RG16F_ 0x822F
#define GL_RGBA16F_ 0x881A
#define GL_RGB16F_ 0x881B
#define GL_RGBA8_ 0x8058
#define GL_RGB8_ 0x8051
#define GL_RGB565_ 0x8D62
#define GL_RGBA4_ 0x8056
#define GL_SRGB8_ALPHA8_ 0x8C43
#define GL_SRGB_ALPHA_ 0x8C42
#define GL_DEPTH_COMPONENT24_ 0x81A6
#define GL_DEPTH_COMPONENT16_ 0x81A5
#define GL_DEPTH24_STENCIL8_ 0x88F0
#define GL_DEPTH_STENCIL_ 0x84F9
#define GL_UNSIGNED_INT_24_8_ 0x84FA
#define GL_HALF_FLOAT_OES_ 0x8D61
#define GL_DEPTH_STENCIL_ATTACHMENT_ 0x821A
#define GL_TEXTURE_BASE_LEVEL_ 0x813C
#define GL_TEXTURE_MAX_LEVEL_ 0x813D
#define GL_TEXTURE_MIN_LOD_ 0x813A
#define GL_TEXTURE_MAX_LOD_ 0x813B
#define GL_TEXTURE_WRAP_R_ 0x8072
#define GL_TEXTURE_COMPARE_MODE_ 0x884C
#define GL_TEXTURE_COMPARE_FUNC_ 0x884D
#define GL_TEXTURE_SWIZZLE_R_ 0x8E42
#define GL_TEXTURE_SWIZZLE_A_ 0x8E45
#define GL_SYNC_GPU_COMMANDS_COMPLETE_ 0x9117
#define GL_SYNC_STATUS_ 0x9114
#define GL_OBJECT_TYPE_ 0x9112
#define GL_SYNC_CONDITION_ 0x9113
#define GL_SYNC_FLAGS_ 0x9115
#define GL_SYNC_FENCE_ 0x9116
#define GL_SIGNALED_ 0x9119
#define GL_UNSIGNALED_ 0x9118
#define GL_ALREADY_SIGNALED_ 0x911A
#define GL_TIMEOUT_EXPIRED_ 0x911B
#define GL_CONDITION_SATISFIED_ 0x911C
#define GL_WAIT_FAILED_ 0x911D
#define GL_SYNC_FLUSH_COMMANDS_BIT_ 0x1
#define GL_INVALID_INDEX_ 0xFFFFFFFFu

typedef struct __GLsync *GLsync;
typedef uint64_t GLuint64;
typedef int64_t GLint64;

/* ---------------------------------------------------------------- real GL */

static void *gles2, *egl;
static pthread_once_t once = PTHREAD_ONCE_INIT;

#define REAL(ret, name, params) static ret(*r_##name) params;
#define GLFUNCS(X)                                                                                         \
    X(void, glActiveTexture, (GLenum))                                                                     \
    X(void, glAttachShader, (GLuint, GLuint))                                                              \
    X(void, glBindAttribLocation, (GLuint, GLuint, const GLchar *))                                        \
    X(void, glGetActiveAttrib, (GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, GLchar *))          \
    X(GLint, glGetAttribLocation, (GLuint, const GLchar *))                                                \
    X(void, glBindBuffer, (GLenum, GLuint))                                                                \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                           \
    X(void, glBindRenderbuffer, (GLenum, GLuint))                                                          \
    X(void, glBindTexture, (GLenum, GLuint))                                                               \
    X(void, glBlendEquationSeparate, (GLenum, GLenum))                                                     \
    X(void, glBlendFunc, (GLenum, GLenum))                                                                 \
    X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))                                         \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void *, GLenum))                                      \
    X(GLenum, glCheckFramebufferStatus, (GLenum))                                                          \
    X(void, glClear, (GLbitfield))                                                                         \
    X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                            \
    X(void, glClearDepthf, (GLfloat))                                                                      \
    X(void, glClearStencil, (GLint))                                                                       \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                     \
    X(void, glCompileShader, (GLuint))                                                                     \
    X(void, glCopyTexImage2D, (GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint))              \
    X(void, glCopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei))            \
    X(GLuint, glCreateProgram, (void))                                                                     \
    X(GLuint, glCreateShader, (GLenum))                                                                    \
    X(void, glDeleteBuffers, (GLsizei, const GLuint *))                                                    \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint *))                                               \
    X(void, glDeleteProgram, (GLuint))                                                                     \
    X(void, glDeleteRenderbuffers, (GLsizei, const GLuint *))                                              \
    X(void, glDeleteShader, (GLuint))                                                                      \
    X(void, glDeleteTextures, (GLsizei, const GLuint *))                                                   \
    X(void, glDepthFunc, (GLenum))                                                                         \
    X(void, glDepthMask, (GLboolean))                                                                      \
    X(void, glDetachShader, (GLuint, GLuint))                                                              \
    X(void, glDisable, (GLenum))                                                                           \
    X(void, glDisableVertexAttribArray, (GLuint))                                                          \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei))                                                        \
    X(void, glDrawElements, (GLenum, GLsizei, GLenum, const void *))                                       \
    X(void, glEnable, (GLenum))                                                                            \
    X(void, glEnableVertexAttribArray, (GLuint))                                                           \
    X(void, glFinish, (void))                                                                              \
    X(void, glFlush, (void))                                                                               \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                                   \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                               \
    X(void, glGenBuffers, (GLsizei, GLuint *))                                                             \
    X(void, glGenFramebuffers, (GLsizei, GLuint *))                                                        \
    X(void, glGenRenderbuffers, (GLsizei, GLuint *))                                                       \
    X(void, glGenTextures, (GLsizei, GLuint *))                                                            \
    X(void, glGetActiveUniform, (GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, GLchar *))         \
    X(void, glGetBooleanv, (GLenum, GLboolean *))                                                          \
    X(GLenum, glGetError, (void))                                                                          \
    X(void, glGetIntegerv, (GLenum, GLint *))                                                              \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))                                   \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint *))                                                     \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))                                    \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint *))                                                      \
    X(const GLubyte *, glGetString, (GLenum))                                                              \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar *))                                               \
    X(void, glGetVertexAttribiv, (GLuint, GLenum, GLint *))                                                \
    X(void, glGetVertexAttribPointerv, (GLuint, GLenum, void **))                                          \
    X(GLboolean, glIsTexture, (GLuint))                                                                    \
    X(void, glLinkProgram, (GLuint))                                                                       \
    X(void, glPixelStorei, (GLenum, GLint))                                                                \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))                        \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                     \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                   \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *))                       \
    X(void, glStencilFunc, (GLenum, GLint, GLuint))                                                        \
    X(void, glStencilMask, (GLuint))                                                                       \
    X(void, glStencilOpSeparate, (GLenum, GLenum, GLenum, GLenum))                                         \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *))   \
    X(void, glTexParameteri, (GLenum, GLenum, GLint))                                                      \
    X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, glUniform1f, (GLint, GLfloat))                                                                 \
    X(void, glUniform1fv, (GLint, GLsizei, const GLfloat *))                                               \
    X(void, glUniform1i, (GLint, GLint))                                                                   \
    X(void, glUniform1iv, (GLint, GLsizei, const GLint *))                                                 \
    X(void, glUniform2f, (GLint, GLfloat, GLfloat))                                                        \
    X(void, glUniform2fv, (GLint, GLsizei, const GLfloat *))                                               \
    X(void, glUniform3fv, (GLint, GLsizei, const GLfloat *))                                               \
    X(void, glUniform4fv, (GLint, GLsizei, const GLfloat *))                                               \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *))                              \
    X(void, glUseProgram, (GLuint))                                                                        \
    X(void, glVertexAttrib4fv, (GLuint, const GLfloat *))                                                  \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))              \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                  \
    X(void, glDiscardFramebufferEXT, (GLenum, GLsizei, const GLenum *))
GLFUNCS(REAL)

static EGLDisplay (*r_eglGetCurrentDisplay)(void);
static EGLSyncKHR (*r_eglCreateSyncKHR)(EGLDisplay, EGLenum, const EGLint *);
static EGLBoolean (*r_eglDestroySyncKHR)(EGLDisplay, EGLSyncKHR);
static EGLint (*r_eglClientWaitSyncKHR)(EGLDisplay, EGLSyncKHR, EGLint, EGLTimeKHR);
static EGLint (*r_eglWaitSyncKHR)(EGLDisplay, EGLSyncKHR, EGLint);
static EGLBoolean (*r_eglGetSyncAttribKHR)(EGLDisplay, EGLSyncKHR, EGLint, EGLint *);
static int fs_highp = 1;
static int trace;
static int nodiscard;                 /* debug.snshim.nodiscard: strip discard (diagnostics only) */
static char dump_match[PROP_VALUE_MAX]; /* debug.snshim.dump: log translated shaders containing this */
static char dexpr[PROP_VALUE_MAX];      /* debug.snshim.dexpr: stripped discard writes this vec4 instead */

#define TRACE(...)                \
    do {                          \
        if (trace)                \
            LOGI(__VA_ARGS__);    \
    } while (0)

static void check(const char *what)
{
    if (!trace)
        return;
    GLenum e = r_glGetError();
    if (e)
        LOGE("%s -> GL error 0x%x", what, e);
}

static void load(void)
{
    gles2 = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    if (!gles2 || !egl)
        LOGE("cannot open system GL: %s", dlerror());
#define LOAD(ret, name, params)                    \
    r_##name = (ret(*) params)dlsym(gles2, #name); \
    if (!r_##name)                                 \
        LOGE("missing %s", #name);
    GLFUNCS(LOAD)
    __eglMustCastToProperFunctionPointerType (*gpa)(const char *) = dlsym(egl, "eglGetProcAddress");
    r_eglGetCurrentDisplay = dlsym(egl, "eglGetCurrentDisplay");
    r_eglCreateSyncKHR = (void *)gpa("eglCreateSyncKHR");
    r_eglDestroySyncKHR = (void *)gpa("eglDestroySyncKHR");
    r_eglClientWaitSyncKHR = (void *)gpa("eglClientWaitSyncKHR");
    r_eglWaitSyncKHR = (void *)gpa("eglWaitSyncKHR");
    r_eglGetSyncAttribKHR = (void *)gpa("eglGetSyncAttribKHR");
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.snshim.trace", v);
    trace = atoi(v);
    v[0] = 0;
    __system_property_get("debug.snshim.nodiscard", v);
    nodiscard = atoi(v);
    __system_property_get("debug.snshim.dump", dump_match);
    __system_property_get("debug.snshim.dexpr", dexpr);
    LOGI("GLES3-on-GLES2 shim loaded%s", trace ? " (trace)" : "");
}

#define INIT() pthread_once(&once, load)

/* ---------------------------------------------------------------- objects */

typedef struct {
    void **v;
    GLuint cap;
} map_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void *map_get(map_t *m, GLuint id) { return id < m->cap ? m->v[id] : NULL; }

static void map_set(map_t *m, GLuint id, void *p)
{
    if (id >= m->cap) {
        GLuint n = m->cap ? m->cap : 64;
        while (n <= id)
            n *= 2;
        m->v = realloc(m->v, n * sizeof(void *));
        memset(m->v + m->cap, 0, (n - m->cap) * sizeof(void *));
        m->cap = n;
    }
    m->v[id] = p;
}

typedef struct {
    GLenum type;
    int nattr;
    sn_attr attr[SN_MAX_ATTR];
    int nblock;
    sn_block block[SN_MAX_BLOCKS];
    int nts;
    char ts[SN_MAX_TS][SN_NAME];
} shader_t;

typedef struct {
    GLuint sh[4];
    int nsh;
    int linked;
    int binary_failed;
    int nblock;
    sn_block block[SN_MAX_BLOCKS];
    GLint mloc[SN_MAX_BLOCKS][SN_MAX_MEMBERS];
    GLuint binding[SN_MAX_BLOCKS];
    GLuint last_buf[SN_MAX_BLOCKS];
    unsigned last_ver[SN_MAX_BLOCKS];
    int nts;
    GLint ts_loc[SN_MAX_TS], ts_sloc[SN_MAX_TS], ts_unit[SN_MAX_TS];
    GLfloat ts_last[SN_MAX_TS][2];
    char ts_name[SN_MAX_TS][SN_NAME];
} program_t;

typedef struct {
    unsigned char *data;
    size_t size;
    unsigned ver;
} buffer_t;

typedef struct {
    int w, h;
    GLint p[4]; /* applied min, mag, wrap_s, wrap_t */
} texture_t;

typedef struct {
    GLint p[4];
} sampler_t;

static map_t shaders, programs, buffers, textures, samplers;
static GLuint next_sampler = 1;

static const GLenum tex_pname[4] = { GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T };

static int pname_index(GLenum p)
{
    for (int i = 0; i < 4; i++)
        if (tex_pname[i] == p)
            return i;
    return -1;
}

/* ---------------------------------------------------------------- context state */

#define MAX_UNITS 16
#define MAX_ATTRIBS 16
#define MAX_UBO 16

typedef struct {
    GLuint buf;
    GLint size;
    GLenum type;
    GLboolean norm;
    GLsizei stride;
    const void *ptr;
    int enabled;
    GLuint divisor;
} attrib_t;

typedef struct {
    GLuint prog;
    GLuint active;
    GLuint tex2d[MAX_UNITS];
    GLuint sampler[MAX_UNITS];
    GLuint ubo[MAX_UBO];
    GLuint ubo_generic, pack_buf, unpack_buf, copy_r, copy_w;
    GLuint array_buf;
    GLuint draw_fb, read_fb;
    attrib_t attr[MAX_ATTRIBS];
    int any_divisor;
    GLuint xvbo;          /* streaming VBO for expanded instanced draws */
    void *xbuf;           /* CPU staging for it */
    size_t xcap;
    int *xidx;
    size_t xidx_cap;
    GLenum pending_err;
} tls_t;

static __thread tls_t T;

static GLuint *emulated_target(GLenum target)
{
    switch (target) {
    case GL_UNIFORM_BUFFER_: return &T.ubo_generic;
    case GL_PIXEL_PACK_BUFFER_: return &T.pack_buf;
    case GL_PIXEL_UNPACK_BUFFER_: return &T.unpack_buf;
    case GL_COPY_READ_BUFFER_: return &T.copy_r;
    case GL_COPY_WRITE_BUFFER_:
    case GL_TRANSFORM_FEEDBACK_BUFFER_: return &T.copy_w;
    default: return NULL;
    }
}

static void set_error(GLenum e)
{
    if (!T.pending_err)
        T.pending_err = e;
}

/* ---------------------------------------------------------------- draw-time state */

static void flush_ubo(program_t *p)
{
    for (int b = 0; b < p->nblock; b++) {
        GLuint bid = p->binding[b] < MAX_UBO ? T.ubo[p->binding[b]] : 0;
        buffer_t *buf = map_get(&buffers, bid);
        if (!buf || !buf->data)
            continue;
        if (p->last_buf[b] == bid && p->last_ver[b] == buf->ver)
            continue;
        p->last_buf[b] = bid;
        p->last_ver[b] = buf->ver;
        sn_block *blk = &p->block[b];
        for (int m = 0; m < blk->nmem; m++) {
            sn_member *mm = &blk->mem[m];
            GLint loc = p->mloc[b][m];
            if (loc < 0)
                continue;
            int n = mm->count;
            size_t need = (size_t)mm->offset + (size_t)(n - 1) * mm->stride + 4;
            if (need > buf->size)
                n = mm->stride ? (int)((buf->size - mm->offset) / mm->stride) : 0;
            if (n <= 0)
                continue;
            const unsigned char *d = buf->data + mm->offset;
            if (mm->packed) {
                int v = (mm->count + 3) / 4;
                GLfloat tmp[1024];
                if (v * 4 > 1024)
                    v = 256;
                memset(tmp, 0, sizeof(GLfloat) * v * 4);
                for (int k = 0; k < n && k < v * 4; k++)
                    memcpy(&tmp[k], d + (size_t)k * mm->stride, 4);
                r_glUniform4fv(loc, v, tmp);
                continue;
            }
            switch (mm->type) {
            case SN_T_VEC4: r_glUniform4fv(loc, n, (const GLfloat *)d); break;
            case SN_T_MAT4: r_glUniformMatrix4fv(loc, n, GL_FALSE, (const GLfloat *)d); break;
            default: {
                int comps = mm->type == SN_T_VEC2 ? 2 : mm->type == SN_T_VEC3 ? 3 : 1;
                GLfloat tmp[1024];
                if (n * comps > 1024)
                    n = 1024 / comps;
                for (int k = 0; k < n; k++)
                    memcpy(&tmp[k * comps], d + (size_t)k * (mm->count > 1 ? mm->stride : 0), comps * 4);
                if (mm->type == SN_T_INT) {
                    GLint it[1024];
                    memcpy(it, tmp, n * 4);
                    r_glUniform1iv(loc, n, it);
                } else if (comps == 1)
                    r_glUniform1fv(loc, n, tmp);
                else if (comps == 2)
                    r_glUniform2fv(loc, n, tmp);
                else
                    r_glUniform3fv(loc, n, tmp);
            }
            }
        }
    }
}

static void flush_texsize(program_t *p)
{
    for (int k = 0; k < p->nts; k++) {
        if (p->ts_loc[k] < 0)
            continue;
        GLint unit = p->ts_unit[k];
        texture_t *t = unit >= 0 && unit < MAX_UNITS ? map_get(&textures, T.tex2d[unit]) : NULL;
        if (!t || !t->w)
            continue;
        if (p->ts_last[k][0] != t->w || p->ts_last[k][1] != t->h) {
            p->ts_last[k][0] = t->w;
            p->ts_last[k][1] = t->h;
            r_glUniform2f(p->ts_loc[k], t->w, t->h);
        }
    }
}

static void flush_samplers(void)
{
    GLuint restore = 0;
    for (GLuint u = 0; u < MAX_UNITS; u++) {
        sampler_t *s = map_get(&samplers, T.sampler[u]);
        texture_t *t = s ? map_get(&textures, T.tex2d[u]) : NULL;
        if (!t)
            continue;
        for (int i = 0; i < 4; i++) {
            if (s->p[i] == 0 || t->p[i] == s->p[i])
                continue;
            restore = 1;
            r_glActiveTexture(GL_TEXTURE0 + u);
            r_glTexParameteri(GL_TEXTURE_2D, tex_pname[i], s->p[i]);
            t->p[i] = s->p[i];
        }
    }
    if (restore)
        r_glActiveTexture(GL_TEXTURE0 + T.active);
}

static void flush(void)
{
    pthread_mutex_lock(&lock);
    program_t *p = map_get(&programs, T.prog);
    if (p) {
        if (p->nblock)
            flush_ubo(p);
        if (p->nts)
            flush_texsize(p);
    }
    flush_samplers();
    pthread_mutex_unlock(&lock);
}

/* ---------------------------------------------------------------- strings / queries */

static char version_str[160];

EXPORT const GLubyte *glGetString(GLenum name)
{
    INIT();
    if (name == GL_VERSION) {
        if (!version_str[0]) {
            const char *v = (const char *)r_glGetString(GL_VERSION);
            snprintf(version_str, sizeof(version_str), "OpenGL ES 3.0 (snshim on %s)", v ? v : "GLES2");
        }
        return (const GLubyte *)version_str;
    }
    if (name == GL_SHADING_LANGUAGE_VERSION)
        return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
    return r_glGetString(name);
}

EXPORT void glGetIntegerv(GLenum pname, GLint *v)
{
    INIT();
    switch (pname) {
    case GL_MAJOR_VERSION_: *v = 3; return;
    case GL_MINOR_VERSION_: *v = 0; return;
    case GL_NUM_EXTENSIONS_: {
        const char *e = (const char *)r_glGetString(GL_EXTENSIONS);
        int n = 0;
        for (; e && *e; e++)
            if (*e == ' ')
                n++;
        *v = n;
        return;
    }
    case GL_MAX_UNIFORM_BUFFER_BINDINGS_: *v = MAX_UBO; return;
    case GL_MAX_UNIFORM_BLOCK_SIZE_: *v = 16384; return;
    case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT_: *v = 4; return;
    case GL_MAX_COMBINED_UNIFORM_BLOCKS_:
    case GL_MAX_FRAGMENT_UNIFORM_BLOCKS_:
    case GL_MAX_VERTEX_UNIFORM_BLOCKS_: *v = SN_MAX_BLOCKS; return;
    case GL_MAX_SAMPLES_: *v = 1; return;
    case GL_MAX_COLOR_ATTACHMENTS_:
    case GL_MAX_DRAW_BUFFERS_: *v = 1; return;
    case GL_MAX_3D_TEXTURE_SIZE_:
    case GL_MAX_ARRAY_TEXTURE_LAYERS_: *v = 0; return;
    case GL_SAMPLER_BINDING_: *v = T.sampler[T.active]; return;
    case GL_UNIFORM_BUFFER_BINDING_: *v = T.ubo_generic; return;
    case GL_PIXEL_PACK_BUFFER_BINDING_: *v = T.pack_buf; return;
    case GL_PIXEL_UNPACK_BUFFER_BINDING_: *v = T.unpack_buf; return;
    case GL_READ_FRAMEBUFFER_BINDING_: *v = T.read_fb; return;
    case GL_NUM_PROGRAM_BINARY_FORMATS_: *v = 0; return;
    default: r_glGetIntegerv(pname, v);
    }
}

EXPORT GLenum glGetError(void)
{
    INIT();
    if (T.pending_err) {
        GLenum e = T.pending_err;
        T.pending_err = 0;
        return e;
    }
    return r_glGetError();
}

/* ---------------------------------------------------------------- shaders / programs */

static void log_source(const char *what, const char *src)
{
    size_t n = strlen(src);
    for (size_t o = 0; o < n; o += 900)
        LOGE("%s[%zu]: %.900s", what, o / 900, src + o);
}

EXPORT GLuint glCreateShader(GLenum type)
{
    INIT();
    GLuint s = r_glCreateShader(type);
    if (s) {
        shader_t *sh = calloc(1, sizeof(*sh));
        sh->type = type;
        pthread_mutex_lock(&lock);
        free(map_get(&shaders, s));
        map_set(&shaders, s, sh);
        pthread_mutex_unlock(&lock);
    }
    return s;
}

EXPORT void glShaderSource(GLuint shader, GLsizei count, const GLchar *const *str, const GLint *len)
{
    INIT();
    size_t total = 0;
    for (GLsizei i = 0; i < count; i++)
        total += len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
    char *src = malloc(total + 1), *p = src;
    for (GLsizei i = 0; i < count; i++) {
        size_t l = len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]);
        memcpy(p, str[i], l);
        p += l;
    }
    *p = 0;
    if (nodiscard) { /* <0: strip all; N: strip only the Nth discard of each shader */
        int k = 0;
        size_t extra = strlen(dexpr) + 64;
        char *n = malloc(total + 1 + extra * 8), *o = n;
        for (const char *q = src; *q;) {
            if (!strncmp(q, "discard;", 8) && (nodiscard < 0 || ++k == nodiscard)) {
                if (dexpr[0] && strstr(src, "FragColor") && k < 8)
                    o += sprintf(o, "{ FragColor = %s; return; }", dexpr);
                else
                    o += sprintf(o, "{}");
                q += 8;
            } else
                *o++ = *q++;
        }
        *o = 0;
        free(src);
        src = n;
    }
    pthread_mutex_lock(&lock);
    shader_t *sh = map_get(&shaders, shader);
    GLenum type = sh ? sh->type : GL_FRAGMENT_SHADER;
    pthread_mutex_unlock(&lock);

    sn_xlate x;
    if (sn_translate(src, type == GL_FRAGMENT_SHADER, fs_highp, &x) < 0) {
        LOGE("translate failed: %s", x.err);
        log_source("src", src);
    }
    if (sh) {
        pthread_mutex_lock(&lock);
        sh->nattr = x.nattr;
        memcpy(sh->attr, x.attr, sizeof(x.attr));
        sh->nblock = x.nblock;
        memcpy(sh->block, x.block, sizeof(x.block));
        sh->nts = x.nts;
        memcpy(sh->ts, x.ts, sizeof(x.ts));
        pthread_mutex_unlock(&lock);
    }
    const GLchar *out = x.src;
    if (dump_match[0] && strstr(src, dump_match)) {
        LOGI("dump shader %u (%s)", shader, type == GL_FRAGMENT_SHADER ? "fs" : "vs");
        log_source("xl", x.src);
    }
    r_glShaderSource(shader, 1, &out, NULL);
    sn_xlate_free(&x);
    free(src);
}

EXPORT void glCompileShader(GLuint shader)
{
    INIT();
    r_glCompileShader(shader);
    GLint ok = 1;
    r_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024], *src;
        GLint n = 0;
        r_glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        LOGE("compile failed: %s", log);
        r_glGetShaderiv(shader, GL_SHADER_SOURCE_LENGTH, &n);
        if (n > 0 && (src = malloc(n))) {
            void (*gss)(GLuint, GLsizei, GLsizei *, GLchar *) = dlsym(gles2, "glGetShaderSource");
            if (gss) {
                gss(shader, n, NULL, src);
                log_source("translated", src);
            }
            free(src);
        }
    }
}

EXPORT void glDeleteShader(GLuint shader)
{
    INIT();
    r_glDeleteShader(shader);
}

EXPORT GLuint glCreateProgram(void)
{
    INIT();
    GLuint p = r_glCreateProgram();
    if (p) {
        program_t *pr = calloc(1, sizeof(*pr));
        pthread_mutex_lock(&lock);
        free(map_get(&programs, p));
        map_set(&programs, p, pr);
        pthread_mutex_unlock(&lock);
    }
    return p;
}

EXPORT void glDeleteProgram(GLuint p)
{
    INIT();
    r_glDeleteProgram(p);
    pthread_mutex_lock(&lock);
    free(map_get(&programs, p));
    map_set(&programs, p, NULL);
    pthread_mutex_unlock(&lock);
}

EXPORT void glAttachShader(GLuint p, GLuint s)
{
    INIT();
    r_glAttachShader(p, s);
    TRACE("AttachShader prog=%u shader=%u", p, s);
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr && pr->nsh < 4)
        pr->sh[pr->nsh++] = s;
    pthread_mutex_unlock(&lock);
}

EXPORT void glDetachShader(GLuint p, GLuint s)
{
    INIT();
    r_glDetachShader(p, s);
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr)
        for (int i = 0; i < pr->nsh; i++)
            if (pr->sh[i] == s) {
                pr->sh[i] = pr->sh[--pr->nsh];
                break;
            }
    pthread_mutex_unlock(&lock);
}

EXPORT void glLinkProgram(GLuint p)
{
    INIT();
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr) {
        pr->nblock = 0;
        pr->nts = 0;
        for (int i = 0; i < pr->nsh; i++) {
            shader_t *sh = map_get(&shaders, pr->sh[i]);
            if (!sh)
                continue;
            for (int a = 0; a < sh->nattr; a++)
                r_glBindAttribLocation(p, sh->attr[a].loc, sh->attr[a].name);
            for (int b = 0; b < sh->nblock; b++) {
                int dup = 0;
                for (int k = 0; k < pr->nblock; k++)
                    dup |= !strcmp(pr->block[k].name, sh->block[b].name);
                if (!dup && pr->nblock < SN_MAX_BLOCKS)
                    pr->block[pr->nblock++] = sh->block[b];
            }
            for (int t = 0; t < sh->nts && pr->nts < SN_MAX_TS; t++) {
                pr->ts_sloc[pr->nts] = -1;
                pr->ts_loc[pr->nts] = -1;
                pr->ts_unit[pr->nts] = 0;
                pr->ts_last[pr->nts][0] = pr->ts_last[pr->nts][1] = -1;
                memcpy(pr->ts_name[pr->nts], sh->ts[t], SN_NAME);
                pr->nts++;
            }
        }
        pr->binary_failed = 0;
    }
    pthread_mutex_unlock(&lock);

    r_glLinkProgram(p);

    GLint ok = 0;
    r_glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (trace) {
        GLint na = 0;
        r_glGetProgramiv(p, GL_ACTIVE_ATTRIBUTES, &na);
        char line[512];
        int o = snprintf(line, sizeof(line), "link %u ok=%d attrs:", p, ok);
        for (GLint i = 0; i < na && o < (int)sizeof(line) - 40; i++) {
            char nm[64];
            GLint sz;
            GLenum ty;
            r_glGetActiveAttrib(p, i, sizeof(nm), NULL, &sz, &ty, nm);
            o += snprintf(line + o, sizeof(line) - o, " %s@%d", nm, r_glGetAttribLocation(p, nm));
        }
        LOGI("%s", line);
    }
    if (!ok) {
        char log[1024];
        r_glGetProgramInfoLog(p, sizeof(log), NULL, log);
        LOGE("link %u failed: %s", p, log);
    }
    pthread_mutex_lock(&lock);
    pr = map_get(&programs, p);
    if (pr && ok) {
        pr->linked = 1;
        for (int b = 0; b < pr->nblock; b++) {
            pr->binding[b] = 0;
            pr->last_buf[b] = 0;
            for (int m = 0; m < pr->block[b].nmem; m++)
                pr->mloc[b][m] = r_glGetUniformLocation(p, pr->block[b].mem[m].glname);
        }
        for (int t = 0; t < pr->nts; t++) {
            char un[SN_NAME + 8];
            snprintf(un, sizeof(un), "_sn_ts_%s", pr->ts_name[t]);
            pr->ts_loc[t] = r_glGetUniformLocation(p, un);
            pr->ts_sloc[t] = r_glGetUniformLocation(p, pr->ts_name[t]);
        }
    }
    pthread_mutex_unlock(&lock);
}

EXPORT void glGetProgramiv(GLuint p, GLenum pname, GLint *v)
{
    INIT();
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    int nblock = pr ? pr->nblock : 0, failed = pr ? pr->binary_failed : 0;
    pthread_mutex_unlock(&lock);
    switch (pname) {
    case GL_ACTIVE_UNIFORM_BLOCKS_: *v = nblock; return;
    case GL_PROGRAM_BINARY_LENGTH_: *v = 0; return;
    case GL_LINK_STATUS:
        if (failed) {
            *v = GL_FALSE;
            return;
        }
        /* fallthrough */
    default: r_glGetProgramiv(p, pname, v);
    }
}

EXPORT void glGetProgramBinary(GLuint p, GLsizei bufSize, GLsizei *length, GLenum *fmt, void *binary)
{
    INIT();
    if (length)
        *length = 0;
    if (fmt)
        *fmt = 0;
}

EXPORT void glProgramBinary(GLuint p, GLenum fmt, const void *binary, GLsizei length)
{
    INIT();
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr)
        pr->binary_failed = 1;
    pthread_mutex_unlock(&lock);
}

EXPORT void glUseProgram(GLuint p)
{
    INIT();
    T.prog = p;
    r_glUseProgram(p);
}

EXPORT GLuint glGetUniformBlockIndex(GLuint p, const GLchar *name)
{
    INIT();
    GLuint r = GL_INVALID_INDEX_;
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr)
        for (int b = 0; b < pr->nblock; b++)
            if (!strcmp(pr->block[b].name, name))
                r = b;
    pthread_mutex_unlock(&lock);
    return r;
}

EXPORT void glUniformBlockBinding(GLuint p, GLuint index, GLuint binding)
{
    INIT();
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, p);
    if (pr && index < (GLuint)pr->nblock) {
        pr->binding[index] = binding;
        pr->last_buf[index] = 0;
    } else
        set_error(GL_INVALID_VALUE);
    pthread_mutex_unlock(&lock);
}

EXPORT void glUniform1i(GLint loc, GLint v)
{
    INIT();
    r_glUniform1i(loc, v);
    if (loc < 0)
        return;
    pthread_mutex_lock(&lock);
    program_t *pr = map_get(&programs, T.prog);
    if (pr)
        for (int t = 0; t < pr->nts; t++)
            if (pr->ts_sloc[t] == loc) {
                pr->ts_unit[t] = v;
                pr->ts_last[t][0] = -1;
            }
    pthread_mutex_unlock(&lock);
}

/* ---------------------------------------------------------------- buffers */

EXPORT void glBindBuffer(GLenum target, GLuint b)
{
    INIT();
    GLuint *slot = emulated_target(target);
    if (slot) {
        *slot = b;
        return;
    }
    TRACE("BindBuffer 0x%x %u", target, b);
    if (target == GL_ARRAY_BUFFER)
        T.array_buf = b;
    r_glBindBuffer(target, b);
}

EXPORT void glBindBufferBase(GLenum target, GLuint index, GLuint b)
{
    INIT();
    if (target != GL_UNIFORM_BUFFER_ || index >= MAX_UBO) {
        set_error(GL_INVALID_ENUM);
        return;
    }
    T.ubo[index] = b;
    T.ubo_generic = b;
}

static GLuint bound_buffer(GLenum target)
{
    GLuint *slot = emulated_target(target);
    if (slot)
        return *slot;
    if (target == GL_ARRAY_BUFFER)
        return T.array_buf;
    return 0;
}

EXPORT void glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    INIT();
    GLuint b = bound_buffer(target);
    if (!emulated_target(target))
        r_glBufferData(target, size, data, usage);
    if (!b)
        return;
    pthread_mutex_lock(&lock);
    buffer_t *buf = map_get(&buffers, b);
    if (!buf) {
        buf = calloc(1, sizeof(*buf));
        map_set(&buffers, b, buf);
    }
    if ((size_t)size != buf->size) {
        buf->data = realloc(buf->data, size ? size : 1);
        buf->size = size;
    }
    if (data && size)
        memcpy(buf->data, data, size);
    else if (size)
        memset(buf->data, 0, size);
    buf->ver++;
    pthread_mutex_unlock(&lock);
}

EXPORT void glDeleteBuffers(GLsizei n, const GLuint *ids)
{
    INIT();
    r_glDeleteBuffers(n, ids);
    pthread_mutex_lock(&lock);
    for (GLsizei i = 0; i < n; i++) {
        buffer_t *b = map_get(&buffers, ids[i]);
        if (b) {
            free(b->data);
            free(b);
            map_set(&buffers, ids[i], NULL);
        }
        for (int k = 0; k < MAX_UBO; k++)
            if (T.ubo[k] == ids[i])
                T.ubo[k] = 0;
        if (T.array_buf == ids[i])
            T.array_buf = 0;
    }
    pthread_mutex_unlock(&lock);
}

/* ---------------------------------------------------------------- textures / samplers */

static void map_format(GLint *ifmt, GLenum *fmt, GLenum *type)
{
    if (type && *type == GL_HALF_FLOAT_)
        *type = GL_HALF_FLOAT_OES_;
    switch (ifmt ? *ifmt : 0) {
    case GL_RGBA8_: *ifmt = GL_RGBA; break;
    case GL_RGB8_: *ifmt = GL_RGB; break;
    case GL_RGB565_: *ifmt = GL_RGB; break;
    case GL_RGBA4_: *ifmt = GL_RGBA; break;
    case GL_R8_: *ifmt = GL_RED_; break;
    case GL_RG8_: *ifmt = GL_RG_; break;
    case GL_R16F_: *ifmt = GL_RED_; break;
    case GL_RG16F_: *ifmt = GL_RG_; break;
    case GL_RGBA16F_: *ifmt = GL_RGBA; break;
    case GL_RGB16F_: *ifmt = GL_RGB; break;
    case GL_SRGB8_ALPHA8_: *ifmt = GL_SRGB_ALPHA_; break;
    case GL_DEPTH_COMPONENT16_:
    case GL_DEPTH_COMPONENT24_: *ifmt = GL_DEPTH_COMPONENT; break;
    case GL_DEPTH24_STENCIL8_: *ifmt = GL_DEPTH_STENCIL_; break;
    }
    if (fmt && *fmt == GL_SRGB_ALPHA_ && ifmt)
        *ifmt = GL_SRGB_ALPHA_;
}

EXPORT void glActiveTexture(GLenum unit)
{
    INIT();
    GLuint u = unit - GL_TEXTURE0;
    if (u < MAX_UNITS)
        T.active = u;
    r_glActiveTexture(unit);
}

EXPORT void glBindTexture(GLenum target, GLuint t)
{
    INIT();
    if (target == GL_TEXTURE_2D)
        T.tex2d[T.active] = t;
    r_glBindTexture(target, t);
}

static texture_t *cur_tex(GLenum target)
{
    if (target != GL_TEXTURE_2D)
        return NULL;
    GLuint id = T.tex2d[T.active];
    if (!id)
        return NULL;
    texture_t *t = map_get(&textures, id);
    if (!t) {
        t = calloc(1, sizeof(*t));
        map_set(&textures, id, t);
    }
    return t;
}

EXPORT void glTexImage2D(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt,
                         GLenum type, const void *data)
{
    INIT();
    GLint oi = ifmt;
    GLenum of = fmt, ot = type;
    map_format(&ifmt, &fmt, &type);
    r_glTexImage2D(target, level, ifmt, w, h, border, fmt, type, data);
    TRACE("TexImage2D tex=%u l=%d %dx%d ifmt 0x%x->0x%x fmt 0x%x->0x%x type 0x%x->0x%x data=%p", T.tex2d[T.active],
          level, w, h, oi, ifmt, of, fmt, ot, type, data);
    check("glTexImage2D");
    if (level == 0) {
        pthread_mutex_lock(&lock);
        texture_t *t = cur_tex(target);
        if (t) {
            t->w = w;
            t->h = h;
        }
        pthread_mutex_unlock(&lock);
    }
}

EXPORT void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt,
                            GLenum type, const void *data)
{
    INIT();
    GLenum of = fmt;
    map_format(NULL, &fmt, &type);
    r_glTexSubImage2D(target, level, x, y, w, h, fmt, type, data);
    TRACE("TexSubImage2D tex=%u %d,%d %dx%d fmt 0x%x->0x%x type 0x%x", T.tex2d[T.active], x, y, w, h, of, fmt, type);
    check("glTexSubImage2D");
}

static void with_read_fb(int on)
{
    if (T.read_fb != T.draw_fb)
        r_glBindFramebuffer(GL_FRAMEBUFFER, on ? T.read_fb : T.draw_fb);
}

EXPORT void glCopyTexImage2D(GLenum target, GLint level, GLenum ifmt, GLint x, GLint y, GLsizei w, GLsizei h,
                             GLint border)
{
    INIT();
    GLint f = ifmt;
    map_format(&f, NULL, NULL);
    with_read_fb(1);
    r_glCopyTexImage2D(target, level, f, x, y, w, h, border);
    with_read_fb(0);
    if (level == 0) {
        pthread_mutex_lock(&lock);
        texture_t *t = cur_tex(target);
        if (t) {
            t->w = w;
            t->h = h;
        }
        pthread_mutex_unlock(&lock);
    }
}

EXPORT void glCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w,
                                GLsizei h)
{
    INIT();
    with_read_fb(1);
    r_glCopyTexSubImage2D(target, level, xo, yo, x, y, w, h);
    with_read_fb(0);
}

EXPORT void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *data)
{
    INIT();
    if (T.pack_buf) {
        LOGW("glReadPixels into pixel pack buffer is not supported");
        set_error(GL_INVALID_OPERATION);
        return;
    }
    with_read_fb(1);
    r_glReadPixels(x, y, w, h, fmt, type, data);
    with_read_fb(0);
}

EXPORT void glTexParameteri(GLenum target, GLenum pname, GLint v)
{
    INIT();
    switch (pname) {
    case GL_TEXTURE_BASE_LEVEL_:
    case GL_TEXTURE_MIN_LOD_:
    case GL_TEXTURE_MAX_LOD_:
    case GL_TEXTURE_WRAP_R_:
    case GL_TEXTURE_COMPARE_MODE_:
    case GL_TEXTURE_COMPARE_FUNC_: return;
    }
    if (pname >= GL_TEXTURE_SWIZZLE_R_ && pname <= GL_TEXTURE_SWIZZLE_A_) {
        static int warned;
        if (!warned++)
            LOGW("texture swizzle is not available on GLES2");
        return;
    }
    r_glTexParameteri(target, pname, v);
    TRACE("TexParameteri tex=%u 0x%x=0x%x", T.tex2d[T.active], pname, v);
    check("glTexParameteri");
    int i = pname_index(pname);
    if (i >= 0) {
        pthread_mutex_lock(&lock);
        texture_t *t = cur_tex(target);
        if (t)
            t->p[i] = v;
        pthread_mutex_unlock(&lock);
    }
}

EXPORT void glDeleteTextures(GLsizei n, const GLuint *ids)
{
    INIT();
    r_glDeleteTextures(n, ids);
    pthread_mutex_lock(&lock);
    for (GLsizei i = 0; i < n; i++) {
        free(map_get(&textures, ids[i]));
        map_set(&textures, ids[i], NULL);
        for (int u = 0; u < MAX_UNITS; u++)
            if (T.tex2d[u] == ids[i])
                T.tex2d[u] = 0;
    }
    pthread_mutex_unlock(&lock);
}

EXPORT void glTexImage3D(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLsizei d, GLint border,
                         GLenum fmt, GLenum type, const void *data)
{
    INIT();
    static int warned;
    if (!warned++)
        LOGW("glTexImage3D(target=0x%x %dx%dx%d) has no GLES2 equivalent", target, w, h, d);
    set_error(GL_INVALID_OPERATION);
}

EXPORT void glGenSamplers(GLsizei n, GLuint *ids)
{
    INIT();
    pthread_mutex_lock(&lock);
    for (GLsizei i = 0; i < n; i++) {
        ids[i] = next_sampler++;
        map_set(&samplers, ids[i], calloc(1, sizeof(sampler_t)));
    }
    pthread_mutex_unlock(&lock);
}

EXPORT void glDeleteSamplers(GLsizei n, const GLuint *ids)
{
    INIT();
    pthread_mutex_lock(&lock);
    for (GLsizei i = 0; i < n; i++) {
        free(map_get(&samplers, ids[i]));
        map_set(&samplers, ids[i], NULL);
        for (int u = 0; u < MAX_UNITS; u++)
            if (T.sampler[u] == ids[i])
                T.sampler[u] = 0;
    }
    pthread_mutex_unlock(&lock);
}

EXPORT GLboolean glIsSampler(GLuint id)
{
    INIT();
    pthread_mutex_lock(&lock);
    GLboolean r = map_get(&samplers, id) != NULL;
    pthread_mutex_unlock(&lock);
    return r;
}

EXPORT void glSamplerParameteri(GLuint id, GLenum pname, GLint v)
{
    INIT();
    int i = pname_index(pname);
    if (i < 0)
        return;
    pthread_mutex_lock(&lock);
    sampler_t *s = map_get(&samplers, id);
    if (s)
        s->p[i] = v;
    pthread_mutex_unlock(&lock);
}

EXPORT void glBindSampler(GLuint unit, GLuint id)
{
    INIT();
    if (unit < MAX_UNITS)
        T.sampler[unit] = id;
}

/* ---------------------------------------------------------------- framebuffers */

EXPORT void glBindFramebuffer(GLenum target, GLuint fb)
{
    INIT();
    if (target == GL_READ_FRAMEBUFFER_) {
        T.read_fb = fb;
        return;
    }
    T.draw_fb = fb;
    if (target == GL_FRAMEBUFFER)
        T.read_fb = fb;
    r_glBindFramebuffer(GL_FRAMEBUFFER, fb);
}

static GLenum fb_target(GLenum target, int *swapped)
{
    *swapped = 0;
    if (target == GL_READ_FRAMEBUFFER_) {
        if (T.read_fb != T.draw_fb) {
            r_glBindFramebuffer(GL_FRAMEBUFFER, T.read_fb);
            *swapped = 1;
        }
    }
    return GL_FRAMEBUFFER;
}

EXPORT GLenum glCheckFramebufferStatus(GLenum target)
{
    INIT();
    int sw;
    GLenum r = r_glCheckFramebufferStatus(fb_target(target, &sw));
    if (sw)
        r_glBindFramebuffer(GL_FRAMEBUFFER, T.draw_fb);
    return r;
}

EXPORT void glFramebufferTexture2D(GLenum target, GLenum att, GLenum tt, GLuint tex, GLint level)
{
    INIT();
    int sw;
    GLenum t = fb_target(target, &sw);
    if (att == GL_DEPTH_STENCIL_ATTACHMENT_) {
        r_glFramebufferTexture2D(t, GL_DEPTH_ATTACHMENT, tt, tex, level);
        r_glFramebufferTexture2D(t, GL_STENCIL_ATTACHMENT, tt, tex, level);
    } else
        r_glFramebufferTexture2D(t, att, tt, tex, level);
    if (sw)
        r_glBindFramebuffer(GL_FRAMEBUFFER, T.draw_fb);
}

EXPORT void glFramebufferRenderbuffer(GLenum target, GLenum att, GLenum rt, GLuint rb)
{
    INIT();
    int sw;
    GLenum t = fb_target(target, &sw);
    if (att == GL_DEPTH_STENCIL_ATTACHMENT_) {
        r_glFramebufferRenderbuffer(t, GL_DEPTH_ATTACHMENT, rt, rb);
        r_glFramebufferRenderbuffer(t, GL_STENCIL_ATTACHMENT, rt, rb);
    } else
        r_glFramebufferRenderbuffer(t, att, rt, rb);
    if (sw)
        r_glBindFramebuffer(GL_FRAMEBUFFER, T.draw_fb);
}

EXPORT void glDeleteFramebuffers(GLsizei n, const GLuint *ids)
{
    INIT();
    for (GLsizei i = 0; i < n; i++) {
        if (T.draw_fb == ids[i])
            T.draw_fb = 0;
        if (T.read_fb == ids[i])
            T.read_fb = 0;
    }
    r_glDeleteFramebuffers(n, ids);
}

EXPORT void glRenderbufferStorage(GLenum target, GLenum ifmt, GLsizei w, GLsizei h)
{
    INIT();
    if (ifmt == GL_RGBA8_ || ifmt == GL_RGB8_ || ifmt == GL_DEPTH24_STENCIL8_ || ifmt == GL_DEPTH_COMPONENT24_)
        r_glRenderbufferStorage(target, ifmt, w, h);
    else {
        GLint f = ifmt;
        map_format(&f, NULL, NULL);
        r_glRenderbufferStorage(target, f == GL_RGBA ? GL_RGBA4 : (GLenum)f, w, h);
    }
}

EXPORT void glInvalidateFramebuffer(GLenum target, GLsizei n, const GLenum *att)
{
    INIT();
    if (!r_glDiscardFramebufferEXT)
        return;
    GLenum a[8];
    int k = 0;
    for (GLsizei i = 0; i < n && k < 7; i++)
        if (att[i] == GL_DEPTH_STENCIL_ATTACHMENT_) {
            a[k++] = GL_DEPTH_ATTACHMENT;
            a[k++] = GL_STENCIL_ATTACHMENT;
        } else
            a[k++] = att[i];
    int sw;
    GLenum t = fb_target(target, &sw);
    r_glDiscardFramebufferEXT(t, k, a);
    if (sw)
        r_glBindFramebuffer(GL_FRAMEBUFFER, T.draw_fb);
}

/* ---------------------------------------------------------------- vertex arrays / draws */

EXPORT void glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr)
{
    INIT();
    if (i < MAX_ATTRIBS) {
        attrib_t *a = &T.attr[i];
        a->buf = T.array_buf;
        a->size = size;
        a->type = type;
        a->norm = norm;
        a->stride = stride;
        a->ptr = ptr;
    }
    r_glVertexAttribPointer(i, size, type, norm, stride, ptr);
}

EXPORT void glEnableVertexAttribArray(GLuint i)
{
    INIT();
    if (i < MAX_ATTRIBS)
        T.attr[i].enabled = 1;
    r_glEnableVertexAttribArray(i);
}

EXPORT void glDisableVertexAttribArray(GLuint i)
{
    INIT();
    if (i < MAX_ATTRIBS)
        T.attr[i].enabled = 0;
    r_glDisableVertexAttribArray(i);
}

EXPORT void glVertexAttribDivisor(GLuint i, GLuint d)
{
    INIT();
    if (i >= MAX_ATTRIBS)
        return;
    T.attr[i].divisor = d;
    T.any_divisor = 0;
    for (int k = 0; k < MAX_ATTRIBS; k++)
        T.any_divisor |= T.attr[k].divisor != 0;
}

EXPORT void glGetVertexAttribiv(GLuint i, GLenum pname, GLint *v)
{
    INIT();
    if (pname == GL_VERTEX_ATTRIB_ARRAY_DIVISOR_) {
        *v = i < MAX_ATTRIBS ? (GLint)T.attr[i].divisor : 0;
        return;
    }
    r_glGetVertexAttribiv(i, pname, v);
}

static int type_size(GLenum t)
{
    switch (t) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
    case GL_HALF_FLOAT_: return 2;
    default: return 4;
    }
}

static float fetch_comp(const unsigned char *p, GLenum t, int norm)
{
    switch (t) {
    case GL_UNSIGNED_BYTE: return norm ? p[0] / 255.f : p[0];
    case GL_BYTE: return norm ? (signed char)p[0] / 127.f : (signed char)p[0];
    case GL_UNSIGNED_SHORT: {
        uint16_t v;
        memcpy(&v, p, 2);
        return norm ? v / 65535.f : v;
    }
    case GL_SHORT: {
        int16_t v;
        memcpy(&v, p, 2);
        return norm ? v / 32767.f : v;
    }
    case GL_FIXED: {
        int32_t v;
        memcpy(&v, p, 4);
        return v / 65536.f;
    }
    default: {
        float v;
        memcpy(&v, p, 4);
        return v;
    }
    }
}

/* Source pointer and readable length of an attribute's array. */
static const unsigned char *attr_src(const attrib_t *a, size_t *limit)
{
    *limit = (size_t)-1;
    if (!a->buf)
        return a->ptr;
    buffer_t *b = map_get(&buffers, a->buf);
    if (!b || !b->data || (uintptr_t)a->ptr > b->size)
        return NULL;
    *limit = b->size - (uintptr_t)a->ptr;
    return b->data + (uintptr_t)a->ptr;
}

/*
 * Instanced array draws are expanded on the CPU into one non-instanced draw: every
 * enabled attribute (per-vertex or per-instance) is converted to float and written
 * to a streaming VBO, strips and fans become triangle lists. One draw call instead of
 * one per instance, and no constant vertex attributes (unreliable on lima).
 * Returns 0 when the mode cannot be expanded.
 */
static int draw_expanded(GLenum mode, GLint first, GLsizei count, GLsizei n)
{
    GLenum omode = mode;
    size_t m;
    switch (mode) {
    case GL_POINTS:
    case GL_LINES:
    case GL_TRIANGLES: m = (size_t)count; break;
    case GL_TRIANGLE_STRIP:
    case GL_TRIANGLE_FAN:
        m = count >= 3 ? (size_t)(count - 2) * 3 : 0;
        omode = GL_TRIANGLES;
        break;
    default: return 0;
    }
    if (!m || n <= 0)
        return 1;
    if (T.xidx_cap < m) {
        T.xidx = realloc(T.xidx, m * sizeof(int));
        T.xidx_cap = m;
    }
    int *idx = T.xidx;
    if (mode == GL_TRIANGLE_STRIP)
        for (GLsizei i = 0; i + 2 < count; i++) {
            idx[i * 3 + 0] = (i & 1) ? i + 1 : i;
            idx[i * 3 + 1] = (i & 1) ? i : i + 1;
            idx[i * 3 + 2] = i + 2;
        }
    else if (mode == GL_TRIANGLE_FAN)
        for (GLsizei i = 0; i + 2 < count; i++) {
            idx[i * 3 + 0] = 0;
            idx[i * 3 + 1] = i + 1;
            idx[i * 3 + 2] = i + 2;
        }
    else
        for (size_t i = 0; i < m; i++)
            idx[i] = (int)i;

    int list[MAX_ATTRIBS], nl = 0;
    size_t off[MAX_ATTRIBS], vstride = 0;
    for (int i = 0; i < MAX_ATTRIBS; i++)
        if (T.attr[i].enabled) {
            list[nl++] = i;
            off[i] = vstride;
            vstride += (size_t)(T.attr[i].size > 4 ? 4 : T.attr[i].size) * sizeof(GLfloat);
        }
    if (!nl)
        return 0;
    size_t total = m * (size_t)n, bytes = total * vstride;
    if (T.xcap < bytes) {
        free(T.xbuf);
        T.xbuf = malloc(bytes);
        T.xcap = T.xbuf ? bytes : 0;
        if (!T.xbuf)
            return 0;
    }

    pthread_mutex_lock(&lock);
    for (int k = 0; k < nl; k++) {
        const attrib_t *a = &T.attr[list[k]];
        int comps = a->size > 4 ? 4 : a->size, es = type_size(a->type);
        size_t lim, sstride = a->stride ? (size_t)a->stride : (size_t)(es * a->size), need = (size_t)es * comps;
        const unsigned char *base = attr_src(a, &lim);
        unsigned char *dst = (unsigned char *)T.xbuf + off[list[k]];
        for (GLsizei inst = 0; inst < n; inst++)
            for (size_t j = 0; j < m; j++, dst += vstride) {
                size_t e = a->divisor ? (size_t)(inst / a->divisor) : (size_t)(first + idx[j]);
                size_t o = e * sstride;
                GLfloat *f = (GLfloat *)dst;
                if (base && o + need <= lim)
                    for (int c = 0; c < comps; c++)
                        f[c] = fetch_comp(base + o + (size_t)c * es, a->type, a->norm);
                else
                    for (int c = 0; c < comps; c++)
                        f[c] = 0;
            }
    }
    pthread_mutex_unlock(&lock);

    if (!T.xvbo)
        r_glGenBuffers(1, &T.xvbo);
    r_glBindBuffer(GL_ARRAY_BUFFER, T.xvbo);
    r_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, T.xbuf, GL_STREAM_DRAW);
    for (int k = 0; k < nl; k++) {
        int i = list[k];
        r_glVertexAttribPointer(i, T.attr[i].size > 4 ? 4 : T.attr[i].size, GL_FLOAT, GL_FALSE, (GLsizei)vstride,
                                (const void *)off[i]);
    }
    r_glDrawArrays(omode, 0, (GLsizei)total);
    for (int k = 0; k < nl; k++) {
        const attrib_t *a = &T.attr[list[k]];
        r_glBindBuffer(GL_ARRAY_BUFFER, a->buf);
        r_glVertexAttribPointer(list[k], a->size, a->type, a->norm, a->stride, a->ptr);
    }
    r_glBindBuffer(GL_ARRAY_BUFFER, T.array_buf);
    return 1;
}

/* Fallback for indexed draws: attributes with a divisor become constant attributes. */
static void draw_instanced(GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices, GLsizei n)
{
    pthread_mutex_lock(&lock);
    if (trace) {
        LOGI("instanced n=%d count=%d", n, count);
        for (int i = 0; i < MAX_ATTRIBS; i++)
            if (T.attr[i].enabled && !T.attr[i].divisor) {
                LOGI("  vtx attr %d buf=%u size=%d type=0x%x stride=%d ptr=%p", i, T.attr[i].buf, T.attr[i].size,
                     T.attr[i].type, T.attr[i].stride, T.attr[i].ptr);
                size_t lim;
                const unsigned char *b = attr_src(&T.attr[i], &lim);
                for (int v = 0; b && v < count && v < 6; v++) {
                    const attrib_t *a = &T.attr[i];
                    size_t st = a->stride ? (size_t)a->stride : (size_t)(type_size(a->type) * a->size);
                    if ((size_t)(first + v) * st + 16 > lim)
                        break;
                    const GLfloat *f = (const GLfloat *)(b + (size_t)(first + v) * st);
                    LOGI("    v%d = %g %g %g %g", v, f[0], f[1], f[2], f[3]);
                }
            }
    }
    if (!indices && !itype) {
        pthread_mutex_unlock(&lock);
        if (draw_expanded(mode, first, count, n))
            return;
        pthread_mutex_lock(&lock);
    }
    for (GLsizei inst = 0; inst < n; inst++) {
        for (int i = 0; i < MAX_ATTRIBS; i++) {
            attrib_t *a = &T.attr[i];
            if (!a->enabled || !a->divisor)
                continue;
            const unsigned char *base;
            size_t limit = (size_t)-1;
            if (a->buf) {
                buffer_t *b = map_get(&buffers, a->buf);
                if (!b || !b->data)
                    continue;
                base = b->data + (uintptr_t)a->ptr;
                limit = b->size - (uintptr_t)a->ptr;
            } else
                base = a->ptr;
            int es = type_size(a->type);
            size_t stride = a->stride ? (size_t)a->stride : (size_t)(es * a->size);
            size_t off = (size_t)(inst / a->divisor) * stride;
            GLfloat v[4] = { 0, 0, 0, 1 };
            if (off + (size_t)es * a->size <= limit)
                for (int c = 0; c < a->size && c < 4; c++)
                    v[c] = fetch_comp(base + off + c * es, a->type, a->norm);
            r_glDisableVertexAttribArray(i);
            r_glVertexAttrib4fv(i, v);
            if (trace && inst < 2)
                LOGI("  inst %d attr %d div=%u buf=%u size=%d type=0x%x stride=%d ptr=%p = %g %g %g %g", inst, i,
                     a->divisor, a->buf, a->size, a->type, a->stride, a->ptr, v[0], v[1], v[2], v[3]);
        }
        if (indices || itype)
            r_glDrawElements(mode, count, itype, indices);
        else
            r_glDrawArrays(mode, first, count);
    }
    for (int i = 0; i < MAX_ATTRIBS; i++)
        if (T.attr[i].enabled && T.attr[i].divisor)
            r_glEnableVertexAttribArray(i);
    pthread_mutex_unlock(&lock);
}

static void trace_draw(const char *what, GLenum mode, GLsizei count)
{
    if (!trace)
        return;
    GLint fb = 0;
    r_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    LOGI("%s mode=%u count=%d prog=%u fb=%d tex0=%u tex1=%u smp0=%u smp1=%u", what, mode, count, T.prog, fb,
         T.tex2d[0], T.tex2d[1], T.sampler[0], T.sampler[1]);
    check(what);
}

/* trace only: how many pixels of the current viewport have alpha, and their colour range */
static void probe_target(const char *what)
{
    GLint vp[4];
    r_glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0 || vp[2] > 4096 || vp[3] > 4096)
        return;
    unsigned char *px = malloc((size_t)vp[2] * vp[3] * 4);
    if (!px)
        return;
    r_glReadPixels(vp[0], vp[1], vp[2], vp[3], GL_RGBA, GL_UNSIGNED_BYTE, px);
    long n = 0;
    int maxa = 0, r = 0, g = 0, b = 0;
    for (long i = 0; i < (long)vp[2] * vp[3]; i++)
        if (px[i * 4 + 3]) {
            n++;
            if (px[i * 4 + 3] > maxa) {
                maxa = px[i * 4 + 3];
                r = px[i * 4];
                g = px[i * 4 + 1];
                b = px[i * 4 + 2];
            }
        }
    free(px);
    LOGI("%s: viewport %dx%d, %ld pixels with alpha, max alpha %d (rgb %d,%d,%d)", what, vp[2], vp[3], n, maxa, r, g,
         b);
    check("probe");
}

EXPORT void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    INIT();
    flush();
    if (T.any_divisor)
        draw_instanced(mode, first, count, 0, NULL, 1);
    else
        r_glDrawArrays(mode, first, count);
    trace_draw("DrawArrays", mode, count);
}

EXPORT void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *idx)
{
    INIT();
    flush();
    if (T.any_divisor)
        draw_instanced(mode, 0, count, type, idx, 1);
    else
        r_glDrawElements(mode, count, type, idx);
    trace_draw("DrawElements", mode, count);
}

EXPORT void glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei n)
{
    INIT();
    flush();
    draw_instanced(mode, first, count, 0, NULL, n);
    trace_draw("DrawArraysInstanced", mode, count);
    if (trace)
        probe_target("after instanced");
}

EXPORT void glClear(GLbitfield m)
{
    INIT();
    r_glClear(m);
}

/* ---------------------------------------------------------------- sync (EGL fences) */

typedef struct {
    EGLDisplay dpy;
    EGLSyncKHR s;
} sync_t;

EXPORT GLsync glFenceSync(GLenum cond, GLbitfield flags)
{
    INIT();
    EGLDisplay d = r_eglGetCurrentDisplay();
    if (!r_eglCreateSyncKHR || d == EGL_NO_DISPLAY) {
        r_glFinish();
        sync_t *s = calloc(1, sizeof(*s));
        return (GLsync)s;
    }
    sync_t *s = calloc(1, sizeof(*s));
    s->dpy = d;
    s->s = r_eglCreateSyncKHR(d, EGL_SYNC_FENCE_KHR, NULL);
    if (s->s == EGL_NO_SYNC_KHR)
        r_glFinish();
    return (GLsync)s;
}

EXPORT void glDeleteSync(GLsync sync)
{
    INIT();
    sync_t *s = (sync_t *)sync;
    if (!s)
        return;
    if (s->s != EGL_NO_SYNC_KHR && r_eglDestroySyncKHR)
        r_eglDestroySyncKHR(s->dpy, s->s);
    free(s);
}

EXPORT GLenum glClientWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout)
{
    INIT();
    sync_t *s = (sync_t *)sync;
    if (!s)
        return GL_WAIT_FAILED_;
    if (s->s == EGL_NO_SYNC_KHR)
        return GL_ALREADY_SIGNALED_;
    EGLint r = r_eglClientWaitSyncKHR(s->dpy, s->s,
                                      (flags & GL_SYNC_FLUSH_COMMANDS_BIT_) ? EGL_SYNC_FLUSH_COMMANDS_BIT_KHR : 0,
                                      (EGLTimeKHR)timeout);
    if (r == EGL_CONDITION_SATISFIED_KHR)
        return GL_CONDITION_SATISFIED_;
    if (r == EGL_TIMEOUT_EXPIRED_KHR)
        return GL_TIMEOUT_EXPIRED_;
    return GL_WAIT_FAILED_;
}

EXPORT void glWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout)
{
    INIT();
    sync_t *s = (sync_t *)sync;
    if (!s || s->s == EGL_NO_SYNC_KHR)
        return;
    if (r_eglWaitSyncKHR)
        r_eglWaitSyncKHR(s->dpy, s->s, 0);
    else
        r_eglClientWaitSyncKHR(s->dpy, s->s, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, EGL_FOREVER_KHR);
}

EXPORT void glGetSynciv(GLsync sync, GLenum pname, GLsizei bufSize, GLsizei *length, GLint *values)
{
    INIT();
    sync_t *s = (sync_t *)sync;
    GLint v = 0;
    switch (pname) {
    case GL_OBJECT_TYPE_: v = GL_SYNC_FENCE_; break;
    case GL_SYNC_CONDITION_: v = GL_SYNC_GPU_COMMANDS_COMPLETE_; break;
    case GL_SYNC_FLAGS_: v = 0; break;
    case GL_SYNC_STATUS_: {
        EGLint st = EGL_SIGNALED_KHR;
        if (s && s->s != EGL_NO_SYNC_KHR && r_eglGetSyncAttribKHR)
            r_eglGetSyncAttribKHR(s->dpy, s->s, EGL_SYNC_STATUS_KHR, &st);
        v = st == EGL_SIGNALED_KHR ? GL_SIGNALED_ : GL_UNSIGNALED_;
        break;
    }
    }
    if (bufSize > 0 && values)
        values[0] = v;
    if (length)
        *length = 1;
}

/* ---------------------------------------------------------------- plain forwards */

#define FWD_V(name, params, args) \
    EXPORT void name params       \
    {                             \
        INIT();                   \
        r_##name args;            \
    }
#define FWD_R(ret, name, params, args) \
    EXPORT ret name params             \
    {                                  \
        INIT();                        \
        return r_##name args;          \
    }

FWD_V(glBindAttribLocation, (GLuint p, GLuint i, const GLchar *n), (p, i, n))
FWD_V(glBindRenderbuffer, (GLenum t, GLuint r), (t, r))
FWD_V(glBlendEquationSeparate, (GLenum a, GLenum b), (a, b))
FWD_V(glBlendFunc, (GLenum a, GLenum b), (a, b))
FWD_V(glBlendFuncSeparate, (GLenum a, GLenum b, GLenum c, GLenum d), (a, b, c, d))
FWD_V(glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a), (r, g, b, a))
FWD_V(glClearDepthf, (GLfloat d), (d))
FWD_V(glClearStencil, (GLint s), (s))
FWD_V(glColorMask, (GLboolean r, GLboolean g, GLboolean b, GLboolean a), (r, g, b, a))
FWD_V(glDeleteRenderbuffers, (GLsizei n, const GLuint *r), (n, r))
FWD_V(glDepthFunc, (GLenum f), (f))
FWD_V(glDepthMask, (GLboolean m), (m))
FWD_V(glDisable, (GLenum c), (c))
FWD_V(glEnable, (GLenum c), (c))
FWD_V(glFinish, (void), ())
FWD_V(glFlush, (void), ())
FWD_V(glGenBuffers, (GLsizei n, GLuint *b), (n, b))
FWD_V(glGenFramebuffers, (GLsizei n, GLuint *b), (n, b))
FWD_V(glGenRenderbuffers, (GLsizei n, GLuint *b), (n, b))
FWD_V(glGenTextures, (GLsizei n, GLuint *b), (n, b))
FWD_V(glGetActiveUniform, (GLuint p, GLuint i, GLsizei b, GLsizei *l, GLint *s, GLenum *t, GLchar *n),
      (p, i, b, l, s, t, n))
FWD_V(glGetBooleanv, (GLenum p, GLboolean *v), (p, v))
FWD_V(glGetProgramInfoLog, (GLuint p, GLsizei b, GLsizei *l, GLchar *s), (p, b, l, s))
FWD_V(glGetShaderInfoLog, (GLuint p, GLsizei b, GLsizei *l, GLchar *s), (p, b, l, s))
FWD_V(glGetShaderiv, (GLuint s, GLenum p, GLint *v), (s, p, v))
FWD_R(GLint, glGetUniformLocation, (GLuint p, const GLchar *n), (p, n))
FWD_V(glGetVertexAttribPointerv, (GLuint i, GLenum p, void **v), (i, p, v))
FWD_R(GLboolean, glIsTexture, (GLuint t), (t))
FWD_V(glPixelStorei, (GLenum p, GLint v), (p, v))
FWD_V(glScissor, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h))
FWD_V(glStencilFunc, (GLenum f, GLint r, GLuint m), (f, r, m))
FWD_V(glStencilMask, (GLuint m), (m))
FWD_V(glStencilOpSeparate, (GLenum a, GLenum b, GLenum c, GLenum d), (a, b, c, d))
FWD_V(glUniform1f, (GLint l, GLfloat v), (l, v))
FWD_V(glUniform2fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWD_V(glUniform3fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWD_V(glUniform4fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWD_V(glUniformMatrix4fv, (GLint l, GLsizei n, GLboolean t, const GLfloat *v), (l, n, t, v))
FWD_V(glViewport, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h))

/* Lookup for eglGetProcAddress in libSNE.so. */
EXPORT void *snshim_proc(const char *name)
{
    INIT();
    void *self = dlopen("libsnshim.so", RTLD_NOW | RTLD_NOLOAD);
    void *f = self ? dlsym(self, name) : NULL;
    if (self)
        dlclose(self);
    return f;
}
