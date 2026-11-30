// SPDX-License-Identifier: GPL-3.0-or-later
// gles_nx.h: ScarletNX's EGL and GLES names as native functions. The names are the entries of hle_egl, hle_gles,
// hle_gles2, hle_gles2_object, hle_gles2_program and hle_gles2_draw; each function is made native by the adapter
// (a trampoline that runs the BridgeHandler on the call's arguments). One name in several tables is resolved as
// ScarletNX's hle.c does: a name of both GLES 1.1 (hle_gles) and GLES 2/3 (the others) is one export that calls the
// current GLES 2/3 context's, else GLES 1.1's.
#include "gles_nx_internal.h"
#include "../gles_nx.h"
#include "adapter/hle_adapter.h"
#include "android/bridge/gles2.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const HleSymbol* const tables[] = {hle_egl, hle_gles, hle_gles2, hle_gles2_object, hle_gles2_program,
                                          hle_gles2_draw, hle_nx_egl_extra};
#define TABLE_COUNT (sizeof tables / sizeof *tables)
#define TABLE_GLES1 1 /* tables[1] is hle_gles */

typedef struct {
    HleSymbol symbol; // the export's: gles_either with this pair
    const HleSymbol* gles1;
    const HleSymbol* gles2;
} Either;

typedef struct {
    const HleSymbol* entry; // what hle_find returns
} Index;

static struct {
    pthread_once_t once;
    const HleSymbol** entries; // sorted by name, one per name
    SoSymbol* symbols;         // the same order
    size_t count;
    Either* either;
    _Atomic int width, height;
} G = {.once = PTHREAD_ONCE_INIT, .width = 1280, .height = 720};

static void gles_either(CPU* c, void* data) {
    const Either* e = data;
    const HleSymbol* s = gles2_current() ? e->gles2 : e->gles1;
    s->handler(c, s->data);
}

typedef struct {
    const HleSymbol* s;
    unsigned table;
    size_t order; // position over all tables, to keep the first of equal entries first
} Row;

static int by_name(const void* a, const void* b) {
    const Row* x = a;
    const Row* y = b;
    int r = strcmp(x->s->name, y->s->name);
    if (r) return r;
    return x->order < y->order ? -1 : x->order > y->order;
}

static void build(void) {
    size_t total = 0;
    for (size_t t = 0; t < TABLE_COUNT; ++t)
        for (const HleSymbol* s = tables[t]; s->name[0]; ++s) ++total;
    Row* rows = malloc((total ? total : 1) * sizeof *rows);
    G.entries = malloc((total ? total : 1) * sizeof *G.entries);
    G.symbols = malloc((total ? total : 1) * sizeof *G.symbols);
    G.either = calloc(total ? total : 1, sizeof *G.either);
    size_t n = 0;
    for (size_t t = 0; t < TABLE_COUNT; ++t)
        for (const HleSymbol* s = tables[t]; s->name[0]; ++s) rows[n] = (Row){s, (unsigned)t, n}, ++n;
    qsort(rows, total, sizeof *rows, by_name);

    size_t kept = 0, made = 0;
    for (size_t i = 0; i < total;) {
        size_t j = i + 1;
        while (j < total && !strcmp(rows[j].s->name, rows[i].s->name)) ++j;
        const HleSymbol* chosen = rows[i].s;
        // a group with a GLES 1.1 entry and another: the pair as one entry (ScarletNX's HleEither)
        const HleSymbol *g1 = NULL, *g2 = NULL;
        for (size_t k = i; k < j; ++k) {
            if (rows[k].table == TABLE_GLES1) g1 = g1 ? g1 : rows[k].s;
            else g2 = g2 ? g2 : rows[k].s;
        }
        if (g1 && g2 && g1->handler && g2->handler) {
            Either* e = &G.either[made++];
            e->gles1 = g1;
            e->gles2 = g2;
            e->symbol = (HleSymbol){g1->name, gles_either, e};
            chosen = &e->symbol;
        } else if (j - i > 1 && g1 && g2) {
            chosen = g2; // an object and something else: the object of GLES 2's tables
        }
        G.entries[kept] = chosen;
        G.symbols[kept].name = chosen->name;
        G.symbols[kept].addr = chosen->handler ? hle_adapter_make(chosen->handler, chosen->data) : chosen->data;
        ++kept;
        i = j;
    }
    free(rows);
    G.count = kept;
}

static void ensure(void) { pthread_once(&G.once, build); }

static int by_key(const void* key, const void* elem) {
    return strcmp((const char*)key, (*(const HleSymbol* const*)elem)->name);
}

static long index_of(const char* name) {
    ensure();
    const HleSymbol** f = bsearch(name, G.entries, G.count, sizeof *G.entries, by_key);
    return f ? (long)(f - G.entries) : -1;
}

const HleSymbol* gnx_find(const char* name) {
    long i = name ? index_of(name) : -1;
    return i < 0 ? NULL : G.entries[i];
}

void* gnx_address(const char* name) {
    long i = name ? index_of(name) : -1;
    return i < 0 ? NULL : G.symbols[i].addr;
}

const SoSymbol* gles_nx_symbols(size_t* count) {
    ensure();
    if (count) *count = G.count;
    return G.symbols;
}

void gnx_window_size(int* width, int* height) {
    if (width) *width = atomic_load(&G.width);
    if (height) *height = atomic_load(&G.height);
}

void gles_nx_set_window_size(int width, int height) {
    atomic_store(&G.width, width > 0 ? width : 1280);
    atomic_store(&G.height, height > 0 ? height : 720);
}

static char native_window_token;
void* gles_nx_native_window(void) { return &native_window_token; }

void gles_nx_shutdown(void) { gles2_shutdown(); }
