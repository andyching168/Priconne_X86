/* SPDX-License-Identifier: GPL-3.0-or-later */
/* M2: ScarletNX's EGL and GLES 2/3 over Vulkan (src/android/bridge/hle_egl.c, gles2*.c, gles_vk.c) on the Switch's
   NVK, called natively by guest code that the bionic layer (switch/bionic) loads.

   The pieces and who owns them:
     adapter/   native -> HLE call adapter: a pool of AArch64 trampolines, one per HLE name, each packing the AAPCS64
                arguments into a ScarletNX CPU struct and calling its BridgeHandler (hle_adapter.h)
     vk/        hle_vulkan_host.h on nxvk: the instance with VK_NN_vi_surface, the surface from nwindowGetDefault(),
                device, queue, swapchain, present (vk_host_nx.c)
     port/      the build of ScarletNX's GLES, EGL, common/gpu/gl and glslc sources under devkitA64 (gles_nx.mk), and
                the hle.h/bridge.h/jni functions they need, done for the Switch (hle_nx.c)
     include/   shims for headers the Switch lacks (volk.h)

   ScarletNX's sources come from switch/third_party/scarletnx/src (switch/scarletnx_sync.sh), never edited there: a
   change they need is a file of our own here, or, at the last, a patch in switch/gles_nx/patches/ that gles_nx.mk
   applies to a copy in its build directory. */
#pragma once
#include "../bionic/so_loader.h"
#include <stdbool.h>
#include <stddef.h>

/* The window the guest draws to: the ANativeWindow* that eglCreateWindowSurface gets (an opaque token: the guest
   never reads it), and its size, 1280x720 by default (handheld) */
void* gles_nx_native_window(void);
void gles_nx_set_window_size(int width, int height);

/* Every EGL and GLES name ScarletNX's tables have (hle_egl, hle_gles, hle_gles2, hle_gles2_object,
   hle_gles2_program, hle_gles2_draw) as native functions, for so_set_host_symbols beside the bionic layer's. The
   array is the module's own and stays valid; *count is its length. eglGetProcAddress answers from the same set */
const SoSymbol* gles_nx_symbols(size_t* count);

/* glFinish, the device idle and freed: before the program exits */
void gles_nx_shutdown(void);
