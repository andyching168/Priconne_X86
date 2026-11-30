// SPDX-License-Identifier: MIT
// libdl over so_loader: dlopen loads an app library from BionicConfig.lib_dir (by its file name, whatever path the
// guest gave), the system's libraries are the layer itself, and dladdr / dl_iterate_phdr describe the loaded images
// (a garbage collector finds its roots in the writable segments dl_iterate_phdr reports).
#include "bionic_internal.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// the handle of every system library: dlsym on it searches the host's symbols
static char g_system_handle;
#define SYSTEM_HANDLE ((void*)&g_system_handle)
#define RTLD_DEFAULT_ ((void*)0)
#define RTLD_NEXT_ ((void*)-1L)

static __thread char t_dlerror[256];
static __thread bool t_has_error;
static RMutex g_dl_lock; // recursive: a library's constructors may dlopen another

static void set_error(const char* fmt, const char* a) {
    snprintf(t_dlerror, sizeof t_dlerror, fmt, a);
    t_has_error = true;
}

static const char* base_name(const char* p) {
    const char* s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static bool is_system_library(const char* name) {
    static const char* const sys[] = {
        "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libEGL.so", "libGLESv1_CM.so",
        "libGLESv2.so", "libGLESv3.so", "libOpenSLES.so", "libmediandk.so", "libz.so", "libstdc++.so",
        "libjnigraphics.so", "libaaudio.so", "libnativewindow.so", "libsync.so", "libc++.so", "libcamera2ndk.so",
        "libbinder_ndk.so", "libvndksupport.so", "libnativehelper.so", "libicuuc.so", "libicui18n.so",
    };
    for (size_t i = 0; i < sizeof sys / sizeof *sys; i++)
        if (!strcmp(name, sys[i])) return true;
    return false;
}

static void* b_dlopen(const char* path, int flags) {
    (void)flags;
    if (!path) return SYSTEM_HANDLE; // the main program: everything
    const char* name = base_name(path);
    if (is_system_library(name)) return SYSTEM_HANDLE;
    // no Vulkan: an engine that probes for it falls back to GLES
    if (!strcmp(name, "libvulkan.so")) {
        set_error("dlopen failed: library \"%s\" not found", name);
        return NULL;
    }
    rmutexLock(&g_dl_lock);
    SoModule* m = so_find(name);
    if (!m) {
        char host[512];
        struct stat st;
        snprintf(host, sizeof host, "%s/%s", g_bionic.lib_dir, name);
        if (stat(host, &st) == 0) {
            BLOG("bionic: dlopen(\"%s\"): loading %s\n", path, host);
            m = so_load_file(name, host, true);
        }
    }
    rmutexUnlock(&g_dl_lock);
    if (!m) set_error("dlopen failed: library \"%s\" not found", path);
    return m;
}

static void* b_android_dlopen_ext(const char* path, int flags, const void* info) {
    (void)info;
    return b_dlopen(path, flags);
}

struct find_ctx {
    const char* name;
    void* addr;
};
static int find_in(SoModule* m, void* p) {
    struct find_ctx* c = p;
    c->addr = so_sym(m, c->name);
    return c->addr != NULL;
}

static void* b_dlsym(void* handle, const char* name) {
    void* r = NULL;
    if (handle == SYSTEM_HANDLE || handle == RTLD_DEFAULT_ || handle == RTLD_NEXT_) {
        r = so_host_lookup(name);
        if (!r) {
            struct find_ctx c = {name, NULL};
            so_foreach(find_in, &c);
            r = c.addr;
        }
    } else {
        r = so_sym(handle, name);
    }
    if (!r) set_error("undefined symbol: %s", name);
    return r;
}

static int b_dlclose(void* handle) { (void)handle; return 0; } // libraries stay: the guest may keep pointers

static char* b_dlerror(void) {
    if (!t_has_error) return NULL;
    t_has_error = false;
    return t_dlerror;
}

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} BDlInfo;

static int b_dladdr(const void* addr, BDlInfo* info) {
    SoModule* m = so_containing(addr);
    if (!m) return 0;
    static __thread char path[256];
    snprintf(path, sizeof path, "/data/app/%s/lib/arm64/%s", g_bionic.package, so_name(m));
    info->dli_fname = path;
    info->dli_fbase = (void*)(uintptr_t)so_info(m)->base;
    const char* sname;
    void* saddr;
    if (so_symbol_at(m, addr, &sname, &saddr)) {
        info->dli_sname = sname;
        info->dli_saddr = saddr;
    } else {
        info->dli_sname = NULL;
        info->dli_saddr = NULL;
    }
    return 1;
}

typedef struct {
    uint64_t dlpi_addr;
    const char* dlpi_name;
    const void* dlpi_phdr;
    uint16_t dlpi_phnum;
    unsigned long long dlpi_adds, dlpi_subs;
    size_t dlpi_tls_modid;
    void* dlpi_tls_data;
} BPhdrInfo;

struct iter_ctx {
    int (*cb)(BPhdrInfo*, size_t, void*);
    void* data;
    unsigned long long count;
};
static int iter_one(SoModule* m, void* p) {
    struct iter_ctx* c = p;
    static __thread char path[256];
    snprintf(path, sizeof path, "/data/app/%s/lib/arm64/%s", g_bionic.package, so_name(m));
    BPhdrInfo info = {0};
    info.dlpi_addr = so_info(m)->base;
    info.dlpi_name = path;
    info.dlpi_phdr = so_phdr(m, &info.dlpi_phnum);
    info.dlpi_adds = info.dlpi_subs = c->count;
    return c->cb(&info, sizeof info, c->data);
}

static int count_one(SoModule* m, void* p) {
    (void)m;
    (*(unsigned long long*)p)++;
    return 0;
}

static int b_dl_iterate_phdr(int (*cb)(BPhdrInfo*, size_t, void*), void* data) {
    struct iter_ctx c = {cb, data, 0};
    // dlpi_adds: how many were loaded, so callers can tell when the list changed
    so_foreach(count_one, &c.count);
    return so_foreach(iter_one, &c);
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_dl_symbols[] = {
    F(dlopen), F(android_dlopen_ext), F(dlsym), F(dlclose), F(dlerror), F(dladdr), F(dl_iterate_phdr),
    {NULL, NULL},
};
