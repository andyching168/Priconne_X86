// SPDX-License-Identifier: GPL-3.0-or-later
// Weak stand-ins for adapter/hle_adapter.h, linked only while adapter/ has no sources (gles_nx.mk). A call to a made
// function reports itself and returns 0: enough to link and to list the symbols.
#include "android/bridge/hle_impl.h"
#include <stdio.h>
#include <stdlib.h>

#define WEAK __attribute__((weak))

WEAK void* hle_adapter_make(void (*handler)(CPU*, void*), void* data) {
    (void)handler;
    return data ? data : (void*)(uintptr_t)&hle_adapter_make;
}
WEAK void hle_pass(CPU* c, void* fn) { (void)c; (void)fn; }
WEAK void hle_call(CPU* c, void* fn, char kind, const char* params) { (void)c; (void)fn; (void)kind; (void)params; }
WEAK void hle_call_wide(CPU* c, void* fn, char kind, const char* params) { (void)c; (void)fn; (void)kind; (void)params; }
WEAK double hle_d(const CPU* c, unsigned n) { (void)c; (void)n; return 0; }
WEAK float hle_f(const CPU* c, unsigned n) { (void)c; (void)n; return 0; }
WEAK void hle_set_d(CPU* c, double value) { (void)c; (void)value; }
WEAK void hle_set_f(CPU* c, float value) { (void)c; (void)value; }
