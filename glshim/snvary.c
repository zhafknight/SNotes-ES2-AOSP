/* On-device check of varying delivery on the GLES2 driver.
 * Usage: snvary <vertex shader .glsl (ES 3.00)>
 * Runs the translated VS with known attributes and, for each varying of the VS,
 * renders it as colour and reads it back. Expected values are printed by the caller. */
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

static GLuint compile(GLenum t, const char *s)
{
    GLuint sh = glCreateShader(t);
    glShaderSource(sh, 1, &s, NULL);
    glCompileShader(sh);
    GLint ok;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        printf("compile failed: %s\n%s\n", log, s);
        exit(1);
    }
    return sh;
}

/* varyings of the S Pen pencil VS, in declaration order */
static const char *decls = "varying highp float pointOffset; varying highp float secAlpha; varying highp float drawFactor;"
                           " varying highp vec2 penOrientation; varying highp vec2 fragCoord;"
                           " varying highp float innerRadius; varying highp float alphaByWidth;";

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(d, NULL, NULL);
    EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8,
                    EGL_ALPHA_SIZE, 8, EGL_NONE };
    EGLConfig cfg;
    EGLint nc = 0;
    eglChooseConfig(d, ca, &cfg, 1, &nc);
    EGLint sa[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface s = eglCreatePbufferSurface(d, cfg, sa);
    EGLint xa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
    if (!eglMakeCurrent(d, s, s, ctx))
        return 1;

    char *src = slurp(argv[1]);
    sn_xlate x;
    if (!src || sn_translate(src, 0, 1, &x) < 0)
        return 1;
    GLuint vs = compile(GL_VERTEX_SHADER, x.src);

    const char *outs[] = {
        "vec4(pointOffset, secAlpha, drawFactor, 1.0)",
        "vec4(penOrientation, 0.0, 1.0)",
        "vec4(fragCoord, 0.0, 1.0)",
        "vec4(innerRadius, alphaByWidth, 0.0, 1.0)",
    };
    /* quad: aRectPoint = (xy corner, zw texcoord); per-"instance" values as arrays too */
    static const GLfloat rect[] = { -1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1 };
    GLfloat info[4 * 4], idx[4 * 3], idx2[4 * 2], aa[4 * 2];
    for (int i = 0; i < 4; i++) {
        GLfloat *p = info + i * 4;
        p[0] = 0, p[1] = 0, p[2] = 1, p[3] = 1;
        idx[i * 3 + 0] = 0.5f, idx[i * 3 + 1] = 0.0f, idx[i * 3 + 2] = 0.25f;
        idx2[i * 2 + 0] = 0.0f, idx2[i * 2 + 1] = 1.0f;
        aa[i * 2 + 0] = 0.3f, aa[i * 2 + 1] = 0.75f;
    }
    printf("expect: pointOffset .25 secAlpha .5 drawFactor 1 | penOrientation 0 1 | fragCoord ~.5 ~.5 |"
           " innerRadius .3 alphaByWidth .75\n");
    for (unsigned k = 0; k < sizeof(outs) / sizeof(*outs); k++) {
        char fs[1024];
        snprintf(fs, sizeof(fs), "precision highp float; %s void main(void) { gl_FragColor = %s; }", decls, outs[k]);
        GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, compile(GL_FRAGMENT_SHADER, fs));
        for (int a = 0; a < x.nattr; a++)
            glBindAttribLocation(prog, x.attr[a].loc, x.attr[a].name);
        glLinkProgram(prog);
        GLint ok;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[2048];
            glGetProgramInfoLog(prog, sizeof(log), NULL, log);
            printf("link failed: %s\n", log);
            return 1;
        }
        glUseProgram(prog);
        GLint pm = glGetUniformLocation(prog, "ProjectionMatrix");
        static const GLfloat id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        glUniformMatrix4fv(pm, 1, GL_FALSE, id);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, rect);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, info);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 0, idx);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 0, idx2);
        glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, 0, aa);
        for (int a = 0; a < 5; a++)
            glEnableVertexAttribArray(a);
        glViewport(0, 0, 64, 64);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        unsigned char px[4];
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        printf("%-44s -> %.3f %.3f %.3f %.3f (err 0x%x)\n", outs[k], px[0] / 255., px[1] / 255., px[2] / 255.,
               px[3] / 255., glGetError());
    }
    if (argc < 3)
        return 0;

    /* real fragment shader: each discard k writes (k/4, dist-ish, 0, 1) instead */
    char *fsrc = slurp(argv[2]);
    sn_xlate fx;
    if (!fsrc || sn_translate(fsrc, 1, 1, &fx) < 0)
        return 1;
    size_t L = strlen(fx.src);
    char *mod = malloc(L * 4 + 1), *o = mod;
    int k = 0;
    for (const char *q = fx.src; *q;) {
        if (!getenv("KEEPDISCARD") && !strncmp(q, "discard;", 8)) {
            k++;
            o += sprintf(o, "{ gl_FragColor = vec4(%d.0 * 0.25, 0.0, 1.0, 1.0); return; }", k);
            q += 8;
        } else
            *o++ = *q++;
    }
    *o = 0;
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, mod));
    for (int a = 0; a < x.nattr; a++)
        glBindAttribLocation(prog, x.attr[a].loc, x.attr[a].name);
    glLinkProgram(prog);
    GLint ok;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok)
        return printf("real fs link failed\n"), 1;
    glUseProgram(prog);
    static const GLfloat id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    glUniformMatrix4fv(glGetUniformLocation(prog, "ProjectionMatrix"), 1, GL_FALSE, id);
    GLuint tex[2];
    glGenTextures(2, tex);
    static const unsigned char white[4] = { 255, 255, 255, 255 };
    for (int t = 0; t < 2; t++) {
        glActiveTexture(GL_TEXTURE0 + t);
        glBindTexture(GL_TEXTURE_2D, tex[t]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glUniform1i(glGetUniformLocation(prog, "sampler0"), 0);
    glUniform1i(glGetUniformLocation(prog, "sampler1"), 1);
    glUniform1f(glGetUniformLocation(prog, "numTilesOfPoints"), 1);
    glUniform1f(glGetUniformLocation(prog, "textureWidth"), 64);
    glUniform1f(glGetUniformLocation(prog, "textureHeight"), 64);
    glUniform1f(glGetUniformLocation(prog, "inputOpacity"), 1);
    glUniform4f(glGetUniformLocation(prog, "inputColor"), 1, 0, 0, 1);
    glUniform2f(glGetUniformLocation(prog, "grainOffset"), 0, 0);
    if (argc > 3) { /* small: 64px ortho, quads like the app's (centre 32.3,32.7, half-size 1.5365) */
        GLfloat ortho[16] = { 2 / 64.f, 0, 0, 0, 0, 2 / 64.f, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1 };
        glUniformMatrix4fv(glGetUniformLocation(prog, "ProjectionMatrix"), 1, GL_FALSE, ortho);
        for (int i = 0; i < 4; i++)
            info[i * 4 + 0] = 32.3f, info[i * 4 + 1] = 32.7f, info[i * 4 + 2] = info[i * 4 + 3] = (GLfloat)atof(argv[3]);
        static const GLfloat rect2[] = { -1, -1, 0, 1, -1, 1, 0, 0, 1, -1, 1, 1, 1, 1, 1, 0 };
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, rect2);
    }
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (argc > 3) {
        unsigned char q[8 * 8 * 4];
        glReadPixels(28, 28, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, q);
        for (int y = 7; y >= 0; y--) {
            for (int xx = 0; xx < 8; xx++) {
                unsigned char *c = q + (y * 8 + xx) * 4;
                printf(" %3d/%3d/%3d", c[0], c[2], c[3]);
            }
            printf("\n");
        }
        return 0;
    }
    unsigned char px[64 * 4];
    printf("real fs row 32 (r: 0.25*k = discard k fired, else colour):\n");
    glReadPixels(0, 32, 64, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (int i = 0; i < 64; i += 4)
        printf("  x%02d %.2f %.2f %.2f %.2f\n", i, px[i * 4] / 255., px[i * 4 + 1] / 255., px[i * 4 + 2] / 255.,
               px[i * 4 + 3] / 255.);
    return 0;
}
