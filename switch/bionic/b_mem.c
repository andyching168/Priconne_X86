// SPDX-License-Identifier: MIT
// mmap and its kin over the heap. Horizon gives a homebrew no lazily committed anonymous memory (svcMapPhysicalMemory
// needs a system resource the process lacks), so every mapping is committed heap memory: page aligned, zeroed, kept
// in a table so that munmap, MAP_FIXED and mremap find it. Protections are not enforced (the heap is read-write).
#include "bionic_internal.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { LPROT_NONE = 0, LMAP_SHARED = 1, LMAP_PRIVATE = 2, LMAP_FIXED = 0x10, LMAP_ANONYMOUS = 0x20,
       LMREMAP_MAYMOVE = 1, LMADV_DONTNEED = 4, LMADV_FREE = 8 };
#define LMAP_FAILED ((void*)-1)
#define PAGE 0x1000ul

typedef struct {
    uintptr_t base;
    size_t size;
} Region;

static Region* g_regions;
static size_t g_nregions, g_cap;
static Mutex g_lock;
static size_t g_mapped_bytes, g_peak_bytes;

static Region* find_region(uintptr_t addr) {
    for (size_t i = 0; i < g_nregions; i++)
        if (addr >= g_regions[i].base && addr < g_regions[i].base + g_regions[i].size) return &g_regions[i];
    return NULL;
}

static void add_region(uintptr_t base, size_t size) {
    if (g_nregions == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 256;
        g_regions = realloc(g_regions, g_cap * sizeof *g_regions);
    }
    g_regions[g_nregions++] = (Region){base, size};
    g_mapped_bytes += size;
    if (g_mapped_bytes > g_peak_bytes) g_peak_bytes = g_mapped_bytes;
}

static void remove_region(Region* r) {
    g_mapped_bytes -= r->size;
    *r = g_regions[--g_nregions];
}

static void* b_mmap(void* addr, size_t len, int prot, int flags, int fd, long off) {
    (void)prot;
    if (!len) {
        berr(L_EINVAL);
        return LMAP_FAILED;
    }
    size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    void* p;
    if (flags & LMAP_FIXED) {
        // only inside a mapping the guest already has: there is no address space to place one at will
        Region* r = find_region((uintptr_t)addr);
        if (!r || (uintptr_t)addr + size > r->base + r->size) {
            mutexUnlock(&g_lock);
            BLOG("bionic: mmap MAP_FIXED at %p (+0x%zx) outside any mapping\n", addr, size);
            berr(L_ENOMEM);
            return LMAP_FAILED;
        }
        p = addr;
        memset(p, 0, size);
    } else {
        p = memalign(PAGE, size);
        if (!p) {
            mutexUnlock(&g_lock);
            BLOG("bionic: mmap of 0x%zx bytes: out of memory (%zu MiB mapped)\n", size, g_mapped_bytes >> 20);
            berr(L_ENOMEM);
            return LMAP_FAILED;
        }
        memset(p, 0, size);
        add_region((uintptr_t)p, size);
        if (size >= (64ul << 20)) BLOG("bionic: mmap of %zu MiB (prot %d): committed heap\n", size >> 20, prot);
    }
    mutexUnlock(&g_lock);
    if (!(flags & LMAP_ANONYMOUS) && fd >= 0) {
        // a file mapping is a copy: MAP_SHARED writes never reach the file
        off_t cur = lseek(fd, 0, SEEK_CUR);
        if (lseek(fd, off, SEEK_SET) >= 0) {
            size_t done = 0;
            while (done < len) {
                ssize_t r = read(fd, (char*)p + done, len - done);
                if (r <= 0) break;
                done += (size_t)r;
            }
        }
        lseek(fd, cur, SEEK_SET);
    }
    return p;
}

static int b_munmap(void* addr, size_t len) {
    size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    Region* r = find_region((uintptr_t)addr);
    if (r && r->base == (uintptr_t)addr && size >= r->size) {
        void* base = (void*)r->base;
        remove_region(r);
        mutexUnlock(&g_lock);
        free(base);
        return 0;
    }
    // part of a mapping: its memory stays allocated, zeroed as a fresh mapping of it would read
    if (r) memset(addr, 0, size < r->base + r->size - (uintptr_t)addr ? size : r->base + r->size - (uintptr_t)addr);
    mutexUnlock(&g_lock);
    return 0;
}

static void* b_mremap(void* old, size_t old_size, size_t new_size, int flags, void* new_addr) {
    (void)new_addr;
    size_t want = (new_size + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    Region* r = find_region((uintptr_t)old);
    if (r && want <= r->size) {
        mutexUnlock(&g_lock);
        return old;
    }
    mutexUnlock(&g_lock);
    if (!(flags & LMREMAP_MAYMOVE)) {
        berr(L_ENOMEM);
        return LMAP_FAILED;
    }
    void* p = b_mmap(NULL, new_size, 3, LMAP_PRIVATE | LMAP_ANONYMOUS, -1, 0);
    if (p == LMAP_FAILED) return p;
    memcpy(p, old, old_size < new_size ? old_size : new_size);
    b_munmap(old, old_size);
    return p;
}

static int b_mprotect(void* addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
static int b_madvise(void* addr, size_t len, int advice) {
    if (advice == LMADV_DONTNEED) { // Linux: the pages read as zero afterwards, and garbage collectors rely on it
        mutexLock(&g_lock);
        Region* r = find_region((uintptr_t)addr);
        if (r) {
            size_t max = r->base + r->size - (uintptr_t)addr;
            memset(addr, 0, len < max ? len : max);
        }
        mutexUnlock(&g_lock);
    }
    return 0;
}
static int b_msync(void* a, size_t l, int f) { (void)a; (void)l; (void)f; return 0; }
static int b_mlock(const void* a, size_t l) { (void)a; (void)l; return 0; }
static int b_munlock(const void* a, size_t l) { (void)a; (void)l; return 0; }
static int b_mincore(void* a, size_t l, unsigned char* v) {
    (void)a;
    memset(v, 1, (l + PAGE - 1) / PAGE);
    return 0;
}

static size_t b_malloc_usable_size(const void* p) { return malloc_usable_size((void*)p); }
static void* b_memalign(size_t a, size_t n) { return memalign(a, n); }
static void* b_valloc(size_t n) { return memalign(PAGE, n); }
static void* b_pvalloc(size_t n) { return memalign(PAGE, (n + PAGE - 1) & ~(PAGE - 1)); }
static int b_posix_memalign(void** out, size_t align, size_t n) {
    if (align < sizeof(void*) || (align & (align - 1))) return L_EINVAL;
    void* p = memalign(align, n ? n : 1);
    if (!p) return L_ENOMEM;
    *out = p;
    return 0;
}
static void* b_aligned_alloc(size_t a, size_t n) { return memalign(a, n); }
static void* b_reallocarray(void* p, size_t n, size_t s) {
    if (s && n > (size_t)-1 / s) {
        berr(L_ENOMEM);
        return NULL;
    }
    return realloc(p, n * s);
}

size_t bmem_mapped_bytes(void) { return g_mapped_bytes; }
size_t bmem_peak_bytes(void) { return g_peak_bytes; }

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_mem_symbols[] = {
    F(mmap), F(munmap), F(mremap), F(mprotect), F(madvise), F(msync), F(mlock), F(munlock), F(mincore),
    F(malloc_usable_size), F(memalign), F(valloc), F(pvalloc), F(posix_memalign), F(aligned_alloc),
    F(reallocarray), {"mmap64", (void*)b_mmap},
    {NULL, NULL},
};
