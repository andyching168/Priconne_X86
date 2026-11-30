// SPDX-License-Identifier: MIT
// M2's guest: an NDK-style GLES3 program, the way Unity starts on Android: EGL setup, the rest of GL through
// eglGetProcAddress, a coloured VBO triangle, a textured quad, readback checks, a pbuffer, then a frame loop.
// Built with clang for aarch64-linux-android29 without the NDK (see the Makefile); libc-free (the shader does the rotation) except the compiler's
// own memcpy/memset and the stack protector.
#include "gl_min.h"
#include "../source/m2_host.h"

#define EXPORT __attribute__((visibility("default")))

// ---- the GLES entry points fetched through eglGetProcAddress (the names the game imports directly are linked) ----
#define GL_PROCS(X)                                                                                              \
    X(GLuint, CreateShader, (GLenum))                                                                           \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                                 \
    X(void, CompileShader, (GLuint))                                                                            \
    X(void, GetShaderiv, (GLuint, GLenum, GLint*))                                                              \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                             \
    X(GLuint, CreateProgram, (void))                                                                            \
    X(void, AttachShader, (GLuint, GLuint))                                                                     \
    X(void, LinkProgram, (GLuint))                                                                              \
    X(void, GetProgramiv, (GLuint, GLenum, GLint*))                                                             \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                            \
    X(void, UseProgram, (GLuint))                                                                               \
    X(void, DeleteShader, (GLuint))                                                                             \
    X(void, DeleteProgram, (GLuint))                                                                            \
    X(GLint, GetUniformLocation, (GLuint, const GLchar*))                                                       \
    X(void, Uniform1f, (GLint, GLfloat))                                                                        \
    X(void, Uniform1i, (GLint, GLint))                                                                          \
    X(void, Uniform2f, (GLint, GLfloat, GLfloat))                                                               \
    X(void, GenVertexArrays, (GLsizei, GLuint*))                                                                \
    X(void, BindVertexArray, (GLuint))                                                                          \
    X(void, DeleteVertexArrays, (GLsizei, const GLuint*))                                                       \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                      \
    X(void, EnableVertexAttribArray, (GLuint))                                                                  \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                                         \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                                   \
    X(void, Clear, (GLbitfield))                                                                                \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))                                                               \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                                \
    X(void, Finish, (void))                                                                                     \
    X(void, Enable, (GLenum))                                                                                   \
    X(void, BlendFunc, (GLenum, GLenum))

typedef struct {
#define X(ret, name, args) ret(*name) args;
    GL_PROCS(X)
#undef X
} GLProcs;
static GLProcs gl;

// ---- tiny helpers ----

static const GuestHost* H;
static int g_pass, g_total;

#define LOG(...) H->log(__VA_ARGS__)

static int iabs(int v) { return v < 0 ? -v : v; }

static int cstr_eq_prefix(const char* s, const char* p) {
    if (!s) return 0;
    while (*p) if (*s++ != *p++) return 0;
    return 1;
}

static GLenum report_gl_error(const char* phase) {
    GLenum e = glGetError();
    g_total++;
    if (e == GL_NO_ERROR) {
        g_pass++;
        LOG("  PASS glGetError after %s", phase);
    } else {
        LOG("  FAIL glGetError after %s: 0x%x", phase, (unsigned)e);
    }
    return e;
}

#define CHECK(ok, what, ...)                                                                                     \
    do {                                                                                                         \
        int ok_ = (ok);                                                                                          \
        g_total++;                                                                                               \
        if (ok_) g_pass++;                                                                                       \
        CHECK_LOG_(ok_ ? "PASS" : "FAIL", what, __VA_ARGS__);                                                    \
    } while (0)
// the detail's format after "PASS what: ", its arguments after the result's and the name's
#define CHECK_LOG_(result, what, fmt, ...) LOG("  %s %s: " fmt, result, what, ##__VA_ARGS__)

// ---- shaders (GLSL ES 3.00) ----

static const char* const k_tri_vs =
    "#version 300 es\n"
    "layout(location = 0) in vec2 aPos;\n"
    "layout(location = 1) in vec3 aCol;\n"
    "uniform float uAngle;\n"
    "out vec3 vCol;\n"
    "void main() {\n"
    "  float c = cos(uAngle), s = sin(uAngle);\n"
    "  vec2 p = vec2(c * aPos.x - s * aPos.y, s * aPos.x + c * aPos.y);\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "  vCol = aCol;\n"
    "}\n";
static const char* const k_tri_fs =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec3 vCol;\n"
    "out vec4 oColor;\n"
    "void main() { oColor = vec4(vCol, 1.0); }\n";
static const char* const k_quad_vs =
    "#version 300 es\n"
    "layout(location = 0) in vec2 aPos;\n"
    "layout(location = 1) in vec2 aUV;\n"
    "out vec2 vUV;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); vUV = aUV; }\n";
static const char* const k_quad_fs =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "in vec2 vUV;\n"
    "out vec4 oColor;\n"
    "void main() { oColor = texture(uTex, vUV); }\n";

static GLuint compile(GLenum type, const char* src, const char* name) {
    GLuint s = gl.CreateShader(type);
    gl.ShaderSource(s, 1, &src, NULL);
    gl.CompileShader(s);
    GLint ok = 0;
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        gl.GetShaderInfoLog(s, sizeof log, NULL, log);
        LOG("  shader %s: %s", name, log);
    }
    CHECK(ok, "compile shader", "%s", name);
    return ok ? s : 0;
}

static GLuint link_program(const char* vs, const char* fs, const char* name) {
    GLuint v = compile(GL_VERTEX_SHADER, vs, name), f = compile(GL_FRAGMENT_SHADER, fs, name);
    if (!v || !f) return 0;
    GLuint p = gl.CreateProgram();
    gl.AttachShader(p, v);
    gl.AttachShader(p, f);
    gl.LinkProgram(p);
    GLint ok = 0;
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        gl.GetProgramInfoLog(p, sizeof log, NULL, log);
        LOG("  program %s: %s", name, log);
    }
    CHECK(ok, "link program", "%s", name);
    gl.DeleteShader(v);
    gl.DeleteShader(f);
    return ok ? p : 0;
}

// ---- scene ----

typedef struct {
    GLuint tri_prog, quad_prog, tri_vao, quad_vao, vbo[2], tex;
    GLint u_angle, u_tex;
    int w, h;
} Scene;

static const float k_tri_verts[] = {
    // x, y, r, g, b
    0.0f, 0.8f, 1.f, 0.f, 0.f, -0.8f, -0.8f, 0.f, 1.f, 0.f, 0.8f, -0.8f, 0.f, 0.f, 1.f,
};
static const float k_quad_verts[] = {
    // x, y, u, v  (triangle strip)
    -0.6f, -0.6f, 0.f, 0.f, 0.6f, -0.6f, 1.f, 0.f, -0.6f, 0.6f, 0.f, 1.f, 0.6f, 0.6f, 1.f, 1.f,
};

// R = x*4, G = y*4, B = 128, A = 255
static void gradient(unsigned char* px) {
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            unsigned char* p = px + (y * 64 + x) * 4;
            p[0] = (unsigned char)(x * 4);
            p[1] = (unsigned char)(y * 4);
            p[2] = 128;
            p[3] = 255;
        }
}

static void setup_scene(Scene* s) {
    s->tri_prog = link_program(k_tri_vs, k_tri_fs, "triangle");
    s->quad_prog = link_program(k_quad_vs, k_quad_fs, "quad");
    if (!s->tri_prog || !s->quad_prog) return;
    s->u_angle = gl.GetUniformLocation(s->tri_prog, "uAngle");
    s->u_tex = gl.GetUniformLocation(s->quad_prog, "uTex");
    CHECK(s->u_angle >= 0 && s->u_tex >= 0, "glGetUniformLocation", "uAngle=%d uTex=%d", s->u_angle, s->u_tex);

    glGenBuffers(2, s->vbo);
    gl.GenVertexArrays(1, &s->tri_vao);
    gl.BindVertexArray(s->tri_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof k_tri_verts, k_tri_verts, GL_STATIC_DRAW);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, 5 * sizeof(float), (const void*)0);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, 5 * sizeof(float), (const void*)(2 * sizeof(float)));
    gl.EnableVertexAttribArray(1);

    gl.GenVertexArrays(1, &s->quad_vao);
    gl.BindVertexArray(s->quad_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof k_quad_verts, k_quad_verts, GL_STATIC_DRAW);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, 4 * sizeof(float), (const void*)0);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(1, 2, GL_FLOAT, 0, 4 * sizeof(float), (const void*)(2 * sizeof(float)));
    gl.EnableVertexAttribArray(1);
    gl.BindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    static unsigned char px[64 * 64 * 4];
    gradient(px);
    glGenTextures(1, &s->tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLfloat)GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static void draw_triangle(const Scene* s, int vx, int vy, int vw, int vh, float angle) {
    gl.Viewport(vx, vy, vw, vh);
    gl.UseProgram(s->tri_prog);
    gl.Uniform1f(s->u_angle, angle);
    gl.BindVertexArray(s->tri_vao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

static void draw_quad(const Scene* s, int vx, int vy, int vw, int vh) {
    gl.Viewport(vx, vy, vw, vh);
    gl.UseProgram(s->quad_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s->tex);
    gl.Uniform1i(s->u_tex, 0);
    gl.BindVertexArray(s->quad_vao);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void read_px(int x, int y, unsigned char out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    gl.ReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}

static int near_px(const unsigned char p[4], int r, int g, int b, int tol) {
    return iabs(p[0] - r) <= tol && iabs(p[1] - g) <= tol && iabs(p[2] - b) <= tol;
}

// the checks that need pixels: window is w x h; triangle in the left half, quad in the right half
static void check_pixels(const Scene* s, int frame) {
    unsigned char p[4];
    int w = s->w, h = s->h, half = w / 2, qw = w - half;
    if (frame == 0) {
        read_px(5, 5, p);
        CHECK(near_px(p, 26, 51, 77, 2), "background = clear colour", "got %d,%d,%d,%d want 26,51,77", p[0], p[1], p[2], p[3]);
        read_px(w - 5, h - 5, p);
        CHECK(near_px(p, 26, 51, 77, 2), "background (far corner)", "got %d,%d,%d,%d", p[0], p[1], p[2], p[3]);
        // the centroid of the triangle (0, -4/15) in the left viewport: colour (1/3, 1/3, 1/3)
        int tx = half / 2, ty = (int)((-0.2667f + 1.f) * 0.5f * (float)h);
        read_px(tx, ty, p);
        CHECK(near_px(p, 85, 85, 85, 8), "triangle centroid colour", "got %d,%d,%d,%d want ~85,85,85", p[0], p[1], p[2], p[3]);
        // near the top vertex: red dominates (x = centre, y = 0.7)
        read_px(tx, (int)(0.85f * (float)h), p);
        CHECK(p[0] > 200 && p[1] < 50 && p[2] < 50, "triangle top vertex is red", "got %d,%d,%d,%d", p[0], p[1], p[2], p[3]);
        // the quad centre u=v=0.5: texel 32,32 -> R=128 G=128 (texel boundary: either side)
        int qx = half + qw / 2, qy = h / 2;
        read_px(qx, qy, p);
        CHECK(near_px(p, 128, 128, 128, 10) && p[3] == 255, "quad texel (centre)", "got %d,%d,%d,%d want ~128,128,128,255", p[0], p[1], p[2], p[3]);
        // u = 0.75: R~192; v = 0.75: G~192 (checks orientation of the texture and the readback)
        read_px(half + (int)((0.3f + 1.f) * 0.5f * (float)qw), qy, p);
        CHECK(near_px(p, 192, 128, 128, 12), "quad texel (u=0.75)", "got %d,%d,%d want ~192,128,128", p[0], p[1], p[2]);
        read_px(qx, (int)((0.3f + 1.f) * 0.5f * (float)h), p);
        CHECK(near_px(p, 128, 192, 128, 12), "quad texel (v=0.75)", "got %d,%d,%d want ~128,192,128", p[0], p[1], p[2]);
    } else if (frame == 1) {
        int qx = half + qw / 2, qy = h / 2;
        read_px(qx, qy, p);
        CHECK(near_px(p, 255, 0, 255, 2), "glTexSubImage2D visible (magenta)", "got %d,%d,%d,%d", p[0], p[1], p[2], p[3]);
    }
}

// ---- pbuffer ----

static void test_pbuffer(EGLDisplay dpy, EGLConfig cfg, EGLSurface win, EGLContext ctx, const Scene* s, int pbuffer_ok) {
    LOG("-- pbuffer");
    if (!pbuffer_ok) {
        LOG("  (config has no EGL_PBUFFER_BIT: skipped)");
        return;
    }
    const EGLint pa[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    EGLSurface pb = eglCreatePbufferSurface(dpy, cfg, pa);
    CHECK(pb != EGL_NO_SURFACE, "eglCreatePbufferSurface", "err=0x%x", (unsigned)eglGetError());
    if (pb == EGL_NO_SURFACE) return;
    EGLint pw = 0, ph = 0;
    eglQuerySurface(dpy, pb, EGL_WIDTH, &pw);
    eglQuerySurface(dpy, pb, EGL_HEIGHT, &ph);
    CHECK(pw == 64 && ph == 64, "pbuffer size", "%d x %d", pw, ph);
    EGLBoolean mc = eglMakeCurrent(dpy, pb, pb, ctx);
    CHECK(mc == EGL_TRUE && eglGetCurrentSurface(EGL_DRAW) == pb, "eglMakeCurrent(pbuffer)", "err=0x%x", (unsigned)eglGetError());
    if (mc) {
        gl.Viewport(0, 0, 64, 64);
        gl.ClearColor(1.f, 0.f, 0.f, 1.f);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        unsigned char p[4];
        read_px(2, 2, p);
        CHECK(near_px(p, 255, 0, 0, 2), "pbuffer clear readback", "got %d,%d,%d,%d", p[0], p[1], p[2], p[3]);
        draw_triangle(s, 0, 0, 64, 64, 0.f);
        read_px(32, (int)((-0.2667f + 1.f) * 0.5f * 64.f), p);
        CHECK(near_px(p, 85, 85, 85, 10), "pbuffer triangle centroid", "got %d,%d,%d,%d", p[0], p[1], p[2], p[3]);
        gl.Finish();
        report_gl_error("pbuffer draw");
    }
    mc = eglMakeCurrent(dpy, win, win, ctx);
    CHECK(mc == EGL_TRUE && eglGetCurrentSurface(EGL_DRAW) == win, "eglMakeCurrent(window) again", "err=0x%x", (unsigned)eglGetError());
    CHECK(eglDestroySurface(dpy, pb) == EGL_TRUE, "eglDestroySurface(pbuffer)", "err=0x%x", (unsigned)eglGetError());
}

// ---- main ----

EXPORT int gles_tri_main(const GuestHost* host) {
    H = host;
    g_pass = g_total = 0;
    int fps100 = 0;
    LOG("== M2 gles_tri: EGL/GLES3 over the host layer");

    // -- EGL --
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    CHECK(dpy != EGL_NO_DISPLAY, "eglGetDisplay", "%p", (void*)dpy);
    if (dpy == EGL_NO_DISPLAY) goto done;
    EGLint maj = 0, min = 0;
    EGLBoolean init = eglInitialize(dpy, &maj, &min);
    CHECK(init == EGL_TRUE && maj >= 1, "eglInitialize", "EGL %d.%d", maj, min);
    if (!init) goto done;
    LOG("  EGL vendor:     %s", eglQueryString(dpy, EGL_VENDOR));
    LOG("  EGL version:    %s", eglQueryString(dpy, EGL_VERSION));
    LOG("  EGL client api: %s", eglQueryString(dpy, EGL_CLIENT_APIS));
    LOG("  EGL extensions: %s", eglQueryString(dpy, EGL_EXTENSIONS));

    static const EGLint cfg_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                       EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    static const EGLint cfg_attrs_win[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                           EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    int pbuffer_ok = 1;
    EGLBoolean cc = eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &ncfg);
    if (!cc || ncfg < 1) {
        pbuffer_ok = 0;
        cc = eglChooseConfig(dpy, cfg_attrs_win, &cfg, 1, &ncfg);
    }
    CHECK(cc == EGL_TRUE && ncfg >= 1, "eglChooseConfig (RGBA8888 D24 S8 ES3)", "%d configs", ncfg);
    if (!cc || ncfg < 1) goto done;
    {
        EGLint r = 0, g = 0, b = 0, a = 0, d = 0, st = 0, surf = 0, rend = 0;
        eglGetConfigAttrib(dpy, cfg, EGL_RED_SIZE, &r);
        eglGetConfigAttrib(dpy, cfg, EGL_GREEN_SIZE, &g);
        eglGetConfigAttrib(dpy, cfg, EGL_BLUE_SIZE, &b);
        eglGetConfigAttrib(dpy, cfg, EGL_ALPHA_SIZE, &a);
        eglGetConfigAttrib(dpy, cfg, EGL_DEPTH_SIZE, &d);
        eglGetConfigAttrib(dpy, cfg, EGL_STENCIL_SIZE, &st);
        eglGetConfigAttrib(dpy, cfg, EGL_SURFACE_TYPE, &surf);
        eglGetConfigAttrib(dpy, cfg, EGL_RENDERABLE_TYPE, &rend);
        LOG("  config: R%d G%d B%d A%d D%d S%d surface 0x%x renderable 0x%x", r, g, b, a, d, st, surf, rend);
        CHECK(r == 8 && g == 8 && b == 8 && a == 8, "config colour sizes", "%d%d%d%d", r, g, b, a);
        CHECK(d >= 24 && st >= 8, "config depth/stencil", "D%d S%d", d, st);
        CHECK((surf & EGL_WINDOW_BIT) && (rend & EGL_OPENGL_ES3_BIT), "config window + ES3 bits", "0x%x 0x%x", surf, rend);
        if (!(surf & EGL_PBUFFER_BIT)) pbuffer_ok = 0;
    }

    EGLSurface win = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)host->window, NULL);
    CHECK(win != EGL_NO_SURFACE, "eglCreateWindowSurface", "err=0x%x", (unsigned)eglGetError());
    if (win == EGL_NO_SURFACE) goto done;
    static const EGLint ctx_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    CHECK(ctx != EGL_NO_CONTEXT, "eglCreateContext (ES 3)", "err=0x%x", (unsigned)eglGetError());
    if (ctx == EGL_NO_CONTEXT) goto done;
    EGLBoolean mc = eglMakeCurrent(dpy, win, win, ctx);
    CHECK(mc == EGL_TRUE, "eglMakeCurrent", "err=0x%x", (unsigned)eglGetError());
    if (!mc) goto done;
    CHECK(eglGetCurrentContext() == ctx, "eglGetCurrentContext", "");
    CHECK(eglGetCurrentSurface(EGL_DRAW) == win && eglGetCurrentSurface(EGL_READ) == win, "eglGetCurrentSurface", "");
    CHECK(eglSwapInterval(dpy, 1) == EGL_TRUE, "eglSwapInterval(1)", "err=0x%x", (unsigned)eglGetError());
    EGLint sw = 0, sh = 0;
    eglQuerySurface(dpy, win, EGL_WIDTH, &sw);
    eglQuerySurface(dpy, win, EGL_HEIGHT, &sh);
    CHECK(sw > 0 && sh > 0, "eglQuerySurface size", "%d x %d", sw, sh);
    {
        // tolerant: swap behaviour may be unsupported
        EGLBoolean sa = eglSurfaceAttrib(dpy, win, EGL_SWAP_BEHAVIOR, EGL_BUFFER_DESTROYED);
        LOG("  eglSurfaceAttrib(SWAP_BEHAVIOR) -> %s (tolerated)", sa ? "ok" : "failed");
        (void)eglGetError();
    }
    if (sw <= 0 || sh <= 0) goto done;

    // -- GL strings and limits --
    const char* vendor = (const char*)glGetString(GL_VENDOR);
    const char* renderer = (const char*)glGetString(GL_RENDERER);
    const char* version = (const char*)glGetString(GL_VERSION);
    const char* glsl = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);
    LOG("  GL vendor:   %s", vendor ? vendor : "(null)");
    LOG("  GL renderer: %s", renderer ? renderer : "(null)");
    LOG("  GL version:  %s", version ? version : "(null)");
    LOG("  GLSL:        %s", glsl ? glsl : "(null)");
    CHECK(vendor && renderer && version && glsl, "glGetString non-NULL", "");
    CHECK(cstr_eq_prefix(version, "OpenGL ES 3"), "GL_VERSION is OpenGL ES 3.x", "%s", version ? version : "(null)");
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    LOG("  GL extensions: %s", ext ? ext : "(null)");
    {
        GLint maxtex = 0, attribs = 0, units = 0, vp[2] = {0, 0}, gmaj = 0, gmin = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxtex);
        glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &attribs);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, vp);
        glGetIntegerv(GL_MAJOR_VERSION, &gmaj);
        glGetIntegerv(GL_MINOR_VERSION, &gmin);
        LOG("  MAX_TEXTURE_SIZE %d, MAX_VERTEX_ATTRIBS %d, MAX_TEXTURE_IMAGE_UNITS %d, MAX_VIEWPORT_DIMS %d x %d, ES %d.%d",
            maxtex, attribs, units, vp[0], vp[1], gmaj, gmin);
        CHECK(maxtex >= 2048 && attribs >= 16 && units >= 16, "glGetIntegerv limits (ES3 minimums)", "");
        CHECK(gmaj == 3, "GL_MAJOR_VERSION == 3", "%d", gmaj);
    }
    report_gl_error("EGL + strings");

    // -- the rest of GL, through eglGetProcAddress --
    {
        int missing = 0;
#define X(ret, name, args)                                                                                       \
    gl.name = (ret(*) args)eglGetProcAddress("gl" #name);                                                        \
    if (!gl.name) {                                                                                              \
        LOG("  FAIL eglGetProcAddress(\"gl" #name "\") returned NULL");                                         \
        missing++;                                                                                               \
    }
        GL_PROCS(X)
#undef X
        CHECK(missing == 0, "eglGetProcAddress (all procs)", "%d missing", missing);
        CHECK(eglGetProcAddress("glGetString") != NULL, "eglGetProcAddress(glGetString)", "");
        if (missing) goto done;
    }

    Scene s = {0};
    s.w = sw;
    s.h = sh;
    setup_scene(&s);
    report_gl_error("shaders, buffers, texture setup");
    if (!s.tri_prog || !s.quad_prog) goto cleanup;

    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // -- the first frames, with readback --
    for (int f = 0; f < 2; f++) {
        gl.Viewport(0, 0, sw, sh);
        gl.ClearColor(0.1f, 0.2f, 0.3f, 1.f);
        gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        if (f == 1) {
            // a magenta block over the centre texels
            static unsigned char blk[16 * 16 * 4];
            for (int i = 0; i < 16 * 16; i++) {
                blk[i * 4 + 0] = 255;
                blk[i * 4 + 1] = 0;
                blk[i * 4 + 2] = 255;
                blk[i * 4 + 3] = 255;
            }
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, s.tex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 24, 24, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, blk);
        }
        draw_triangle(&s, 0, 0, sw / 2, sh, 0.f);
        draw_quad(&s, sw / 2, 0, sw - sw / 2, sh);
        check_pixels(&s, f);
        report_gl_error(f == 0 ? "first frame" : "texture update frame");
        eglSwapBuffers(dpy, win);
    }

    // -- pbuffer, and back --
    test_pbuffer(dpy, cfg, win, ctx, &s, pbuffer_ok);
    report_gl_error("pbuffer round trip");

    // -- the frame loop --
    {
        LOG("-- rendering %d frames", host->frames);
        unsigned char blk[16 * 16 * 4];
        uint64_t t0 = host->now_us();
        int frames = 0, swap_fail = 0;
        for (int f = 2; f < host->frames; f++) {
            if (host->should_quit && host->should_quit()) {
                LOG("  stopped early at frame %d", f);
                break;
            }
            if (f % 30 == 0) {
                // every 30 frames the block takes a new colour
                int k = f / 30;
                for (int i = 0; i < 16 * 16; i++) {
                    blk[i * 4 + 0] = (unsigned char)(k * 40);
                    blk[i * 4 + 1] = (unsigned char)(255 - k * 25);
                    blk[i * 4 + 2] = (unsigned char)(k * 70);
                    blk[i * 4 + 3] = 255;
                }
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, s.tex);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 24, 24, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, blk);
            }
            gl.Viewport(0, 0, sw, sh);
            gl.ClearColor(0.1f, 0.2f, 0.3f, 1.f);
            gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
            draw_triangle(&s, 0, 0, sw / 2, sh, (float)f * 0.03f);
            draw_quad(&s, sw / 2, 0, sw - sw / 2, sh);
            if (eglSwapBuffers(dpy, win) != EGL_TRUE) swap_fail++;
            frames++;
            if (f % 120 == 0) LOG("  frame %d", f);
        }
        gl.Finish();
        uint64_t dt = host->now_us() - t0;
        CHECK(swap_fail == 0, "eglSwapBuffers over the loop", "%d failed of %d", swap_fail, frames);
        report_gl_error("frame loop");
        float fps = dt ? (float)frames * 1000000.f / (float)dt : 0.f;
        LOG("  %d frames in %d ms", frames, (int)(dt / 1000));
        fps100 = (int)(fps * 100.f);
    }

cleanup:
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (s.vbo[0] || s.vbo[1]) glDeleteBuffers(2, s.vbo);
    if (s.tex) glDeleteTextures(1, &s.tex);
    if (s.tri_vao) gl.DeleteVertexArrays(1, &s.tri_vao);
    if (s.quad_vao) gl.DeleteVertexArrays(1, &s.quad_vao);
    if (s.tri_prog) gl.DeleteProgram(s.tri_prog);
    if (s.quad_prog) gl.DeleteProgram(s.quad_prog);
    report_gl_error("cleanup");
    CHECK(eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) == EGL_TRUE, "eglMakeCurrent(none)", "err=0x%x", (unsigned)eglGetError());
    CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT, "no current context", "");
    CHECK(eglDestroySurface(dpy, win) == EGL_TRUE, "eglDestroySurface", "err=0x%x", (unsigned)eglGetError());
    CHECK(eglDestroyContext(dpy, ctx) == EGL_TRUE, "eglDestroyContext", "err=0x%x", (unsigned)eglGetError());
    CHECK(eglTerminate(dpy) == EGL_TRUE, "eglTerminate", "err=0x%x", (unsigned)eglGetError());
    {
        LOG("M2: %d/%d passed, fps %d.%02d", g_pass, g_total, fps100 / 100, fps100 % 100);
    }
    return g_total - g_pass;

done:
    LOG("M2: %d/%d passed, fps 0.00 (aborted early)", g_pass, g_total);
    return g_total - g_pass + 1;
}
