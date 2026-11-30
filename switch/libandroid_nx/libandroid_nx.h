// SPDX-License-Identifier: MIT
// M4: libandroid compatibility layer for Nintendo Switch (AAssetManager, ANativeWindow, ALooper, ASensor, AHardwareBuffer).
#pragma once

#include "../bionic/so_loader.h"
#include <stddef.h>
#include <stdint.h>

// Initialize libandroid_nx (opens apk_path via apk_zip and configures ANativeWindow size).
bool libandroid_nx_init(const char* apk_path, void* native_window, int width, int height);

// Shut down and free ZIP index.
void libandroid_nx_shutdown(void);

// Exported symbol table (all 40 M4 libandroid imports) for so_set_host_symbols().
const SoSymbol* libandroid_nx_symbols(size_t* count);

// Helper for jni_fake's read_asset / free_asset callbacks.
uint8_t* libandroid_nx_read_asset(const char* asset_path, size_t* out_size);
void libandroid_nx_free_asset(uint8_t* ptr);
