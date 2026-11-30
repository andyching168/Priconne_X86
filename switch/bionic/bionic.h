// SPDX-License-Identifier: MIT
// A native bionic (Android libc, AArch64) compatibility layer for Horizon, for libraries loaded by so_loader.
//
// Guest code runs natively, so this layer is a table of host functions the guest's imports bind to: newlib's own
// where bionic's ABI agrees, and shims where it doesn't (errno numbers, open flags, clock ids, struct stat / tm /
// dirent / attr layouts, pthread objects, FILE* for the standard streams, paths). Every shim works on bionic's
// layouts and Linux's numbers, as the guest was built against them.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "so_loader.h"

typedef struct {
    // the directory that stands for the guest's "/": /data/data/<pkg> is <root>/data/data/<pkg> and so on
    const char* root;
    // where dlopen looks for an app library by its file name (the APK's lib/arm64-v8a)
    const char* lib_dir;
    // the guest's package name, for /proc/self/cmdline and the like
    const char* package;
    // system properties answered by __system_property_get: "key=value" lines, NULL to end
    const char* const* properties;
    // where liblog's messages and the layer's own diagnostics go
    void (*log)(const char* fmt, ...);
} BionicConfig;

void bionic_init(const BionicConfig* config);
// the symbols to give so_set_host_symbols (with any of the caller's own appended)
const SoSymbol* bionic_symbols(size_t* count);

// gives the calling host thread what guest code needs (TLS, a pthread_t); idempotent
void bionic_thread_attach(void);

// the guest path of a host path's file, and back: false when the guest path leaves the root
bool bionic_host_path(const char* guest, char* out, size_t size);

// Linux's errno number for a host (newlib) one, and the guest's errno slot of the calling thread
int bionic_errno_to_linux(int host);
int bionic_errno_from_linux(int linux_errno);
int* bionic_errno_slot(void);

// whether a Boehm GC world stop (a collection or Unity's liveness pass) has guest threads paused right now
bool bionic_world_stopped(void);
