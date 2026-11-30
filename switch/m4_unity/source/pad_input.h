// SPDX-License-Identifier: MIT
// Controller play: the game only knows touches and Android keys, so the buttons become those.
//
//   left stick   moves a pointer (drawn by webview_qr's overlay); A taps there, held A drags
//   right stick  swipes from the pointer, to scroll lists and maps
//   B            Android Back (the game closes dialogs and goes back a page on it)
//   in battle    ZL L Y R ZR: the five characters' UBs, X AUTO, - speed, + MENU, D-pad up SET
//   + and -      held together for a second: quit m4
// Battle is told from the frame itself (the battle MENU button), read only when a battle button is pressed.
#pragma once
#include <stdbool.h>
#include <switch.h>

void pad_input_init(void (*log)(const char* fmt, ...));

// Main thread, once per frame, after padUpdate. touch_down: the touch screen is in use this frame (the pointer then
// hides and lets go of anything it holds). Returns true when the player asked to quit.
bool pad_input_update(PadState* pad, bool touch_down, uint64_t now_ms);
