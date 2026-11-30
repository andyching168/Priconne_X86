/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The native -> HLE call adapter: a native AArch64 (AAPCS64) function that, called by code running directly on the
   CPU, runs one of ScarletNX's BridgeHandlers with the call's arguments in a CPU structure. */
#ifndef GLES_NX_HLE_ADAPTER_H
#define GLES_NX_HLE_ADAPTER_H
#include "common/cpu/aarch64/cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*HleAdapterHandler)(CPU* c, void* data); /* == BridgeHandler */

/* A native AAPCS64 function that, when called, runs handler(cpu, data): cpu->x[0..7] are the call's x0-x7,
   cpu->x[8] is x8, cpu->x[31] is the caller's SP at the call (stack argument n >= 8 is at x[31] + 8*(n-8)),
   cpu->v[0..7] are q0-q7, cpu->tpidr is TPIDR_EL0, everything else is zero. On return the function returns
   cpu->x[0] in x0, cpu->x[1] in x1 and cpu->v[0] in q0. NULL when the pool is exhausted. Thread-safe. */
void* hle_adapter_make(HleAdapterHandler handler, void* data);
unsigned hle_adapter_used(void); /* trampolines handed out */
unsigned hle_adapter_capacity(void);

/* the helpers of ScarletNX's android/bridge/hle_impl.h that are implemented natively here (same semantics as
   hle_libc.c); declared again so the header is usable without hle_impl.h. Identical declarations. */
void hle_pass(CPU* c, void* fn);
void hle_call(CPU* c, void* fn, char kind, const char* params);
void hle_call_wide(CPU* c, void* fn, char kind, const char* params);
double hle_d(const CPU* c, unsigned n);
float hle_f(const CPU* c, unsigned n);
void hle_set_d(CPU* c, double value);
void hle_set_f(CPU* c, float value);

#ifdef __cplusplus
}
#endif
#endif
