// SPDX-License-Identifier: MIT
// Native loader for Android AArch64 shared libraries on Horizon: see so_loader.h.
#include "so_loader.h"

#include <switch.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- ELF64 (only what the loader reads) ----

typedef struct {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} Elf64Ehdr;

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} Elf64Phdr;

typedef struct {
    int64_t tag;
    uint64_t val;
} Elf64Dyn;

typedef struct {
    uint32_t name;
    uint8_t info, other;
    uint16_t shndx;
    uint64_t value, size;
} Elf64Sym;

typedef struct {
    uint64_t offset, info;
    int64_t addend;
} Elf64Rela;

enum {
    ET_DYN = 3,
    EM_AARCH64 = 183,
    PT_LOAD = 1,
    PT_DYNAMIC = 2,
    PT_TLS = 7,
    PF_X = 1,
    PF_W = 2,
    PF_R = 4,
    DT_NULL = 0,
    DT_NEEDED = 1,
    DT_PLTRELSZ = 2,
    DT_STRTAB = 5,
    DT_SYMTAB = 6,
    DT_RELA = 7,
    DT_RELASZ = 8,
    DT_RELAENT = 9,
    DT_STRSZ = 10,
    DT_INIT = 12,
    DT_REL = 17,
    DT_PLTREL = 20,
    DT_TEXTREL = 22,
    DT_JMPREL = 23,
    DT_INIT_ARRAY = 25,
    DT_INIT_ARRAYSZ = 27,
    DT_RELRSZ = 35,
    DT_RELR = 36,
    DT_GNU_HASH = 0x6ffffef5,
    DT_ANDROID_REL = 0x6000000f,
    DT_ANDROID_RELA = 0x60000011,
    DT_ANDROID_RELR = 0x6fffe000,
    STB_LOCAL = 0,
    STB_WEAK = 2,
    STT_OBJECT = 1,
    STT_TLS = 6,
    R_AARCH64_NONE = 0,
    R_AARCH64_ABS64 = 257,
    R_AARCH64_GLOB_DAT = 1025,
    R_AARCH64_JUMP_SLOT = 1026,
    R_AARCH64_RELATIVE = 1027,
    R_AARCH64_IRELATIVE = 1032,
};

#define ELF_ST_BIND(i) ((i) >> 4)
#define ELF_ST_TYPE(i) ((i)&0xf)
#define ELF_R_SYM(i) ((uint32_t)((i) >> 32))
#define ELF_R_TYPE(i) ((uint32_t)(i))

#define PAGE 0x1000ull
#define ALIGN_DOWN(x, a) ((x) & ~((uint64_t)(a)-1))
#define ALIGN_UP(x, a) ALIGN_DOWN((x) + (a)-1, a)

// ---- module ----

// a range of the process made executable: written at src, then moved to dst with svcMapProcessCodeMemory
typedef struct {
    uint8_t* src;
    uint8_t* dst;
    size_t size;
    VirtmemReservation* rv;
    bool mapped;
} CodeRegion;

struct SoModule {
    char name[64];
    CodeRegion image;
    CodeRegion stubs;
    uint8_t* img; // image.src while loading, image.dst once mapped
    uint64_t dynsym_off, dynstr_off, gnu_hash_off;
    uint32_t nsyms;
    SoInfo info;
    char** unresolved;
    uint32_t nunresolved;
    uint32_t trap_base; // index of this module's first trap in the global trap table
    void* phdr;         // a copy of the program headers, for dl_iterate_phdr
    uint16_t phnum;
    SoModule* next;
};

static SoLogFn g_log;
static const SoSymbol* g_host;
static size_t g_host_count;
static SoModule* g_modules;

// every trap stub, across modules: the name it stands for, for the handler's log
enum { MAX_TRAPS = 65536 };
static const char* g_trap_names[MAX_TRAPS];
static uint32_t g_trap_count;
static volatile uint32_t g_trap_hits;

#define LOG(...)                       \
    do {                               \
        if (g_log) g_log(__VA_ARGS__); \
    } while (0)

void so_set_log(SoLogFn fn) { g_log = fn; }

// the host table, sorted by name for bsearch; where a name appears twice the earlier entry wins
typedef struct {
    const char* name;
    void* addr;
    size_t order;
} HostEntry;
static HostEntry* g_host_sorted;

static int host_cmp(const void* a, const void* b) {
    const HostEntry *x = a, *y = b;
    int c = strcmp(x->name, y->name);
    return c ? c : (x->order < y->order ? -1 : x->order > y->order);
}

void so_set_host_symbols(const SoSymbol* table, size_t count) {
    g_host = table;
    g_host_count = count;
    free(g_host_sorted);
    g_host_sorted = malloc((count ? count : 1) * sizeof *g_host_sorted);
    for (size_t i = 0; i < count; i++) g_host_sorted[i] = (HostEntry){table[i].name, table[i].addr, i};
    qsort(g_host_sorted, count, sizeof *g_host_sorted, host_cmp);
}

// ---- code regions ----

static bool region_alloc(CodeRegion* r, size_t size) {
    memset(r, 0, sizeof *r);
    r->size = ALIGN_UP(size, PAGE);
    r->src = memalign(PAGE, r->size);
    if (!r->src) {
        LOG("so: out of memory for %zu bytes\n", r->size);
        return false;
    }
    memset(r->src, 0, r->size);
    virtmemLock();
    r->dst = virtmemFindCodeMemory(r->size, 0x4000);
    if (r->dst) r->rv = virtmemAddReservation(r->dst, r->size);
    virtmemUnlock();
    if (!r->dst || !r->rv) {
        LOG("so: no address space for %zu bytes\n", r->size);
        free(r->src);
        r->src = NULL;
        return false;
    }
    return true;
}

static bool set_perm(CodeRegion* r, uint64_t off, uint64_t size, u32 perm) {
    if (!size) return true;
    Result rc = svcSetProcessMemoryPermission(envGetOwnProcessHandle(), (u64)(r->dst + off), size, perm);
    if (R_FAILED(rc)) {
        LOG("so: svcSetProcessMemoryPermission(+0x%llx, 0x%llx, %u) = 0x%x\n", (unsigned long long)off,
            (unsigned long long)size, perm, rc);
        return false;
    }
    return true;
}

// moves src to dst; src is inaccessible afterwards
static bool region_map(CodeRegion* r) {
    armDCacheFlush(r->src, r->size);
    Result rc = svcMapProcessCodeMemory(envGetOwnProcessHandle(), (u64)r->dst, (u64)r->src, r->size);
    if (R_FAILED(rc)) {
        LOG("so: svcMapProcessCodeMemory(%p <- %p, 0x%zx) = 0x%x\n", r->dst, r->src, r->size, rc);
        return false;
    }
    r->mapped = true;
    return true;
}

static void region_free(CodeRegion* r) {
    if (r->mapped) {
        Result rc = svcUnmapProcessCodeMemory(envGetOwnProcessHandle(), (u64)r->dst, (u64)r->src, r->size);
        if (R_FAILED(rc)) {
            // the heap pages stay with the code mapping: leak them rather than reuse them
            LOG("so: svcUnmapProcessCodeMemory(%p) = 0x%x, leaking 0x%zx bytes\n", r->dst, rc, r->size);
            r->src = NULL;
        }
    }
    if (r->rv) {
        virtmemLock();
        virtmemRemoveReservation(r->rv);
        virtmemUnlock();
    }
    free(r->src);
    memset(r, 0, sizeof *r);
}

// ---- symbols ----

static uint32_t gnu_hash(const char* s) {
    uint32_t h = 5381;
    for (; *s; s++) h = h * 33 + (uint8_t)*s;
    return h;
}

static const Elf64Sym* mod_syms(const SoModule* m) { return (const Elf64Sym*)(m->img + m->dynsym_off); }
static const char* mod_strs(const SoModule* m) { return (const char*)(m->img + m->dynstr_off); }

// the number of dynamic symbols, from the GNU hash table (the dynamic section doesn't say)
static uint32_t gnu_hash_nsyms(const uint32_t* h) {
    uint32_t nbuckets = h[0], symoffset = h[1], bloom = h[2];
    const uint32_t* buckets = h + 4 + bloom * 2; // 64-bit bloom words
    const uint32_t* chain = buckets + nbuckets;
    uint32_t last = 0;
    for (uint32_t i = 0; i < nbuckets; i++)
        if (buckets[i] > last) last = buckets[i];
    if (last < symoffset) return symoffset;
    while (!(chain[last - symoffset] & 1)) last++;
    return last + 1;
}

static const Elf64Sym* mod_lookup(const SoModule* m, const char* name) {
    if (!m->gnu_hash_off) return NULL;
    const uint32_t* h = (const uint32_t*)(m->img + m->gnu_hash_off);
    uint32_t nbuckets = h[0], symoffset = h[1], bloom_size = h[2], bloom_shift = h[3];
    const uint64_t* bloom = (const uint64_t*)(h + 4);
    const uint32_t* buckets = h + 4 + bloom_size * 2;
    const uint32_t* chain = buckets + nbuckets;
    uint32_t hash = gnu_hash(name);
    uint64_t word = bloom[(hash / 64) % bloom_size];
    uint64_t mask = (1ull << (hash % 64)) | (1ull << ((hash >> bloom_shift) % 64));
    if ((word & mask) != mask) return NULL;
    uint32_t i = buckets[hash % nbuckets];
    if (i < symoffset) return NULL;
    const Elf64Sym* syms = mod_syms(m);
    const char* strs = mod_strs(m);
    for (;; i++) {
        uint32_t c = chain[i - symoffset];
        if ((c | 1) == (hash | 1) && !strcmp(strs + syms[i].name, name)) {
            const Elf64Sym* s = &syms[i];
            if (s->shndx != 0 && ELF_ST_BIND(s->info) != STB_LOCAL) return s;
        }
        if (c & 1) return NULL;
    }
}

static void* host_lookup(const char* name) {
    size_t lo = 0, hi = g_host_count;
    while (lo < hi) { // the first entry of the name
        size_t mid = (lo + hi) / 2;
        if (strcmp(g_host_sorted[mid].name, name) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < g_host_count && !strcmp(g_host_sorted[lo].name, name) ? g_host_sorted[lo].addr : NULL;
}

void* so_host_lookup(const char* name) { return host_lookup(name); }

void* so_sym(SoModule* m, const char* name) {
    const Elf64Sym* s = mod_lookup(m, name);
    return s ? m->img + s->value : NULL;
}

// ---- trap stubs ----

// called by a trap stub with its global index; returns 0 to the guest that called the missing import
static uint64_t trap_handler(uint64_t index) {
    uint32_t n = __atomic_add_fetch(&g_trap_hits, 1, __ATOMIC_RELAXED);
    if (n <= 64 || (n & (n - 1)) == 0)
        LOG("so: call to unresolved import %s (hit %u)\n",
            index < g_trap_count ? g_trap_names[index] : "?", n);
    return 0;
}

uint32_t so_trap_hits(void) { return g_trap_hits; }

enum { STUB_COMMON = 32, STUB_SIZE = 8 };

// common:  mov x0, x17 ; ldr x16, =trap_handler ; br x16
// stub i:  movz w17, #(trap_base + i) ; b common
static bool make_stubs(SoModule* m) {
    if (!m->nunresolved) return true;
    if (g_trap_count + m->nunresolved > MAX_TRAPS) {
        LOG("so: too many unresolved imports\n");
        return false;
    }
    if (!region_alloc(&m->stubs, STUB_COMMON + (size_t)m->nunresolved * STUB_SIZE)) return false;
    uint32_t* code = (uint32_t*)m->stubs.src;
    code[0] = 0xAA1103E0;                         // mov x0, x17
    code[1] = 0x58000000 | (3u << 5) | 16;        // ldr x16, #12 (the literal at +16)
    code[2] = 0xD61F0200;                         // br x16
    code[3] = 0xD503201F;                         // nop
    *(uint64_t*)(m->stubs.src + 16) = (uint64_t)(uintptr_t)trap_handler;
    m->trap_base = g_trap_count;
    for (uint32_t i = 0; i < m->nunresolved; i++) {
        uint32_t index = m->trap_base + i;
        uint32_t* s = (uint32_t*)(m->stubs.src + STUB_COMMON + i * STUB_SIZE);
        s[0] = 0x52800000 | ((index & 0xFFFF) << 5) | 17; // movz w17, #index
        int64_t rel = -(int64_t)(STUB_COMMON + i * STUB_SIZE + 4);
        s[1] = 0x14000000 | (uint32_t)((rel >> 2) & 0x03FFFFFF); // b common
        g_trap_names[index] = m->unresolved[i];
    }
    g_trap_count += m->nunresolved;
    if (!region_map(&m->stubs)) return false;
    if (!set_perm(&m->stubs, 0, m->stubs.size, Perm_Rx)) return false;
    armICacheInvalidate(m->stubs.dst, m->stubs.size);
    return true;
}

static uint64_t stub_addr(const SoModule* m, uint32_t i) {
    return (uint64_t)(uintptr_t)(m->stubs.dst + STUB_COMMON + i * STUB_SIZE);
}

// ---- loading ----

typedef struct {
    uint64_t rela, relasz, jmprel, pltrelsz, init, init_array, init_arraysz;
} DynInfo;

// a zero page that unresolved data imports point at
static uint8_t g_zero_data[4096] __attribute__((aligned(4096)));

// resolved[i]: the address symbol i binds to. Marks undefined symbols that need a trap stub with UINT64_MAX, then
// make_stubs gives each one its stub.
static uint64_t* resolve_symbols(SoModule* m, const Elf64Rela* const* tables, const uint64_t* counts, int ntables) {
    uint64_t* resolved = calloc(m->nsyms ? m->nsyms : 1, sizeof *resolved);
    uint8_t* seen = calloc(m->nsyms ? m->nsyms : 1, 1);
    if (!resolved || !seen) {
        free(resolved);
        free(seen);
        return NULL;
    }
    const Elf64Sym* syms = mod_syms(m);
    const char* strs = mod_strs(m);
    uint32_t cap = 0;
    for (int t = 0; t < ntables; t++)
        for (uint64_t k = 0; k < counts[t]; k++) {
            uint32_t si = ELF_R_SYM(tables[t][k].info);
            if (!si || si >= m->nsyms || seen[si]) continue;
            seen[si] = 1;
            const Elf64Sym* s = &syms[si];
            const char* name = strs + s->name;
            if (s->shndx != 0) { // defined here: bionic finds the library's own definition first
                resolved[si] = (uint64_t)(uintptr_t)(m->image.dst + s->value);
                continue;
            }
            m->info.imports++;
            void* host = host_lookup(name);
            if (host) {
                resolved[si] = (uint64_t)(uintptr_t)host;
                m->info.from_host++;
                continue;
            }
            const Elf64Sym* other = NULL;
            SoModule* om = g_modules;
            for (; om; om = om->next)
                if ((other = mod_lookup(om, name))) break;
            if (other) {
                resolved[si] = (uint64_t)(uintptr_t)(om->img + other->value);
                m->info.from_module++;
                continue;
            }
            if (ELF_ST_BIND(s->info) == STB_WEAK) {
                resolved[si] = 0;
                m->info.weak_null++;
                continue;
            }
            if (ELF_ST_TYPE(s->info) == STT_OBJECT) {
                LOG("so: %s: unresolved data import %s -> zero page\n", m->name, name);
                resolved[si] = (uint64_t)(uintptr_t)g_zero_data;
                m->info.unresolved++;
                continue;
            }
            if (m->nunresolved == cap) {
                cap = cap ? cap * 2 : 64;
                m->unresolved = realloc(m->unresolved, cap * sizeof *m->unresolved);
            }
            resolved[si] = UINT64_MAX - m->nunresolved; // stub index, fixed up below
            m->unresolved[m->nunresolved++] = strdup(name);
            m->info.unresolved++;
        }
    free(seen);
    return resolved;
}

static bool apply_relocs(SoModule* m, const Elf64Rela* r, uint64_t n, const uint64_t* resolved, bool* has_irelative) {
    uint64_t base = (uint64_t)(uintptr_t)m->image.dst;
    for (uint64_t k = 0; k < n; k++) {
        uint32_t type = ELF_R_TYPE(r[k].info), si = ELF_R_SYM(r[k].info);
        if (type == R_AARCH64_NONE) continue;
        if (r[k].offset + 8 > m->image.size) {
            LOG("so: %s: relocation at 0x%llx outside the image\n", m->name, (unsigned long long)r[k].offset);
            return false;
        }
        uint64_t* where = (uint64_t*)(m->image.src + r[k].offset);
        switch (type) {
        case R_AARCH64_RELATIVE: *where = base + r[k].addend; break;
        case R_AARCH64_ABS64:
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_JUMP_SLOT: {
            uint64_t s = si < m->nsyms ? resolved[si] : 0;
            *where = s ? s + r[k].addend : 0; // a weak symbol left null stays null, whatever the addend
            break;
        }
        case R_AARCH64_IRELATIVE: *has_irelative = true; break; // after mapping: its resolver must run
        default:
            LOG("so: %s: unsupported relocation type %u at 0x%llx\n", m->name, type, (unsigned long long)r[k].offset);
            return false;
        }
        m->info.relocs++;
    }
    return true;
}

static void apply_irelative(SoModule* m, const Elf64Rela* r, uint64_t n) {
    uint64_t base = (uint64_t)(uintptr_t)m->image.dst;
    for (uint64_t k = 0; k < n; k++)
        if (ELF_R_TYPE(r[k].info) == R_AARCH64_IRELATIVE) {
            uint64_t (*resolver)(void) = (uint64_t(*)(void))(uintptr_t)(base + r[k].addend);
            *(uint64_t*)(m->image.dst + r[k].offset) = resolver();
        }
}

static u32 seg_perm(uint32_t flags) {
    if (flags & PF_X) return Perm_Rx;
    if (flags & PF_W) return Perm_Rw;
    return Perm_R;
}

// gives each page the permission of the segments on it: executable first, as the kernel refuses W to X
static bool apply_permissions(SoModule* m, const Elf64Phdr* ph, int phnum) {
    size_t npages = m->image.size / PAGE;
    uint8_t* perm = calloc(npages, 1); // 0: none yet
    if (!perm) return false;
    bool ok = true;
    for (int i = 0; i < phnum; i++) {
        if (ph[i].type != PT_LOAD) continue;
        uint64_t lo = ALIGN_DOWN(ph[i].vaddr, PAGE) / PAGE, hi = ALIGN_UP(ph[i].vaddr + ph[i].memsz, PAGE) / PAGE;
        u32 p = seg_perm(ph[i].flags);
        for (uint64_t pg = lo; pg < hi && pg < npages; pg++) {
            if (perm[pg] && perm[pg] != p) {
                bool wx = (perm[pg] | p) & Perm_W && (perm[pg] | p) & Perm_X;
                if (wx) {
                    LOG("so: %s: page 0x%llx is both writable and executable\n", m->name,
                        (unsigned long long)(pg * PAGE));
                    ok = false;
                }
                p = perm[pg] | p; // R + RX = RX, R + RW = RW
            }
            perm[pg] = (uint8_t)p;
        }
    }
    static const u32 order[] = {Perm_Rx, Perm_R, Perm_Rw};
    for (int o = 0; ok && o < 3; o++)
        for (size_t pg = 0; pg < npages && ok;) {
            if ((perm[pg] ? perm[pg] : Perm_R) != order[o]) {
                pg++;
                continue;
            }
            size_t start = pg;
            while (pg < npages && (perm[pg] ? perm[pg] : Perm_R) == order[o]) pg++;
            ok = set_perm(&m->image, start * PAGE, (pg - start) * PAGE, order[o]);
        }
    free(perm);
    return ok;
}

static void run_init(SoModule* m, const DynInfo* d) {
    static char* argv[] = {"app_process64", NULL};
    static char* envp[] = {NULL};
    if (d->init) ((void (*)(int, char**, char**))(uintptr_t)(m->image.dst + d->init))(1, argv, envp);
    if (d->init_array) {
        const uint64_t* fns = (const uint64_t*)(m->image.dst + d->init_array);
        for (uint64_t i = 0; i < d->init_arraysz / 8; i++)
            if (fns[i] && fns[i] != UINT64_MAX) ((void (*)(int, char**, char**))(uintptr_t)fns[i])(1, argv, envp);
    }
}

SoModule* so_load_memory(const char* name, const void* data, size_t size, bool init) {
    u64 t0 = armTicksToNs(armGetSystemTick());
    const uint8_t* file = data;
    const Elf64Ehdr* eh = data;
    if (size < sizeof *eh || memcmp(eh->ident, "\x7f" "ELF\x02\x01", 6) || eh->type != ET_DYN ||
        eh->machine != EM_AARCH64 || eh->phoff + (uint64_t)eh->phnum * sizeof(Elf64Phdr) > size) {
        LOG("so: %s: not an AArch64 shared library\n", name);
        return NULL;
    }
    const Elf64Phdr* ph = (const Elf64Phdr*)(file + eh->phoff);

    uint64_t span = 0, dyn_vaddr = 0;
    for (int i = 0; i < eh->phnum; i++) {
        if (ph[i].type == PT_LOAD) {
            if (ph[i].offset + ph[i].filesz > size || ph[i].filesz > ph[i].memsz) {
                LOG("so: %s: segment %d outside the file\n", name, i);
                return NULL;
            }
            if (ph[i].vaddr + ph[i].memsz > span) span = ph[i].vaddr + ph[i].memsz;
        } else if (ph[i].type == PT_DYNAMIC) {
            dyn_vaddr = ph[i].vaddr;
        } else if (ph[i].type == PT_TLS) {
            LOG("so: %s: ELF TLS (PT_TLS) is not supported\n", name);
            return NULL;
        }
    }
    if (!span || !dyn_vaddr) {
        LOG("so: %s: no loadable segments or no dynamic section\n", name);
        return NULL;
    }

    SoModule* m = calloc(1, sizeof *m);
    if (!m) return NULL;
    snprintf(m->name, sizeof m->name, "%s", name);
    if (!region_alloc(&m->image, span)) goto fail;
    m->img = m->image.src;
    for (int i = 0; i < eh->phnum; i++)
        if (ph[i].type == PT_LOAD) memcpy(m->image.src + ph[i].vaddr, file + ph[i].offset, ph[i].filesz);

    DynInfo d = {0};
    for (const Elf64Dyn* dyn = (const Elf64Dyn*)(m->img + dyn_vaddr); dyn->tag != DT_NULL; dyn++) {
        switch (dyn->tag) {
        case DT_SYMTAB: m->dynsym_off = dyn->val; break;
        case DT_STRTAB: m->dynstr_off = dyn->val; break;
        case DT_GNU_HASH: m->gnu_hash_off = dyn->val; break;
        case DT_RELA: d.rela = dyn->val; break;
        case DT_RELASZ: d.relasz = dyn->val; break;
        case DT_JMPREL: d.jmprel = dyn->val; break;
        case DT_PLTRELSZ: d.pltrelsz = dyn->val; break;
        case DT_PLTREL:
            if (dyn->val != DT_RELA) {
                LOG("so: %s: PLT relocations are not RELA\n", name);
                goto fail;
            }
            break;
        case DT_INIT: d.init = dyn->val; break;
        case DT_INIT_ARRAY: d.init_array = dyn->val; break;
        case DT_INIT_ARRAYSZ: d.init_arraysz = dyn->val; break;
        case DT_REL:
        case DT_RELR:
        case DT_ANDROID_REL:
        case DT_ANDROID_RELA:
        case DT_ANDROID_RELR:
            LOG("so: %s: relocation format (dynamic tag 0x%llx) is not supported\n", name,
                (unsigned long long)dyn->tag);
            goto fail;
        case DT_TEXTREL: LOG("so: %s: text relocations are not supported\n", name); goto fail;
        }
    }
    if (!m->dynsym_off || !m->dynstr_off || !m->gnu_hash_off) {
        LOG("so: %s: no dynamic symbols or no GNU hash table\n", name);
        goto fail;
    }
    m->nsyms = gnu_hash_nsyms((const uint32_t*)(m->img + m->gnu_hash_off));

    const Elf64Rela* tables[2] = {(const Elf64Rela*)(m->img + d.rela), (const Elf64Rela*)(m->img + d.jmprel)};
    uint64_t counts[2] = {d.rela ? d.relasz / sizeof(Elf64Rela) : 0, d.jmprel ? d.pltrelsz / sizeof(Elf64Rela) : 0};
    uint64_t* resolved = resolve_symbols(m, tables, counts, 2);
    if (!resolved) goto fail;
    if (!make_stubs(m)) {
        free(resolved);
        goto fail;
    }
    for (uint32_t i = 0; i < m->nsyms; i++)
        if (resolved[i] > UINT64_MAX - m->nunresolved) resolved[i] = stub_addr(m, (uint32_t)(UINT64_MAX - resolved[i]));
    bool has_irelative = false;
    bool ok = apply_relocs(m, tables[0], counts[0], resolved, &has_irelative) &&
              apply_relocs(m, tables[1], counts[1], resolved, &has_irelative);
    free(resolved);
    if (!ok) goto fail;

    // the relocation tables are read again for IRELATIVE: keep their offsets, as src goes away
    uint64_t rela_off = d.rela, jmprel_off = d.jmprel;
    if (!region_map(&m->image)) goto fail;
    m->img = m->image.dst;
    if (!apply_permissions(m, ph, eh->phnum)) goto fail;
    if (has_irelative) {
        apply_irelative(m, (const Elf64Rela*)(m->img + rela_off), counts[0]);
        apply_irelative(m, (const Elf64Rela*)(m->img + jmprel_off), counts[1]);
    }
    armICacheInvalidate(m->image.dst, m->image.size);

    m->info.base = (uint64_t)(uintptr_t)m->image.dst;
    m->info.span = m->image.size;
    m->info.load_us = (armTicksToNs(armGetSystemTick()) - t0) / 1000;
    m->phdr = malloc((size_t)eh->phnum * sizeof(Elf64Phdr));
    if (m->phdr) memcpy(m->phdr, ph, (size_t)eh->phnum * sizeof(Elf64Phdr));
    m->phnum = m->phdr ? eh->phnum : 0;
    m->next = g_modules;
    g_modules = m;
    LOG("so: %s at %p (0x%llx bytes): %u relocs, %u imports (%u host, %u modules, %u weak null, %u unresolved), "
        "%llu us\n",
        m->name, m->image.dst, (unsigned long long)m->info.span, m->info.relocs, m->info.imports, m->info.from_host,
        m->info.from_module, m->info.weak_null, m->info.unresolved, (unsigned long long)m->info.load_us);
    if (init) run_init(m, &d);
    return m;

fail:
    so_unload(m);
    return NULL;
}

SoModule* so_load_file(const char* name, const char* path, bool init) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        LOG("so: cannot open %s\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = size > 0 ? malloc(size) : NULL;
    bool ok = data && fread(data, 1, size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        LOG("so: cannot read %s\n", path);
        free(data);
        return NULL;
    }
    SoModule* m = so_load_memory(name, data, size, init);
    free(data);
    return m;
}

void so_unload(SoModule* m) {
    if (!m) return;
    for (SoModule** p = &g_modules; *p; p = &(*p)->next)
        if (*p == m) {
            *p = m->next;
            break;
        }
    // the trap names stay: a stub may still be called through a pointer kept elsewhere
    region_free(&m->stubs);
    region_free(&m->image);
    free(m->unresolved);
    free(m->phdr);
    free(m);
}

const SoInfo* so_info(const SoModule* m) { return &m->info; }
const char* so_name(const SoModule* m) { return m->name; }
uint32_t so_unresolved_count(const SoModule* m) { return m->nunresolved; }
const char* so_unresolved_name(const SoModule* m, uint32_t i) { return i < m->nunresolved ? m->unresolved[i] : NULL; }

// ---- queries for the dynamic linker's API ----

SoModule* so_find(const char* name) {
    for (SoModule* m = g_modules; m; m = m->next)
        if (!strcmp(m->name, name)) return m;
    return NULL;
}

SoModule* so_containing(const void* addr) {
    uintptr_t a = (uintptr_t)addr;
    for (SoModule* m = g_modules; m; m = m->next)
        if (a >= (uintptr_t)m->image.dst && a < (uintptr_t)m->image.dst + m->image.size) return m;
    return NULL;
}

int so_foreach(int (*fn)(SoModule* m, void* ctx), void* ctx) {
    SoModule* list[256];
    int n = 0;
    for (SoModule* m = g_modules; m && n < 256; m = m->next) list[n++] = m;
    for (int i = n - 1; i >= 0; i--) {
        int r = fn(list[i], ctx);
        if (r) return r;
    }
    return 0;
}

const void* so_phdr(const SoModule* m, uint16_t* count) {
    *count = m->phnum;
    return m->phdr;
}

bool so_symbol_at(const SoModule* m, const void* addr, const char** name, void** sym) {
    uint64_t off = (uint64_t)((uintptr_t)addr - (uintptr_t)m->img), best = 0;
    const Elf64Sym* syms = mod_syms(m);
    const Elf64Sym* found = NULL;
    for (uint32_t i = 1; i < m->nsyms; i++) {
        const Elf64Sym* s = &syms[i];
        if (!s->shndx || !s->value || s->value > off) continue;
        if (s->value + (s->size ? s->size : 1) <= off && s->size) continue; // past a sized symbol's end
        if (!found || s->value > best) {
            found = s;
            best = s->value;
        }
    }
    if (!found) return false;
    *name = mod_strs(m) + found->name;
    *sym = m->img + found->value;
    return true;
}
