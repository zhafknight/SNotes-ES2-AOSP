/*
 * libSNE.so: EGL front end for the S Pen renderer. Replaces libEGL.so in the
 * renderer's DT_NEEDED. Requests for GLES 3 configs and contexts become
 * GLES 2 on the driver, while queries report GLES 3 back to the renderer.
 * GL entry points resolved through eglGetProcAddress come from libsnshim.so.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "snshim", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "snshim", __VA_ARGS__)

#define ES3_BIT 0x40
#define CONTEXT_MINOR_VERSION 0x30FB
#define CONTEXT_PRIORITY_LEVEL_IMG 0x3100

#define EGLFUNCS(X)                                                                                  \
    X(EGLBoolean, eglBindAPI, (EGLenum))                                                             \
    X(EGLBoolean, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *))      \
    X(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint *))             \
    X(EGLSurface, eglCreatePbufferSurface, (EGLDisplay, EGLConfig, const EGLint *))                  \
    X(EGLSurface, eglCreateWindowSurface, (EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *)) \
    X(EGLBoolean, eglDestroyContext, (EGLDisplay, EGLContext))                                       \
    X(EGLBoolean, eglDestroySurface, (EGLDisplay, EGLSurface))                                       \
    X(EGLBoolean, eglGetConfigAttrib, (EGLDisplay, EGLConfig, EGLint, EGLint *))                     \
    X(EGLContext, eglGetCurrentContext, (void))                                                      \
    X(EGLSurface, eglGetCurrentSurface, (EGLint))                                                    \
    X(EGLDisplay, eglGetDisplay, (EGLNativeDisplayType))                                             \
    X(EGLint, eglGetError, (void))                                                                   \
    X(__eglMustCastToProperFunctionPointerType, eglGetProcAddress, (const char *))                   \
    X(EGLBoolean, eglInitialize, (EGLDisplay, EGLint *, EGLint *))                                   \
    X(EGLBoolean, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext))                  \
    X(EGLenum, eglQueryAPI, (void))                                                                  \
    X(EGLBoolean, eglQueryContext, (EGLDisplay, EGLContext, EGLint, EGLint *))                       \
    X(const char *, eglQueryString, (EGLDisplay, EGLint))                                            \
    X(EGLBoolean, eglQuerySurface, (EGLDisplay, EGLSurface, EGLint, EGLint *))                       \
    X(EGLBoolean, eglSurfaceAttrib, (EGLDisplay, EGLSurface, EGLint, EGLint))                        \
    X(EGLBoolean, eglSwapBuffers, (EGLDisplay, EGLSurface))

#define REAL(ret, name, params) static ret(*r_##name) params;
EGLFUNCS(REAL)

static void *(*shim_proc)(const char *);
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void load(void)
{
    void *h = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
#define LOAD(ret, name, params)               \
    r_##name = (ret(*) params)dlsym(h, #name); \
    if (!r_##name)                            \
        LOGE("missing %s", #name);
    EGLFUNCS(LOAD)
    void *g = dlopen("libsnshim.so", RTLD_NOW);
    shim_proc = g ? dlsym(g, "snshim_proc") : NULL;
    if (!shim_proc)
        LOGE("libsnshim.so not available: %s", dlerror());
}

#define INIT() pthread_once(&once, load)

static int copy_attribs(const EGLint *in, EGLint *out, int cap)
{
    int n = 0;
    for (; in && in[0] != EGL_NONE && n + 3 < cap; in += 2) {
        out[n++] = in[0];
        out[n++] = in[1];
    }
    out[n] = EGL_NONE;
    return n;
}

EXPORT EGLBoolean eglChooseConfig(EGLDisplay d, const EGLint *attr, EGLConfig *cfg, EGLint size, EGLint *num)
{
    INIT();
    EGLint a[64];
    int n = copy_attribs(attr, a, 64);
    for (int i = 0; i < n; i += 2)
        if ((a[i] == EGL_RENDERABLE_TYPE || a[i] == EGL_CONFORMANT) && (a[i + 1] & ES3_BIT))
            a[i + 1] = (a[i + 1] & ~ES3_BIT) | EGL_OPENGL_ES2_BIT;
    return r_eglChooseConfig(d, a, cfg, size, num);
}

EXPORT EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint attr, EGLint *v)
{
    INIT();
    EGLBoolean r = r_eglGetConfigAttrib(d, c, attr, v);
    if (r && (attr == EGL_RENDERABLE_TYPE || attr == EGL_CONFORMANT) && (*v & EGL_OPENGL_ES2_BIT))
        *v |= ES3_BIT;
    return r;
}

EXPORT EGLContext eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext share, const EGLint *attr)
{
    INIT();
    EGLint a[64], o[64];
    int n = copy_attribs(attr, a, 64), k = 0;
    const char *ext = r_eglQueryString(d, EGL_EXTENSIONS);
    int prio = ext && strstr(ext, "EGL_IMG_context_priority");
    for (int i = 0; i < n; i += 2) {
        if (a[i] == EGL_CONTEXT_CLIENT_VERSION) {
            o[k++] = a[i];
            o[k++] = 2;
        } else if (a[i] == CONTEXT_MINOR_VERSION) {
            continue;
        } else if (a[i] == CONTEXT_PRIORITY_LEVEL_IMG && !prio) {
            continue;
        } else {
            o[k++] = a[i];
            o[k++] = a[i + 1];
        }
    }
    o[k] = EGL_NONE;
    EGLContext ctx = r_eglCreateContext(d, c, share, o);
    if (ctx == EGL_NO_CONTEXT)
        LOGE("eglCreateContext failed: 0x%x", r_eglGetError());
    return ctx;
}

EXPORT EGLBoolean eglQueryContext(EGLDisplay d, EGLContext c, EGLint attr, EGLint *v)
{
    INIT();
    EGLBoolean r = r_eglQueryContext(d, c, attr, v);
    if (r && attr == EGL_CONTEXT_CLIENT_VERSION && *v == 2)
        *v = 3;
    return r;
}

EXPORT __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name)
{
    INIT();
    void *f = shim_proc ? shim_proc(name) : NULL;
    if (f)
        return (__eglMustCastToProperFunctionPointerType)f;
    return r_eglGetProcAddress(name);
}

#define FWD(ret, name, params, args) \
    EXPORT ret name params           \
    {                                \
        INIT();                      \
        return r_##name args;        \
    }

FWD(EGLBoolean, eglBindAPI, (EGLenum a), (a))
FWD(EGLSurface, eglCreatePbufferSurface, (EGLDisplay d, EGLConfig c, const EGLint *a), (d, c, a))
FWD(EGLSurface, eglCreateWindowSurface, (EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *a),
    (d, c, w, a))
FWD(EGLBoolean, eglDestroyContext, (EGLDisplay d, EGLContext c), (d, c))
FWD(EGLBoolean, eglDestroySurface, (EGLDisplay d, EGLSurface s), (d, s))
FWD(EGLContext, eglGetCurrentContext, (void), ())
FWD(EGLSurface, eglGetCurrentSurface, (EGLint w), (w))
FWD(EGLDisplay, eglGetDisplay, (EGLNativeDisplayType d), (d))
FWD(EGLint, eglGetError, (void), ())
FWD(EGLBoolean, eglInitialize, (EGLDisplay d, EGLint *a, EGLint *b), (d, a, b))
FWD(EGLBoolean, eglMakeCurrent, (EGLDisplay d, EGLSurface a, EGLSurface b, EGLContext c), (d, a, b, c))
FWD(EGLenum, eglQueryAPI, (void), ())
FWD(const char *, eglQueryString, (EGLDisplay d, EGLint n), (d, n))
FWD(EGLBoolean, eglQuerySurface, (EGLDisplay d, EGLSurface s, EGLint a, EGLint *v), (d, s, a, v))
FWD(EGLBoolean, eglSurfaceAttrib, (EGLDisplay d, EGLSurface s, EGLint a, EGLint v), (d, s, a, v))
FWD(EGLBoolean, eglSwapBuffers, (EGLDisplay d, EGLSurface s), (d, s))
