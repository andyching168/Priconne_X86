// SPDX-License-Identifier: MIT
// See webview_qr.h. The QR code and the controller pointer are drawn with the game's own GLES context, inside the
// eglSwapBuffers the game calls, so every piece of GL state it touches is saved first and put back after: Unity caches
// GL state and would draw the next frame wrong otherwise.
#include "webview_qr.h"

#include <switch.h>
#include <stdlib.h>
#include <string.h>

#include "jni_fake.h"
#include "qrcodegen/qrcodegen.h"
#include "webview_qr_caption.h"
#include "battle_menu_mask.h"

// ---- the GLES subset used here (the guest's headers are not on the host's include path) ----
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean;
typedef float GLfloat;
typedef char GLchar;
typedef intptr_t GLsizeiptr;

enum {
    GL_TEXTURE_2D = 0x0DE1, GL_TEXTURE0 = 0x84C0, GL_ACTIVE_TEXTURE = 0x84E0, GL_TEXTURE_BINDING_2D = 0x8069,
    GL_CURRENT_PROGRAM = 0x8B8D, GL_ARRAY_BUFFER = 0x8892, GL_ARRAY_BUFFER_BINDING = 0x8894,
    GL_VERTEX_ARRAY_BINDING = 0x85B5, GL_DRAW_FRAMEBUFFER = 0x8CA9, GL_DRAW_FRAMEBUFFER_BINDING = 0x8CA6,
    GL_VIEWPORT = 0x0BA2, GL_BLEND = 0x0BE2, GL_DEPTH_TEST = 0x0B71, GL_STENCIL_TEST = 0x0B90,
    GL_SCISSOR_TEST = 0x0C11, GL_CULL_FACE = 0x0B44, GL_BLEND_SRC_RGB = 0x80C9, GL_BLEND_DST_RGB = 0x80C8,
    GL_BLEND_SRC_ALPHA = 0x80CB, GL_BLEND_DST_ALPHA = 0x80CA, GL_BLEND_EQUATION_RGB = 0x8009,
    GL_BLEND_EQUATION_ALPHA = 0x883D, GL_COLOR_WRITEMASK = 0x0C23, GL_SAMPLER_BINDING = 0x8919,
    GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PIXEL_UNPACK_BUFFER = 0x88EC, GL_PIXEL_UNPACK_BUFFER_BINDING = 0x88EF,
    GL_FUNC_ADD = 0x8006, GL_SRC_ALPHA = 0x0302, GL_ONE_MINUS_SRC_ALPHA = 0x0303, GL_TRIANGLE_STRIP = 5,
    GL_FLOAT = 0x1406, GL_STATIC_DRAW = 0x88E4, GL_RG = 0x8227, GL_RG8 = 0x822B, GL_UNSIGNED_BYTE = 0x1401,
    GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800, GL_LINEAR = 0x2601, GL_NEAREST = 0x2600,
    GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803, GL_CLAMP_TO_EDGE = 0x812F,
    GL_READ_FRAMEBUFFER = 0x8CA8, GL_READ_FRAMEBUFFER_BINDING = 0x8CAA, GL_PACK_ALIGNMENT = 0x0D05,
    GL_PIXEL_PACK_BUFFER = 0x88EB, GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED, GL_RGBA = 0x1908,
    GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82,
};

#define GL_FUNCS(X)                                                                                           \
    X(void, glGetIntegerv, GLenum, GLint*)                                                                    \
    X(GLboolean, glIsEnabled, GLenum)                                                                         \
    X(void, glEnable, GLenum)                                                                                 \
    X(void, glDisable, GLenum)                                                                                \
    X(void, glUseProgram, GLuint)                                                                             \
    X(void, glBindBuffer, GLenum, GLuint)                                                                     \
    X(void, glBindVertexArray, GLuint)                                                                        \
    X(void, glActiveTexture, GLenum)                                                                          \
    X(void, glBindTexture, GLenum, GLuint)                                                                    \
    X(void, glBindSampler, GLuint, GLuint)                                                                    \
    X(void, glBindFramebuffer, GLenum, GLuint)                                                                \
    X(void, glViewport, GLint, GLint, GLsizei, GLsizei)                                                       \
    X(void, glBlendFuncSeparate, GLenum, GLenum, GLenum, GLenum)                                              \
    X(void, glBlendEquationSeparate, GLenum, GLenum)                                                          \
    X(void, glColorMask, GLboolean, GLboolean, GLboolean, GLboolean)                                          \
    X(void, glPixelStorei, GLenum, GLint)                                                                     \
    X(GLuint, glCreateShader, GLenum)                                                                         \
    X(void, glShaderSource, GLuint, GLsizei, const GLchar* const*, const GLint*)                              \
    X(void, glCompileShader, GLuint)                                                                          \
    X(void, glGetShaderiv, GLuint, GLenum, GLint*)                                                            \
    X(void, glGetShaderInfoLog, GLuint, GLsizei, GLsizei*, GLchar*)                                           \
    X(GLuint, glCreateProgram, void)                                                                          \
    X(void, glAttachShader, GLuint, GLuint)                                                                   \
    X(void, glLinkProgram, GLuint)                                                                            \
    X(void, glGetProgramiv, GLuint, GLenum, GLint*)                                                           \
    X(GLint, glGetUniformLocation, GLuint, const GLchar*)                                                     \
    X(void, glUniform1i, GLint, GLint)                                                                        \
    X(void, glUniform1f, GLint, GLfloat)                                                                      \
    X(void, glUniform4f, GLint, GLfloat, GLfloat, GLfloat, GLfloat)                                           \
    X(void, glGenTextures, GLsizei, GLuint*)                                                                  \
    X(void, glTexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)         \
    X(void, glTexParameteri, GLenum, GLenum, GLint)                                                           \
    X(void, glGenBuffers, GLsizei, GLuint*)                                                                   \
    X(void, glBufferData, GLenum, GLsizeiptr, const void*, GLenum)                                            \
    X(void, glGenVertexArrays, GLsizei, GLuint*)                                                              \
    X(void, glVertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)                    \
    X(void, glEnableVertexAttribArray, GLuint)                                                                \
    X(void, glDrawArrays, GLenum, GLint, GLsizei)

#define DECLARE(ret, name, ...) static ret (*p_##name)(__VA_ARGS__);
GL_FUNCS(DECLARE)
#undef DECLARE
static void (*p_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*); // optional: the battle probe


typedef unsigned int (*SwapFn)(void* dpy, void* surface);
static SwapFn g_real_swap;
static void (*g_log)(const char* fmt, ...);
#define QLOG(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

// display size the game's coordinates use (m4's JniFakeConfig and the window)
enum { DISPLAY_W = 1280, DISPLAY_H = 720 };
enum { QUIET = 4 };                       // the light border a QR code needs, in modules
enum { QR_MAX_VERSION = 15 };             // 77 modules: ~500 bytes of URL at error correction level M
enum { QR_MAX_SIDE = QR_MAX_VERSION * 4 + 17 + 2 * QUIET };

// ---- what to draw, written by the main thread, read by the thread that swaps ----
typedef struct { float x, y, w, h; } Rect; // display pixels
static Mutex    g_lock;
static bool     g_shown;                 // a WebView with a URL is on screen
static Rect     g_caption, g_code;
static char     g_url[2048];
static int      g_side;                  // the code's width in modules, quiet zone included
static uint8_t  g_modules[QR_MAX_SIDE * QR_MAX_SIDE * 2]; // RG8: R = dark module, G = 255
static uint32_t g_generation;            // bumped when g_modules changes
static bool     g_cursor_shown, g_cursor_pressed;
static float    g_cursor_x, g_cursor_y;
static uint32_t g_probe_asked, g_probe_done; // ids: a probe is pending while they differ
static bool     g_probe_battle;

// ---- GL, on the thread that swaps ----
static bool     g_gl_ready, g_gl_failed;
static GLuint   g_prog, g_caption_tex, g_code_tex, g_vbo, g_vao;
static GLint    g_u_rect, g_u_tex, g_u_mode;
static uint32_t g_uploaded = 0;

static const char* VS =
    "#version 300 es\n"
    "layout(location = 0) in vec2 a_pos;\n"
    "uniform vec4 u_rect;\n"
    "out vec2 v_uv;\n"
    "void main() { v_uv = a_pos; gl_Position = vec4(u_rect.xy + a_pos * u_rect.zw, 0.0, 1.0); }\n";
// mode 0: the caption (text over a rounded panel); mode 1: the code, dark modules on white; mode 2/3: the pointer,
// a white ring with a dark rim, filled while A is held (3)
static const char* FS =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform int u_mode;\n"
    "out vec4 o_color;\n"
    "void main() {\n"
    "    if (u_mode >= 2) {\n"
    "        float d = length(v_uv * 2.0 - 1.0);\n"
    "        float ring = smoothstep(0.50, 0.58, d) * (1.0 - smoothstep(0.78, 0.86, d));\n"
    "        float rim = smoothstep(0.38, 0.46, d) * (1.0 - smoothstep(0.92, 1.0, d));\n"
    "        float fill = u_mode == 3 ? 1.0 - smoothstep(0.46, 0.54, d) : 0.0;\n"
    "        vec3 col = mix(vec3(0.141, 0.204, 0.361), vec3(1.0), max(ring, fill * 0.9));\n"
    "        o_color = vec4(col, max(rim * 0.85, fill * 0.75));\n"
    "        return;\n"
    "    }\n"
    "    vec2 c = texture(u_tex, v_uv).rg;\n"
    "    if (u_mode == 1) { o_color = vec4(vec3(1.0 - c.r), 1.0); return; }\n"
    "    o_color = vec4(mix(vec3(0.141, 0.204, 0.361), vec3(1.0), c.r), c.g * 0.94);\n"
    "}\n";

static GLuint compile(GLenum type, const char* src) {
    GLuint s = p_glCreateShader(type);
    p_glShaderSource(s, 1, &src, NULL);
    p_glCompileShader(s);
    GLint ok = 0;
    p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        p_glGetShaderInfoLog(s, sizeof log, NULL, log);
        QLOG("webview-qr: shader compile failed: %s\n", log);
        return 0;
    }
    return s;
}

static GLuint make_texture(GLint filter) {
    GLuint t;
    p_glGenTextures(1, &t);
    p_glBindTexture(GL_TEXTURE_2D, t);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

// with the game's context current; the caller saves and restores state
static bool gl_init(void) {
    GLuint vs = compile(GL_VERTEX_SHADER, VS), fs = compile(GL_FRAGMENT_SHADER, FS);
    if (!vs || !fs) return false;
    g_prog = p_glCreateProgram();
    p_glAttachShader(g_prog, vs);
    p_glAttachShader(g_prog, fs);
    p_glLinkProgram(g_prog);
    GLint ok = 0;
    p_glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        QLOG("webview-qr: program link failed\n");
        return false;
    }
    g_u_rect = p_glGetUniformLocation(g_prog, "u_rect");
    g_u_tex = p_glGetUniformLocation(g_prog, "u_tex");
    g_u_mode = p_glGetUniformLocation(g_prog, "u_mode");

    size_t cap = (size_t)WEBVIEW_CAPTION_W * WEBVIEW_CAPTION_H, o = 0;
    uint8_t* img = malloc(cap * 2);
    if (!img) return false;
    for (size_t i = 0; i + 2 < sizeof webview_caption_rle && o < cap; i += 3)
        for (unsigned n = 0; n < webview_caption_rle[i] && o < cap; n++, o++) {
            img[2 * o] = webview_caption_rle[i + 1];
            img[2 * o + 1] = webview_caption_rle[i + 2];
        }
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    g_caption_tex = make_texture(GL_LINEAR);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, WEBVIEW_CAPTION_W, WEBVIEW_CAPTION_H, 0, GL_RG, GL_UNSIGNED_BYTE, img);
    free(img);
    g_code_tex = make_texture(GL_NEAREST); // sharp module edges

    static const GLfloat quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
    p_glGenVertexArrays(1, &g_vao);
    p_glBindVertexArray(g_vao);
    p_glGenBuffers(1, &g_vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, (const void*)0);
    p_glEnableVertexAttribArray(0);
    QLOG("webview-qr: GL ready (program %u)\n", g_prog);
    return true;
}

typedef struct {
    GLint program, array_buffer, vao, active_texture, texture, sampler, draw_fb, viewport[4];
    GLint unpack_alignment, unpack_buffer;
    GLint blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a, blend_eq_rgb, blend_eq_a, color_mask[4];
    GLboolean blend, depth, stencil, scissor, cull;
} GlState;

static void gl_save(GlState* s) {
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    p_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->array_buffer);
    p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active_texture);
    p_glActiveTexture(GL_TEXTURE0);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->texture);
    p_glGetIntegerv(GL_SAMPLER_BINDING, &s->sampler);
    p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->draw_fb);
    p_glGetIntegerv(GL_VIEWPORT, s->viewport);
    p_glGetIntegerv(GL_UNPACK_ALIGNMENT, &s->unpack_alignment);
    p_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &s->unpack_buffer);
    p_glGetIntegerv(GL_BLEND_SRC_RGB, &s->blend_src_rgb);
    p_glGetIntegerv(GL_BLEND_DST_RGB, &s->blend_dst_rgb);
    p_glGetIntegerv(GL_BLEND_SRC_ALPHA, &s->blend_src_a);
    p_glGetIntegerv(GL_BLEND_DST_ALPHA, &s->blend_dst_a);
    p_glGetIntegerv(GL_BLEND_EQUATION_RGB, &s->blend_eq_rgb);
    p_glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &s->blend_eq_a);
    p_glGetIntegerv(GL_COLOR_WRITEMASK, s->color_mask);
    s->blend = p_glIsEnabled(GL_BLEND);
    s->depth = p_glIsEnabled(GL_DEPTH_TEST);
    s->stencil = p_glIsEnabled(GL_STENCIL_TEST);
    s->scissor = p_glIsEnabled(GL_SCISSOR_TEST);
    s->cull = p_glIsEnabled(GL_CULL_FACE);
}

static void set_cap(GLenum cap, GLboolean on) { (on ? p_glEnable : p_glDisable)(cap); }

static void gl_restore(const GlState* s) {
    set_cap(GL_BLEND, s->blend);
    set_cap(GL_DEPTH_TEST, s->depth);
    set_cap(GL_STENCIL_TEST, s->stencil);
    set_cap(GL_SCISSOR_TEST, s->scissor);
    set_cap(GL_CULL_FACE, s->cull);
    p_glColorMask(!!s->color_mask[0], !!s->color_mask[1], !!s->color_mask[2], !!s->color_mask[3]);
    p_glBlendEquationSeparate((GLenum)s->blend_eq_rgb, (GLenum)s->blend_eq_a);
    p_glBlendFuncSeparate((GLenum)s->blend_src_rgb, (GLenum)s->blend_dst_rgb, (GLenum)s->blend_src_a,
                          (GLenum)s->blend_dst_a);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, s->unpack_alignment);
    p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)s->unpack_buffer);
    p_glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s->draw_fb);
    p_glActiveTexture(GL_TEXTURE0);
    p_glBindSampler(0, (GLuint)s->sampler);
    p_glBindTexture(GL_TEXTURE_2D, (GLuint)s->texture);
    p_glActiveTexture((GLenum)s->active_texture);
    p_glBindVertexArray((GLuint)s->vao);
    p_glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->array_buffer);
    p_glUseProgram((GLuint)s->program);
}

static void draw_quad(GLuint tex, int mode, Rect r) {
    p_glBindTexture(GL_TEXTURE_2D, tex);
    p_glUniform1i(g_u_mode, mode);
    // display pixels (y down) to clip space (y up); the quad's corner (0,0) is the image's top-left
    p_glUniform4f(g_u_rect, r.x / DISPLAY_W * 2.0f - 1.0f, 1.0f - r.y / DISPLAY_H * 2.0f, r.w / DISPLAY_W * 2.0f,
                  -r.h / DISPLAY_H * 2.0f);
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// the frame as the game drew it, at the battle MENU button: is it there
static bool probe_battle(void) {
    static uint8_t px[BATTLE_MENU_W * BATTLE_MENU_H * 4];
    GLint read_fb = 0, pack_buffer = 0, pack_alignment = 4;
    p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
    p_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
    p_glGetIntegerv(GL_PACK_ALIGNMENT, &pack_alignment);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    p_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    // GL rows count from the bottom
    p_glReadPixels(BATTLE_MENU_X, DISPLAY_H - BATTLE_MENU_Y - BATTLE_MENU_H, BATTLE_MENU_W, BATTLE_MENU_H, GL_RGBA,
                   GL_UNSIGNED_BYTE, px);
    p_glPixelStorei(GL_PACK_ALIGNMENT, pack_alignment);
    p_glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack_buffer);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read_fb);
    int mismatch = 0;
    for (int y = 0; y < BATTLE_MENU_H; y++)
        for (int x = 0; x < BATTLE_MENU_W; x++) {
            const uint8_t* p = px + 4 * ((BATTLE_MENU_H - 1 - y) * BATTLE_MENU_W + x);
            bool dark = (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8 < 150;
            mismatch += dark != (battle_menu_mask[y][x] == '#');
        }
    QLOG("overlay: battle probe %d mismatched pixels\n", mismatch);
    return mismatch <= BATTLE_MENU_MAX_MISMATCH;
}

static void draw_overlay(void) {
    mutexLock(&g_lock);
    bool shown = g_shown, cursor = g_cursor_shown, pressed = g_cursor_pressed;
    float cx = g_cursor_x, cy = g_cursor_y;
    uint32_t probe = g_probe_asked;
    bool probing = probe != g_probe_done;
    Rect caption = g_caption, code = g_code;
    mutexUnlock(&g_lock);
    if (probing) {
        bool battle = p_glReadPixels && probe_battle();
        mutexLock(&g_lock);
        g_probe_battle = battle;
        g_probe_done = probe;
        mutexUnlock(&g_lock);
    }
    if ((!shown && !cursor) || g_gl_failed) return;

    GlState s;
    gl_save(&s);
    p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    p_glActiveTexture(GL_TEXTURE0);
    p_glBindSampler(0, 0);
    if (!g_gl_ready && !(g_gl_ready = gl_init())) {
        g_gl_failed = true;
        gl_restore(&s);
        return;
    }
    mutexLock(&g_lock);
    if (g_uploaded != g_generation) {
        p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        p_glBindTexture(GL_TEXTURE_2D, g_code_tex);
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, g_side, g_side, 0, GL_RG, GL_UNSIGNED_BYTE, g_modules);
        g_uploaded = g_generation;
    }
    mutexUnlock(&g_lock);

    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    p_glViewport(0, 0, DISPLAY_W, DISPLAY_H);
    p_glDisable(GL_DEPTH_TEST);
    p_glDisable(GL_STENCIL_TEST);
    p_glDisable(GL_SCISSOR_TEST);
    p_glDisable(GL_CULL_FACE);
    p_glEnable(GL_BLEND);
    p_glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 0 /* GL_ZERO */, 1 /* GL_ONE */);
    p_glColorMask(1, 1, 1, 1);
    p_glUseProgram(g_prog);
    p_glUniform1i(g_u_tex, 0);
    p_glBindVertexArray(g_vao);
    if (shown) {
        draw_quad(g_caption_tex, 0, caption);
        draw_quad(g_code_tex, 1, code);
    }
    if (cursor) {
        const float size = 44.0f;
        draw_quad(g_caption_tex, pressed ? 3 : 2, (Rect){cx - size / 2, cy - size / 2, size, size});
    }
    gl_restore(&s);
}

static unsigned int swap_with_overlay(void* dpy, void* surface) {
    draw_overlay();
    return g_real_swap(dpy, surface);
}

static void* find(const SoSymbol* t, size_t n, const char* name) {
    for (size_t i = 0; i < n; i++)
        if (!strcmp(t[i].name, name)) return t[i].addr;
    return NULL;
}

void webview_qr_install(SoSymbol* table, size_t count, void (*log)(const char* fmt, ...)) {
    g_log = log;
    mutexInit(&g_lock);
    bool all = true;
#define LOOKUP(ret, name, ...)                                         \
    if (!(p_##name = (ret (*)(__VA_ARGS__))find(table, count, #name))) { \
        QLOG("webview-qr: no %s\n", #name);                            \
        all = false;                                                   \
    }
    GL_FUNCS(LOOKUP)
#undef LOOKUP
    p_glReadPixels = (void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))find(table, count, "glReadPixels");
    for (size_t i = 0; i < count; i++) {
        if (strcmp(table[i].name, "eglSwapBuffers")) continue;
        if (!all) return; // leave the swap alone: no QR code, the rest of the game unaffected
        g_real_swap = (SwapFn)table[i].addr;
        table[i].addr = (void*)swap_with_overlay;
        QLOG("webview-qr: drawing over eglSwapBuffers\n");
        return;
    }
}

// ---- main thread ----

// the code for url into g_modules / g_side; false if it does not fit QR_MAX_VERSION
static bool encode(const char* url) {
    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VERSION)];
    static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_VERSION)];
    if (!qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, QR_MAX_VERSION,
                              qrcodegen_Mask_AUTO, true))
        return false;
    int n = qrcodegen_getSize(qr), side = n + 2 * QUIET;
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            bool dark = qrcodegen_getModule(qr, x - QUIET, y - QUIET); // false outside the code: the quiet zone
            g_modules[2 * (y * side + x)] = dark ? 255 : 0;
            g_modules[2 * (y * side + x) + 1] = 255;
        }
    g_side = side;
    return true;
}

void webview_qr_update(void) {
    char url[sizeof g_url];
    int32_t r[4];
    bool shown = jni_fake_webview_shown(url, sizeof url, r) && r[2] > 0 && r[3] > 0;
    static char too_long[sizeof g_url]; // the last URL that did not fit, so it is tried once
    if (shown && !strcmp(url, too_long)) shown = false;
    mutexLock(&g_lock);
    if (shown && strcmp(url, g_url)) {
        if (encode(url)) {
            memcpy(g_url, url, sizeof url);
            g_generation++;
            QLOG("webview-qr: WebView shows %s (%d modules)\n", url, g_side - 2 * QUIET);
        } else {
            QLOG("webview-qr: URL too long for a QR code: %s\n", url);
            memcpy(too_long, url, sizeof url);
            shown = false;
        }
    }
    g_shown = shown;
    if (shown) {
        // the caption above the code, both centred in the WebView's area; whole pixels per module, at most 8
        float cap_scale = 0.8f, gap = 16.0f;
        float cap_h = WEBVIEW_CAPTION_H * cap_scale;
        float room = (float)(r[3] - 48) - cap_h - gap;
        if ((float)r[2] - 48 < room) room = (float)r[2] - 48;
        int px = (int)(room / g_side);
        if (px > 8) px = 8;
        if (px < 2) px = 2;
        float side = (float)(px * g_side);
        float top = r[1] + (r[3] - (cap_h + gap + side)) / 2;
        g_caption = (Rect){r[0] + (r[2] - WEBVIEW_CAPTION_W * cap_scale) / 2, top, WEBVIEW_CAPTION_W * cap_scale, cap_h};
        g_code = (Rect){r[0] + (r[2] - side) / 2, top + cap_h + gap, side, side};
    }
    mutexUnlock(&g_lock);
}

void overlay_cursor(bool shown, float x, float y, bool pressed) {
    mutexLock(&g_lock);
    g_cursor_shown = shown;
    g_cursor_x = x;
    g_cursor_y = y;
    g_cursor_pressed = pressed;
    mutexUnlock(&g_lock);
}

uint32_t overlay_probe_request(void) {
    mutexLock(&g_lock);
    uint32_t id = ++g_probe_asked;
    mutexUnlock(&g_lock);
    return id;
}

bool overlay_probe_result(uint32_t id, bool* battle) {
    mutexLock(&g_lock);
    bool done = g_probe_done == id;
    if (done) *battle = g_probe_battle;
    mutexUnlock(&g_lock);
    return done;
}
