// SPDX-License-Identifier: MIT
#include "bionic_tls.h"

#include <switch.h>

#include <malloc.h>
#include <string.h>

enum {
    TLS_BLOCK = 0x4000,    // the slots plus room bionic would keep behind TLS_SLOT_BIONIC_TLS
    TLS_TP_OFFSET = 0x100, // tp sits here, so the negative slots are inside the block
};

static uint64_t g_guard;

uint64_t bionic_stack_guard(void) {
    if (!g_guard) {
        uint64_t g = 0;
        randomGet(&g, sizeof g);
        g &= ~0xFFull; // a zero low byte stops string overflows reading the canary, as bionic's does
        __atomic_store_n(&g_guard, g ? g : 0xDEADBEEFCAFE0000ull, __ATOMIC_RELAXED);
    }
    return g_guard;
}

// whether this thread has its block: TPIDR_EL0 itself can't say, as hbloader runs each NRO on the same main thread
// and a previous program's value survives there
static __thread uint64_t* t_tp;

uint64_t* bionic_tls_install(void) {
    if (t_tp) {
        tpidr_el0_write((uint64_t)(uintptr_t)t_tp);
        return t_tp;
    }
    uint8_t* block = memalign(64, TLS_BLOCK);
    if (!block) return NULL;
    memset(block, 0, TLS_BLOCK);
    uint64_t* tp = (uint64_t*)(block + TLS_TP_OFFSET);
    tp[BIONIC_TLS_SLOT_BIONIC_TLS] = (uint64_t)(uintptr_t)(block + TLS_TP_OFFSET + 0x100);
    tp[BIONIC_TLS_SLOT_THREAD_ID] = (uint64_t)threadGetCurHandle(); // a stand-in for the pthread_internal_t*
    tp[BIONIC_TLS_SLOT_STACK_GUARD] = bionic_stack_guard();
    tpidr_el0_write((uint64_t)(uintptr_t)tp);
    t_tp = tp;
    return tp;
}
