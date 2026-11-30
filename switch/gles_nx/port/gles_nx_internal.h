/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Between gles_nx.c (the symbol index) and hle_nx.c (the hle.h functions that answer from it). */
#pragma once
#include "android/bridge/hle.h"
#include <stdint.h>

/* the entry of a name (what hle_find gives), NULL for none */
const HleSymbol* gnx_find(const char* name);
/* nx_egl_extra.c: the EGL names ScarletNX's hle_egl lacks */
extern const HleSymbol hle_nx_egl_extra[];
/* its native address: the adapter's function for a function, the object's own address for an object */
void* gnx_address(const char* name);
/* the window gles_nx_set_window_size gave */
void gnx_window_size(int* width, int* height);
