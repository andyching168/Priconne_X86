/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "hle_adapter.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#define HLE_ADAPTER_POOL 2048 /* must match the .rept count in hle_adapter.S */

typedef struct {
    HleAdapterHandler handler;
    void* data;
} HleSlot;

/* read by hle_adapter.S: 16 bytes per slot */
HleSlot hle_adapter_slots[HLE_ADAPTER_POOL];
/* the first trampoline (hle_adapter.S): 8 bytes each */
extern const char hle_adapter_tramp_base[];
extern const char hle_adapter_tramp_end[];

/* hle_adapter.S hardcodes these CPU offsets */
_Static_assert(offsetof(CPU, x) == 0, "CPU.x");
_Static_assert(offsetof(CPU, v) == 280, "CPU.v");
_Static_assert(offsetof(CPU, tpidr) == 800, "CPU.tpidr");
_Static_assert(sizeof(CPU) == 904, "sizeof(CPU)");
_Static_assert(sizeof(HleSlot) == 16, "HleSlot");

static atomic_uint g_next;

void* hle_adapter_make(HleAdapterHandler handler, void* data) {
    if (!handler) return NULL;
    unsigned i = atomic_load_explicit(&g_next, memory_order_relaxed);
    do {
        if (i >= HLE_ADAPTER_POOL) return NULL;
    } while (!atomic_compare_exchange_weak_explicit(&g_next, &i, i + 1, memory_order_relaxed, memory_order_relaxed));
    hle_adapter_slots[i].handler = handler;
    hle_adapter_slots[i].data = data;
    /* the slot is published to other threads by whoever passes on the returned pointer */
    atomic_thread_fence(memory_order_release);
    return (void*)(hle_adapter_tramp_base + 8u * i);
}

unsigned hle_adapter_used(void) { return atomic_load_explicit(&g_next, memory_order_relaxed); }
unsigned hle_adapter_capacity(void) { return (unsigned)((hle_adapter_tramp_end - hle_adapter_tramp_base) / 8); }

/* ---- the hle_impl.h helpers, natively: the guest's registers are this CPU's ---- */
#define X(n) (c->x[n])

typedef uint64_t (*Pass8)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
void hle_pass(CPU* c, void* fn) { X(0) = ((Pass8)fn)(X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7)); }

typedef uint64_t (*CallInt)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, double,
                            double, double, double, double, double, double, double);
typedef double (*CallFloat)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, double,
                            double, double, double, double, double, double, double);
void hle_call(CPU* c, void* fn, char kind, const char* params) {
    (void)params; /* AAPCS64 gives each class its own registers, in order: what the callee takes it reads */
    double v[8];
    for (int i = 0; i < 8; ++i) memcpy(&v[i], &c->v[i].d[0], sizeof v[i]);
    if (kind == 'F' || kind == 'D') {
        double r = ((CallFloat)fn)(X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7), v[0], v[1], v[2], v[3], v[4], v[5],
                                   v[6], v[7]);
        memset(&c->v[0], 0, sizeof c->v[0]);
        memcpy(&c->v[0].d[0], &r, sizeof r);
        if (kind == 'F') memset(&c->v[0].b[4], 0, 4);
        return;
    }
    X(0) = ((CallInt)fn)(X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7), v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
}

typedef uint64_t (*CallWide)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                             uint64_t, uint64_t, uint64_t, double, double, double, double, double, double, double,
                             double);
void hle_call_wide(CPU* c, void* fn, char kind, const char* params) {
    if (kind == 'F' || kind == 'D') {
        hle_call(c, fn, kind, params);
        return;
    }
    /* x8 on, the integers are the guest's stack slots in order, as they are for the callee here */
    uint64_t s[4];
    memcpy(s, (const void*)(uintptr_t)c->x[31], sizeof s);
    double v[8];
    for (int i = 0; i < 8; ++i) memcpy(&v[i], &c->v[i].d[0], sizeof v[i]);
    X(0) = ((CallWide)fn)(X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7), s[0], s[1], s[2], s[3], v[0], v[1], v[2],
                          v[3], v[4], v[5], v[6], v[7]);
}

double hle_d(const CPU* c, unsigned n) {
    double v;
    memcpy(&v, &c->v[n].df[0], sizeof v);
    return v;
}
float hle_f(const CPU* c, unsigned n) {
    float v;
    memcpy(&v, &c->v[n].f[0], sizeof v);
    return v;
}
void hle_set_d(CPU* c, double value) {
    memset(&c->v[0], 0, sizeof c->v[0]);
    memcpy(&c->v[0].df[0], &value, sizeof value);
}
void hle_set_f(CPU* c, float value) {
    memset(&c->v[0], 0, sizeof c->v[0]);
    memcpy(&c->v[0].f[0], &value, sizeof value);
}
