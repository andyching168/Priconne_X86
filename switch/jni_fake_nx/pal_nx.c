// SPDX-License-Identifier: MIT
// Platform Abstraction Layer (PAL) for no_std jni_fake on Nintendo Switch (libnx + newlib).

#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <switch.h>

void jf_pal_log(const uint8_t* ptr, size_t len) {
    if (!ptr || len == 0) return;
    fwrite(ptr, 1, len, stderr);
    fflush(stderr);
}

ptrdiff_t jf_pal_getenv(const char* name, uint8_t* buf, size_t buf_len) {
    if (!name) return -1;
    const char* val = getenv(name);
    if (!val) return -1;
    size_t n = strlen(val);
    if (buf && buf_len > 0) {
        size_t copy = n < buf_len ? n : buf_len;
        memcpy(buf, val, copy);
    }
    return (ptrdiff_t)n;
}

uint64_t jf_pal_monotonic_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

uint64_t jf_pal_realtime_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void jf_pal_sleep_ms(uint64_t ms) {
    svcSleepThread((s64)ms * 1000000ll);
}

uint64_t jf_pal_thread_id(void) {
    return (uint64_t)threadGetCurHandle();
}

void jf_pal_futex_wait(const uint32_t* addr, uint32_t expected) {
    svcWaitForAddress((void*)addr, ArbitrationType_WaitIfEqual, (s32)expected, -1);
}

void jf_pal_futex_wake(const uint32_t* addr, uint32_t count) {
    s32 n = (count >= 0x7fffffffu) ? -1 : (s32)count;
    svcSignalToAddress((void*)addr, SignalType_Signal, 0, n);
}

typedef struct {
    Thread thread;
    void (*entry)(void*);
    void* arg;
} JfThreadCtx;

static void jf_thread_trampoline(void* raw) {
    JfThreadCtx* ctx = (JfThreadCtx*)raw;
    void (*entry)(void*) = ctx->entry;
    void* arg = ctx->arg;
    entry(arg);
}

int32_t jf_pal_spawn_thread(
    const char* name,
    size_t stack_size,
    void (*entry)(void*),
    void* arg
) {
    (void)name;
    if (!entry) return -1;
    // Clamp stack size to a sensible Switch budget (256 KiB .. 1 MiB), 4 KiB aligned.
    size_t sz = stack_size;
    if (sz < 256 * 1024) sz = 256 * 1024;
    if (sz > 1024 * 1024) sz = 1024 * 1024;
    sz = (sz + 0xfff) & ~(size_t)0xfff;

    JfThreadCtx* ctx = (JfThreadCtx*)calloc(1, sizeof(*ctx));
    if (!ctx) return -1;
    ctx->entry = entry;
    ctx->arg = arg;

    Result rc = threadCreate(&ctx->thread, jf_thread_trampoline, ctx, NULL, sz, 0x2C, -2);
    if (R_FAILED(rc)) {
        free(ctx);
        return -1;
    }
    rc = threadStart(&ctx->thread);
    if (R_FAILED(rc)) {
        threadClose(&ctx->thread);
        free(ctx);
        return -1;
    }
    return 0;
}

static const char* map_nx_path(const char* path, char* buf, size_t bufsz) {
    if (!path) return NULL;
    if (strncmp(path, "/switch/", 8) == 0) {
        snprintf(buf, bufsz, "sdmc:%s", path);
        return buf;
    }
    return path;
}

uint8_t* jf_pal_fs_read(const char* path, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!path) return NULL;
    char mapped[512];
    const char* hp = map_nx_path(path, mapped, sizeof mapped);
    FILE* f = fopen(hp, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    size_t alloc_sz = (sz > 0) ? (size_t)sz : 1;
    uint8_t* buf = (uint8_t*)malloc(alloc_sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (strstr(path, "ca-bundle")) {
        printf("m5-net: loaded CA bundle %s (%zu bytes)\n", hp, got);
        fflush(stdout);
    }
    if (out_len) *out_len = got;
    return buf;
}

void jf_pal_fs_free(uint8_t* ptr) {
    free(ptr);
}

int32_t jf_pal_fs_write(const char* path, const uint8_t* data, size_t len) {
    if (!path) return -1;
    char mapped[512];
    const char* hp = map_nx_path(path, mapped, sizeof mapped);
    FILE* f = fopen(hp, "wb");
    if (!f) return -1;
    size_t written = (len > 0 && data) ? fwrite(data, 1, len, f) : 0;
    int close_rc = fclose(f);
    if (written != len || close_rc != 0) return -1;
    return 0;
}

int32_t jf_pal_fs_mkdir_all(const char* path) {
    if (!path || !*path) return -1;
    char mapped[512];
    const char* hp = map_nx_path(path, mapped, sizeof mapped);
    size_t len = strlen(hp);
    char* tmp = (char*)malloc(len + 1);
    if (!tmp) return -1;
    memcpy(tmp, hp, len + 1);

    // Trim trailing slashes (except root "/" or "sdmc:/")
    while (len > 1 && tmp[len - 1] == '/' && !(len >= 2 && tmp[len - 2] == ':')) {
        tmp[--len] = '\0';
    }

    char* p = tmp;
    // Skip scheme prefix like "sdmc:/"
    char* colon = strchr(tmp, ':');
    if (colon && colon[1] == '/') {
        p = colon + 2;
    } else if (*p == '/') {
        p++;
    }

    for (; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                free(tmp);
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}

int32_t jf_pal_fs_is_file(const char* path) {
    if (!path) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

int32_t jf_pal_fs_list_dir(
    const char* path,
    void (*cb)(void* ctx, const char* name),
    void* ctx
) {
    if (!path || !cb) return -1;
    DIR* d = opendir(path);
    if (!d) return -1;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        cb(ctx, ent->d_name);
    }
    closedir(d);
    return 0;
}

uint8_t* jf_pal_alloc(size_t size, size_t align) {
    size_t sz = size ? size : 1;
    if (align <= 16) {
        return (uint8_t*)malloc(sz);
    }
    return (uint8_t*)memalign(align, sz);
}

void jf_pal_dealloc(uint8_t* ptr, size_t size, size_t align) {
    (void)size;
    (void)align;
    free(ptr);
}

uint8_t* jf_pal_realloc(uint8_t* ptr, size_t old_size, size_t align, size_t new_size) {
    size_t sz = new_size ? new_size : 1;
    if (align <= 16) {
        return (uint8_t*)realloc(ptr, sz);
    }
    uint8_t* next = (uint8_t*)memalign(align, sz);
    if (!next) return NULL;
    if (ptr) {
        size_t copy = old_size < new_size ? old_size : new_size;
        if (copy > 0) memcpy(next, ptr, copy);
        free(ptr);
    }
    return next;
}

__attribute__((noreturn))
void jf_pal_abort(void) {
    fprintf(stderr, "[jni_fake] aborting\n");
    fflush(stderr);
    abort();
}
