// SPDX-License-Identifier: MIT
// mmap and its kin on Horizon:
// - Normal mappings (prot != PROT_NONE, or small) are committed page-aligned heap memory.
// - Large PROT_NONE anonymous reservations (>= 1 MiB, e.g. Unity's 511 MiB Dynamic Heap arenas) reserve virtual
//   address space in Horizon's stack-mirror region (virtmemFindStack + virtmemAddReservation) with ZERO physical RAM,
//   and commit only the sub-ranges activated by mprotect(prot != 0) or mmap(MAP_FIXED, prot != 0) via svcMapMemory.
#include "bionic_internal.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { LPROT_NONE = 0, LMAP_SHARED = 1, LMAP_PRIVATE = 2, LMAP_FIXED = 0x10, LMAP_ANONYMOUS = 0x20,
       LMREMAP_MAYMOVE = 1, LMADV_DONTNEED = 4, LMADV_FREE = 8 };
#define LMAP_FAILED ((void*)-1)
#define PAGE 0x1000ul
#define VIRT_RESERVE_THRESHOLD (1ul << 20)

typedef struct {
    uintptr_t vaddr;
    void*     src;
    size_t    size;
} CommitChunk;

typedef struct {
    uintptr_t           base;
    size_t              size;
    bool                is_virtual;
    VirtmemReservation* rv;
    CommitChunk*        chunks;
    size_t              nchunks;
    size_t              chunk_cap;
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

static Region* add_region(uintptr_t base, size_t size, bool is_virtual, VirtmemReservation* rv) {
    if (g_nregions == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 256;
        g_regions = realloc(g_regions, g_cap * sizeof *g_regions);
    }
    Region* r = &g_regions[g_nregions++];
    *r = (Region){
        .base = base,
        .size = size,
        .is_virtual = is_virtual,
        .rv = rv,
        .chunks = NULL,
        .nchunks = 0,
        .chunk_cap = 0,
    };
    if (!is_virtual) {
        g_mapped_bytes += size;
        if (g_mapped_bytes > g_peak_bytes) g_peak_bytes = g_mapped_bytes;
    }
    return r;
}

static void remove_region(Region* r) {
    if (!r->is_virtual) {
        g_mapped_bytes -= r->size;
    }
    *r = g_regions[--g_nregions];
}

// Commit [start, end) (page-aligned) inside a virtual region, skipping already-committed sub-ranges.
static bool commit_virtual_range(Region* r, uintptr_t start, uintptr_t end) {
    if (start < r->base) start = r->base;
    if (end > r->base + r->size) end = r->base + r->size;
    if (start >= end) return true;

    uintptr_t cur = start;
    while (cur < end) {
        // Find if cur is inside an existing chunk, or find the nearest chunk starting after cur
        uintptr_t next_stop = end;
        bool covered = false;
        for (size_t i = 0; i < r->nchunks; i++) {
            uintptr_t c0 = r->chunks[i].vaddr;
            uintptr_t c1 = c0 + r->chunks[i].size;
            if (cur >= c0 && cur < c1) {
                cur = c1;
                covered = true;
                break;
            }
            if (c0 > cur && c0 < next_stop) {
                next_stop = c0;
            }
        }
        if (covered) continue;

        size_t sz = (size_t)(next_stop - cur);
        void* src = memalign(PAGE, sz);
        if (!src) {
            BLOG("bionic: virtual commit 0x%zx at %p failed (OOM, %zu MiB mapped)\n",
                 sz, (void*)cur, g_mapped_bytes >> 20);
            return false;
        }
        memset(src, 0, sz);
        Handle self = envGetOwnProcessHandle();
        Result rc = svcMapProcessCodeMemory(self, (u64)cur, (u64)(uintptr_t)src, sz);
        if (R_SUCCEEDED(rc)) {
            rc = svcSetProcessMemoryPermission(self, (u64)cur, sz, Perm_Rw);
            if (R_FAILED(rc)) {
                svcUnmapProcessCodeMemory(self, (u64)cur, (u64)(uintptr_t)src, sz);
            }
        }
        if (R_FAILED(rc)) {
            BLOG("bionic: virtual commit(%p, %p, 0x%zx) failed: 0x%x\n", (void*)cur, src, sz, rc);
            free(src);
            return false;
        }
        if (r->nchunks == r->chunk_cap) {
            r->chunk_cap = r->chunk_cap ? r->chunk_cap * 2 : 16;
            r->chunks = realloc(r->chunks, r->chunk_cap * sizeof *r->chunks);
        }
        r->chunks[r->nchunks++] = (CommitChunk){ .vaddr = cur, .src = src, .size = sz };
        g_mapped_bytes += sz;
        if (g_mapped_bytes > g_peak_bytes) g_peak_bytes = g_mapped_bytes;
        cur = next_stop;
    }
    return true;
}

static void zero_virtual_range(Region* r, uintptr_t start, uintptr_t end) {
    for (size_t i = 0; i < r->nchunks; i++) {
        uintptr_t c0 = r->chunks[i].vaddr;
        uintptr_t c1 = c0 + r->chunks[i].size;
        uintptr_t lo = start > c0 ? start : c0;
        uintptr_t hi = end < c1 ? end : c1;
        if (lo < hi) memset((void*)lo, 0, (size_t)(hi - lo));
    }
}

static void release_virtual_region(Region* r) {
    Handle self = envGetOwnProcessHandle();
    for (size_t i = 0; i < r->nchunks; i++) {
        CommitChunk* c = &r->chunks[i];
        svcUnmapProcessCodeMemory(self, (u64)c->vaddr, (u64)(uintptr_t)c->src, c->size);
        free(c->src);
        g_mapped_bytes -= c->size;
    }
    free(r->chunks);
    r->chunks = NULL;
    r->nchunks = 0;
    if (r->rv) {
        virtmemLock();
        virtmemRemoveReservation(r->rv);
        virtmemUnlock();
        r->rv = NULL;
    }
}

static void* b_mmap(void* addr, size_t len, int prot, int flags, int fd, long off) {
    if (!len) {
        berr(L_EINVAL);
        return LMAP_FAILED;
    }
    size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    void* p = NULL;
    if (flags & LMAP_FIXED) {
        Region* r = find_region((uintptr_t)addr);
        if (!r || (uintptr_t)addr + size > r->base + r->size) {
            mutexUnlock(&g_lock);
            BLOG("bionic: mmap MAP_FIXED at %p (+0x%zx) outside any mapping\n", addr, size);
            berr(L_ENOMEM);
            return LMAP_FAILED;
        }
        p = addr;
        if (r->is_virtual) {
            if (prot != LPROT_NONE) {
                if (!commit_virtual_range(r, (uintptr_t)addr, (uintptr_t)addr + size)) {
                    mutexUnlock(&g_lock);
                    berr(L_ENOMEM);
                    return LMAP_FAILED;
                }
                memset(p, 0, size);
            } else {
                zero_virtual_range(r, (uintptr_t)addr, (uintptr_t)addr + size);
            }
        } else {
            memset(p, 0, size);
        }
    } else if (prot == LPROT_NONE && (flags & LMAP_ANONYMOUS) && size >= VIRT_RESERVE_THRESHOLD) {
        // Reserve virtual address space in CodeMemory/ASLR region (500 GiB) with ZERO physical RAM committed!
        virtmemLock();
        void* vbase = virtmemFindCodeMemory(size, 0);
        VirtmemReservation* rv = vbase ? virtmemAddReservation(vbase, size) : NULL;
        virtmemUnlock();
        if (!vbase || !rv) {
            mutexUnlock(&g_lock);
            BLOG("bionic: virtmemFindCodeMemory(0x%zx) failed\n", size);
            berr(L_ENOMEM);
            return LMAP_FAILED;
        }
        add_region((uintptr_t)vbase, size, true, rv);
        p = vbase;
        if (size >= (64ul << 20))
            BLOG("bionic: mmap of %zu MiB (PROT_NONE): virtual reservation at %p (0 MiB RAM)\n", size >> 20, p);
    } else {
        p = memalign(PAGE, size);
        if (!p) {
            mutexUnlock(&g_lock);
            BLOG("bionic: mmap of 0x%zx bytes: out of memory (%zu MiB mapped)\n", size, g_mapped_bytes >> 20);
            berr(L_ENOMEM);
            return LMAP_FAILED;
        }
        memset(p, 0, size);
        add_region((uintptr_t)p, size, false, NULL);
        if (size >= (64ul << 20)) BLOG("bionic: mmap of %zu MiB (prot %d): committed heap\n", size >> 20, prot);
    }
    mutexUnlock(&g_lock);
    if (!(flags & LMAP_ANONYMOUS) && fd >= 0) {
        size_t db_got = 0;
        if (!bionic_db_read_at(fd, p, len, (off_t)off, &db_got)) {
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
    }
    return p;
}

static int b_munmap(void* addr, size_t len) {
    size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    Region* r = find_region((uintptr_t)addr);
    if (r && r->base == (uintptr_t)addr && size >= r->size) {
        if (r->is_virtual) {
            release_virtual_region(r);
            remove_region(r);
            mutexUnlock(&g_lock);
            return 0;
        }
        void* base = (void*)r->base;
        remove_region(r);
        mutexUnlock(&g_lock);
        free(base);
        return 0;
    }
    if (r) {
        uintptr_t start = (uintptr_t)addr;
        uintptr_t end = start + size;
        if (end > r->base + r->size) end = r->base + r->size;
        if (r->is_virtual) {
            // Unmap any committed chunks completely contained in [start, end)
            Handle self = envGetOwnProcessHandle();
            for (size_t i = 0; i < r->nchunks; ) {
                CommitChunk* c = &r->chunks[i];
                if (c->vaddr >= start && c->vaddr + c->size <= end) {
                    svcUnmapProcessCodeMemory(self, (u64)c->vaddr, (u64)(uintptr_t)c->src, c->size);
                    free(c->src);
                    g_mapped_bytes -= c->size;
                    r->chunks[i] = r->chunks[--r->nchunks];
                } else {
                    i++;
                }
            }
            zero_virtual_range(r, start, end);
        } else {
            memset(addr, 0, (size_t)(end - start));
        }
    }
    mutexUnlock(&g_lock);
    return 0;
}

static void* b_mremap(void* old, size_t old_size, size_t new_size, int flags, void* new_addr) {
    (void)new_addr;
    size_t want = (new_size + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    Region* r = find_region((uintptr_t)old);
    if (r && !r->is_virtual && want <= r->size) {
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

static int b_mprotect(void* addr, size_t len, int prot) {
    if (!len) return 0;
    uintptr_t start = (uintptr_t)addr & ~(PAGE - 1);
    uintptr_t end = ((uintptr_t)addr + len + PAGE - 1) & ~(PAGE - 1);
    mutexLock(&g_lock);
    Region* r = find_region(start);
    if (r && r->is_virtual && prot != LPROT_NONE) {
        bool ok = commit_virtual_range(r, start, end);
        mutexUnlock(&g_lock);
        return ok ? 0 : berr(L_ENOMEM);
    }
    mutexUnlock(&g_lock);
    return 0;
}

static int b_madvise(void* addr, size_t len, int advice) {
    if (advice == LMADV_DONTNEED) {
        mutexLock(&g_lock);
        Region* r = find_region((uintptr_t)addr);
        if (r) {
            uintptr_t start = (uintptr_t)addr;
            uintptr_t end = start + len;
            if (end > r->base + r->size) end = r->base + r->size;
            if (r->is_virtual) {
                zero_virtual_range(r, start, end);
            } else {
                memset(addr, 0, (size_t)(end - start));
            }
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
