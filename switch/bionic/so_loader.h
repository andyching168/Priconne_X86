// SPDX-License-Identifier: MIT
// Native loader for Android AArch64 shared libraries (bionic ABI) on Horizon.
//
// The library's code runs as it is: AAPCS64 is the same on both sides, so imports bind straight to host functions
// (newlib's where the ABI agrees, shims where it doesn't) and host <-> guest calls are plain C calls.
//
// Loading: the PT_LOAD segments are laid out in a heap buffer, relocated for the address they will run at, then
// moved there with svcMapProcessCodeMemory and given their permissions with svcSetProcessMemoryPermission.
// An import nothing provides goes to a per-module trap stub that logs its name and returns 0.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SoModule SoModule;

// a symbol the host provides to every loaded library (a function or a data object)
typedef struct {
    const char* name;
    void* addr;
} SoSymbol;

typedef struct {
    uint64_t base;        // where the image runs
    uint64_t span;        // its size, page aligned
    uint32_t relocs;      // relocations applied
    uint32_t imports;     // distinct undefined symbols referenced
    uint32_t from_host;   // ... bound to host symbols
    uint32_t from_module; // ... bound to other loaded modules
    uint32_t weak_null;   // ... weak and left null
    uint32_t unresolved;  // ... bound to trap stubs
    uint64_t load_us;     // time to read, relocate and map (not init)
} SoInfo;

typedef void (*SoLogFn)(const char* fmt, ...);

void so_set_log(SoLogFn fn);
// host symbols, looked up before other modules; the table must stay valid
void so_set_host_symbols(const SoSymbol* table, size_t count);

// run_init: call DT_INIT and DT_INIT_ARRAY. A load-only module (false) is mapped and relocated but never run.
SoModule* so_load_memory(const char* name, const void* data, size_t size, bool run_init);
SoModule* so_load_file(const char* name, const char* path, bool run_init);
void so_unload(SoModule* m);

void* so_sym(SoModule* m, const char* name); // a defined dynamic symbol, or NULL
const SoInfo* so_info(const SoModule* m);
const char* so_name(const SoModule* m);
uint32_t so_unresolved_count(const SoModule* m);
const char* so_unresolved_name(const SoModule* m, uint32_t i);

// calls that landed in a trap stub since start, across all modules
uint32_t so_trap_hits(void);

// ---- for the dynamic linker's API (dlopen, dladdr, dl_iterate_phdr) and /proc/self/maps ----

// a host symbol by name (the table so_set_host_symbols gave), NULL for none
void* so_host_lookup(const char* name);
// a loaded module by its name (the one so_load_* was given), NULL for none
SoModule* so_find(const char* name);
// the module whose image holds addr, NULL for none
SoModule* so_containing(const void* addr);
// each loaded module, oldest first, until fn returns nonzero (which so_foreach returns)
int so_foreach(int (*fn)(SoModule* m, void* ctx), void* ctx);
// the module's program headers as loaded (Elf64_Phdr[]), and their count
const void* so_phdr(const SoModule* m, uint16_t* count);
// the defined symbol closest at or below addr in m: its name and address; false for none
bool so_symbol_at(const SoModule* m, const void* addr, const char** name, void** sym);
