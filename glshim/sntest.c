/* On-device check: translate S Pen shaders and compile them with the real
 * GLES2 driver. Usage: sntest [-v] [-H] file.glsl ...   (-H: assume FS highp) */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xlate.h"

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc(n + 1);
    b[fread(b, 1, n, f)] = 0;
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    int verbose = 0, assume_highp = -1, argi = 1, linkfs = 0, raw = 0;
    for (; argi < argc && argv[argi][0] == '-'; argi++) {
        if (!strcmp(argv[argi], "-v"))
            verbose = 1;
        if (!strcmp(argv[argi], "-H"))
            assume_highp = 1;
        if (!strcmp(argv[argi], "-L"))
            linkfs = 1; /* link each FS with a generated VS and draw: runs the lima backend */
        if (!strcmp(argv[argi], "-R"))
            raw = 1; /* feed the source to the driver untranslated */
    }
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(d, NULL, NULL);
    EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
    EGLConfig cfg;
    EGLint nc = 0;
    eglChooseConfig(d, ca, &cfg, 1, &nc);
    EGLint sa[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLSurface s = eglCreatePbufferSurface(d, cfg, sa);
    EGLint xa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
    if (!eglMakeCurrent(d, s, s, ctx)) {
        fprintf(stderr, "no context (configs=%d err=%x)\n", nc, eglGetError());
        return 1;
    }
    GLint v[4], r[2], p;
    printf("GL_RENDERER %s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, v);
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, v + 1);
    glGetIntegerv(GL_MAX_VARYING_VECTORS, v + 2);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, v + 3);
    printf("max fs uniforms %d, vs uniforms %d, varyings %d, tex %d\n", v[0], v[1], v[2], v[3]);
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_HIGH_FLOAT, r, &p);
    int fs_highp = p > 0;
    printf("fs highp float: range %d..%d precision %d -> %s\n", r[0], r[1], p, fs_highp ? "yes" : "no");
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_MEDIUM_FLOAT, r, &p);
    printf("fs mediump float: range %d..%d precision %d\n", r[0], r[1], p);
    if (assume_highp >= 0)
        fs_highp = assume_highp;

    int ok = 0, bad = 0, xfail = 0;
    for (; argi < argc; argi++) {
        char *src = slurp(argv[argi]);
        if (!src)
            continue;
        int frag = !strstr(src, "gl_Position");
        sn_xlate x;
        if (raw) {
            memset(&x, 0, sizeof(x));
            x.src = strdup(src);
        } else if (sn_translate(src, frag, fs_highp, &x) < 0) {
            printf("XLATE %s: %s\n", argv[argi], x.err);
            xfail++;
            sn_xlate_free(&x);
            free(src);
            continue;
        }
        GLuint sh = glCreateShader(frag ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *ss = x.src;
        glShaderSource(sh, 1, &ss, NULL);
        glCompileShader(sh);
        GLint st = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &st);
        if (st && linkfs && frag) {
            /* VS writing every varying the FS declares */
            char vs[8192];
            int o = snprintf(vs, sizeof(vs), "attribute vec4 p; ");
            char body[4096];
            int b = 0;
            for (const char *q = x.src; (q = strstr(q, "varying ")); q += 8) {
                char ty[32], nm[64];
                const char *r = q + 8;
                if (!strncmp(r, "highp ", 6) || !strncmp(r, "lowp ", 5))
                    r = strchr(r, ' ') + 1;
                if (!strncmp(r, "mediump ", 8))
                    r += 8;
                if (sscanf(r, "%31s %63[A-Za-z0-9_]", ty, nm) == 2) {
                    o += snprintf(vs + o, sizeof(vs) - o, "varying highp %s %s; ", ty, nm);
                    b += snprintf(body + b, sizeof(body) - b, "%s = %s(0.5); ", nm, ty);
                }
            }
            snprintf(vs + o, sizeof(vs) - o, "void main() { %s gl_Position = p; }", b ? body : "");
            printf("LINK %s ... ", argv[argi]);
            fflush(stdout);
            GLuint v = glCreateShader(GL_VERTEX_SHADER);
            const char *vp = vs;
            glShaderSource(v, 1, &vp, NULL);
            glCompileShader(v);
            GLuint pr = glCreateProgram();
            glAttachShader(pr, v);
            glAttachShader(pr, sh);
            glBindAttribLocation(pr, 0, "p");
            glLinkProgram(pr);
            GLint lk = 0;
            glGetProgramiv(pr, GL_LINK_STATUS, &lk);
            if (lk) {
                static const GLfloat tri[] = { -1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1 };
                glUseProgram(pr);
                glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, tri);
                glEnableVertexAttribArray(0);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glFinish();
                printf("ok\n");
            } else {
                char log[1024];
                glGetProgramInfoLog(pr, sizeof(log), NULL, log);
                printf("link failed: %s\n", log);
            }
            glDeleteProgram(pr);
            glDeleteShader(v);
        }
        if (st) {
            ok++;
            if (verbose)
                printf("OK %s\n%s\n", argv[argi], x.src);
        } else {
            char log[2048];
            glGetShaderInfoLog(sh, sizeof(log), NULL, log);
            printf("FAIL %s (%s)\n%s\n--- translated ---\n%s\n", argv[argi], frag ? "fs" : "vs", log, x.src);
            bad++;
        }
        glDeleteShader(sh);
        sn_xlate_free(&x);
        free(src);
    }
    printf("compiled ok %d, failed %d, translate errors %d\n", ok, bad, xfail);
    return bad || xfail;
}
