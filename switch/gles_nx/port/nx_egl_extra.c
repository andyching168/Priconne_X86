// SPDX-License-Identifier: GPL-3.0-or-later
// EGL names that ScarletNX's hle_egl lacks and the game imports: hle_nx_egl_extra, after ScarletNX's tables.
#include "gles_nx_internal.h"
#include "android/bridge/hle_impl.h"

enum {
    EGL_FALSE_ = 0,
    EGL_TRUE_ = 1,
    EGL_MIPMAP_LEVEL_ = 0x3083,
    EGL_SWAP_BEHAVIOR_ = 0x3093,
    EGL_BUFFER_PRESERVED_ = 0x3094,
    EGL_BUFFER_DESTROYED_ = 0x3095,
    EGL_MULTISAMPLE_RESOLVE_ = 0x3099,
    EGL_MULTISAMPLE_RESOLVE_DEFAULT_ = 0x309A,
};

// eglSurfaceAttrib(display, surface, attribute, value): each frame is drawn whole (a swap leaves the next image's
// contents undefined), so the values that ask for nothing else are accepted and the others refused
static void g_surface_attrib(CPU* c, void* data) {
    (void)data;
    int32_t attribute = (int32_t)X(2), value = (int32_t)X(3);
    bool ok = (attribute == EGL_SWAP_BEHAVIOR_ && value == EGL_BUFFER_DESTROYED_) ||
              (attribute == EGL_MULTISAMPLE_RESOLVE_ && value == EGL_MULTISAMPLE_RESOLVE_DEFAULT_) ||
              (attribute == EGL_MIPMAP_LEVEL_ && value == 0);
    X(0) = ok ? EGL_TRUE_ : EGL_FALSE_;
}

const HleSymbol hle_nx_egl_extra[] = {
    {"eglSurfaceAttrib", g_surface_attrib, NULL},
    {"", NULL, NULL},
};
