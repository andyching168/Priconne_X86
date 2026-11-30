// SPDX-License-Identifier: MIT
// bionic's AArch64 thread pointer, for native guest code on Horizon.
//
// bionic code reads TPIDR_EL0 directly: [tp + 0x28] is the stack protector's canary (TLS_SLOT_STACK_GUARD = 5),
// [tp + 8] the thread id. libnx keeps its own thread state behind TPIDRRO_EL0 (devkitA64 builds with -mtp=soft),
// so TPIDR_EL0 is the guest's. Every host thread that runs guest code installs a block first.
#pragma once

#include <stdint.h>

enum {
    BIONIC_TLS_SLOT_BIONIC_TLS = -1,
    BIONIC_TLS_SLOT_DTV = 0,
    BIONIC_TLS_SLOT_THREAD_ID = 1,
    BIONIC_TLS_SLOT_APP = 2,
    BIONIC_TLS_SLOT_OPENGL = 3,
    BIONIC_TLS_SLOT_OPENGL_API = 4,
    BIONIC_TLS_SLOT_STACK_GUARD = 5,
    BIONIC_TLS_SLOT_SANITIZER = 6,
    BIONIC_TLS_SLOT_ART_THREAD_SELF = 7,
};

static inline uint64_t tpidr_el0_read(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(v));
    return v;
}

static inline void tpidr_el0_write(uint64_t v) { __asm__ volatile("msr tpidr_el0, %0" ::"r"(v) : "memory"); }

// the process-wide canary, chosen once
uint64_t bionic_stack_guard(void);
// gives the calling thread a bionic TLS block and points TPIDR_EL0 at it (idempotent); returns tp
uint64_t* bionic_tls_install(void);
