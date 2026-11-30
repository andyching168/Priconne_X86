// SPDX-License-Identifier: MIT
// The Switch build has no WebView of its own: where the game shows one (announcements, the 4-panel comic, help
// pages), m4 draws the page's URL as a QR code over that empty area, to open on a phone (whose browser also gets the
// site's app layout). The system browser applet is no use here: on firmware 20+ it needs the system's connection
// test (api.hac.lp1.ctest.srv.nintendo.net) to pass, and an emuMMC that blocks Nintendo's servers fails it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "so_loader.h"

// Before so_set_host_symbols: wraps the table's eglSwapBuffers to draw the QR code last in each frame, and takes the
// GLES entry points it draws with from the same table. log may be NULL.
void webview_qr_install(SoSymbol* table, size_t count, void (*log)(const char* fmt, ...));

// Main thread, once per frame: follow the WebView the game shows (jni_fake_webview_shown).
void webview_qr_update(void);

// The same overlay also draws the controller's pointer (pad_input.c), in display pixels.
void overlay_cursor(bool shown, float x, float y, bool pressed);

// Whether the game shows a battle (its MENU button, battle_menu_mask.h), read from the next frame before anything
// is drawn over it. Reading a frame back waits for the GPU, so it is only done when asked. request returns an id;
// result is false until that frame has been read.
uint32_t overlay_probe_request(void);
bool overlay_probe_result(uint32_t id, bool* battle);
