// SPDX-License-Identifier: MIT
// M4: Native libandroid.so shim for Nintendo Switch (AAssetManager, ANativeWindow, ALooper, ASensor, AHardwareBuffer).

#include "libandroid_nx.h"
#include "apk_zip.h"

#include <switch.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------

static void* g_native_window = NULL;
static int   g_win_width = 1280;
static int   g_win_height = 720;

static int g_dummy_asset_mgr = 1;
static int g_dummy_sensor_mgr = 1;
static int g_dummy_sensor_queue = 1;

bool libandroid_nx_init(const char* apk_path, void* native_window, int width, int height) {
    g_native_window = native_window;
    if (width > 0) g_win_width = width;
    if (height > 0) g_win_height = height;
    if (apk_path && *apk_path) {
        return apk_zip_init(apk_path);
    }
    return true;
}

void libandroid_nx_shutdown(void) {
    apk_zip_shutdown();
}

static void build_asset_zip_path(const char* filename, char* out, size_t out_sz) {
    if (!filename) {
        out[0] = '\0';
        return;
    }
    while (*filename == '/') filename++;
    if (strncmp(filename, "assets/", 7) == 0) {
        snprintf(out, out_sz, "%s", filename);
    } else {
        snprintf(out, out_sz, "assets/%s", filename);
    }
}

uint8_t* libandroid_nx_read_asset(const char* asset_path, size_t* out_size) {
    char zpath[1024];
    build_asset_zip_path(asset_path, zpath, sizeof zpath);
    return apk_zip_read(zpath, out_size);
}

void libandroid_nx_free_asset(uint8_t* ptr) {
    free(ptr);
}

// ---------------------------------------------------------------------------
// 1. AAssetManager & AAsset
// ---------------------------------------------------------------------------

typedef struct {
    char     zip_path[1024];
    int64_t  data_offset;
    uint64_t comp_size;
    uint64_t uncomp_size;
    uint16_t method;
    uint8_t* buf;     // lazily inflated/read buffer
    size_t   buf_len;
    int64_t  pos;
} NxAsset;

static void* a_AAssetManager_fromJava(void* env, void* assetManager) {
    (void)env;
    (void)assetManager;
    return &g_dummy_asset_mgr;
}

static void* a_AAssetManager_open(void* mgr, const char* filename, int mode) {
    (void)mgr;
    (void)mode;
    if (!filename || !*filename) return NULL;
    char zpath[1024];
    build_asset_zip_path(filename, zpath, sizeof zpath);

    int64_t data_off = 0;
    uint64_t comp_sz = 0, uncomp_sz = 0;
    uint16_t method = 0;
    if (!apk_zip_find(zpath, &data_off, &comp_sz, &uncomp_sz, &method)) {
        return NULL;
    }
    NxAsset* a = (NxAsset*)calloc(1, sizeof(NxAsset));
    if (!a) return NULL;
    snprintf(a->zip_path, sizeof a->zip_path, "%s", zpath);
    a->data_offset = data_off;
    a->comp_size = comp_sz;
    a->uncomp_size = uncomp_sz;
    a->method = method;
    return a;
}

static void a_AAsset_close(void* asset) {
    NxAsset* a = (NxAsset*)asset;
    if (!a) return;
    free(a->buf);
    free(a);
}

static int64_t a_AAsset_getLength64(void* asset) {
    NxAsset* a = (NxAsset*)asset;
    return a ? (int64_t)a->uncomp_size : 0;
}

static int a_AAsset_openFileDescriptor64(void* asset, int64_t* outStart, int64_t* outLength) {
    (void)asset;
    (void)outStart;
    (void)outLength;
    return -1; // Force Unity to use AAsset_read (avoids unaligned mmap/fd edge cases on Horizon)
}

static bool asset_ensure_loaded(NxAsset* a) {
    if (a->buf) return true;
    size_t sz = 0;
    a->buf = apk_zip_read(a->zip_path, &sz);
    if (!a->buf) return false;
    a->buf_len = sz;
    return true;
}

static int a_AAsset_read(void* asset, void* buf, size_t count) {
    NxAsset* a = (NxAsset*)asset;
    if (!a || !buf) return -1;
    if (count == 0) return 0;
    if (!asset_ensure_loaded(a)) return -1;
    if (a->pos >= (int64_t)a->buf_len) return 0;
    size_t avail = a->buf_len - (size_t)a->pos;
    size_t n = count < avail ? count : avail;
    memcpy(buf, a->buf + a->pos, n);
    a->pos += (int64_t)n;
    return (int)n;
}

static int64_t a_AAsset_seek64(void* asset, int64_t offset, int whence) {
    NxAsset* a = (NxAsset*)asset;
    if (!a) return -1;
    int64_t base = 0;
    if (whence == SEEK_SET)
        base = 0;
    else if (whence == SEEK_CUR)
        base = a->pos;
    else if (whence == SEEK_END)
        base = (int64_t)a->uncomp_size;
    else
        return -1;
    int64_t next = base + offset;
    if (next < 0) next = 0;
    if (next > (int64_t)a->uncomp_size) next = (int64_t)a->uncomp_size;
    a->pos = next;
    return next;
}

static long a_AAsset_seek(void* asset, long offset, int whence) {
    return (long)a_AAsset_seek64(asset, (int64_t)offset, whence);
}

// ---------------------------------------------------------------------------
// 2. ANativeWindow
// ---------------------------------------------------------------------------

static void* a_ANativeWindow_fromSurface(void* env, void* surface) {
    (void)env;
    if (!surface) return NULL;
    return g_native_window;
}

static void a_ANativeWindow_acquire(void* win) { (void)win; }
static void a_ANativeWindow_release(void* win) { (void)win; }

static int32_t a_ANativeWindow_getWidth(void* win) {
    return win ? g_win_width : 0;
}

static int32_t a_ANativeWindow_getHeight(void* win) {
    return win ? g_win_height : 0;
}

static int32_t a_ANativeWindow_setBuffersGeometry(void* win, int32_t w, int32_t h, int32_t format) {
    (void)win;
    (void)w;
    (void)h;
    (void)format;
    return 0;
}

// ---------------------------------------------------------------------------
// 3. ALooper
// ---------------------------------------------------------------------------

typedef struct {
    Mutex   lock;
    CondVar cv;
    int     refcount;
    bool    woken;
} NxLooper;

static __thread NxLooper* t_looper = NULL;

static void* a_ALooper_prepare(int opts);

static void* a_ALooper_forThread(void) {
    if (!t_looper) return a_ALooper_prepare(0);
    return t_looper;
}

static void* a_ALooper_prepare(int opts) {
    (void)opts;
    if (!t_looper) {
        NxLooper* l = (NxLooper*)calloc(1, sizeof(NxLooper));
        if (!l) return NULL;
        mutexInit(&l->lock);
        condvarInit(&l->cv);
        l->refcount = 1;
        t_looper = l;
    }
    return t_looper;
}

static void a_ALooper_acquire(void* looper) {
    NxLooper* l = (NxLooper*)looper;
    if (!l) return;
    mutexLock(&l->lock);
    l->refcount++;
    mutexUnlock(&l->lock);
}

static void a_ALooper_release(void* looper) {
    NxLooper* l = (NxLooper*)looper;
    if (!l) return;
    mutexLock(&l->lock);
    int rc = --l->refcount;
    mutexUnlock(&l->lock);
    if (rc <= 0) {
        if (t_looper == l) t_looper = NULL;
        free(l);
    }
}

static void a_ALooper_wake(void* looper) {
    NxLooper* l = (NxLooper*)looper;
    if (!l) return;
    mutexLock(&l->lock);
    l->woken = true;
    condvarWakeAll(&l->cv);
    mutexUnlock(&l->lock);
}

static int a_ALooper_pollOnce(int timeoutMillis, int* outFd, int* outEvents, void** outData) {
    if (outFd) *outFd = -1;
    if (outEvents) *outEvents = 0;
    if (outData) *outData = NULL;

    NxLooper* l = t_looper;
    if (!l) return -4; // ALOOPER_POLL_ERROR

    mutexLock(&l->lock);
    if (l->woken) {
        l->woken = false;
        mutexUnlock(&l->lock);
        return -1; // ALOOPER_POLL_WAKE
    }
    if (timeoutMillis == 0) {
        mutexUnlock(&l->lock);
        return -3; // ALOOPER_POLL_TIMEOUT
    }
    u64 ns = (timeoutMillis < 0) ? (16ull * 1000000ull) : ((u64)timeoutMillis * 1000000ull);
    condvarWaitTimeout(&l->cv, &l->lock, ns);
    bool woken = l->woken;
    l->woken = false;
    mutexUnlock(&l->lock);
    return woken ? -1 : -3;
}

static int a_ALooper_addFd(void* looper, int fd, int ident, int events, void* callback, void* data) {
    (void)looper; (void)fd; (void)ident; (void)events; (void)callback; (void)data;
    return 1;
}

static int a_ALooper_removeFd(void* looper, int fd) {
    (void)looper; (void)fd;
    return 1;
}

// ---------------------------------------------------------------------------
// 4. ASensorManager / ASensorEventQueue / ASensor (minimal stubs)
// ---------------------------------------------------------------------------

static void* a_ASensorManager_getInstance(void) { return &g_dummy_sensor_mgr; }
static const void* a_ASensorManager_getDefaultSensor(void* mgr, int type) { (void)mgr; (void)type; return NULL; }
static int a_ASensorManager_getSensorList(void* mgr, const void*** list) {
    (void)mgr;
    if (list) *list = NULL;
    return 0;
}
static void* a_ASensorManager_createEventQueue(void* mgr, void* looper, int ident, void* cb, void* data) {
    (void)mgr; (void)looper; (void)ident; (void)cb; (void)data;
    return &g_dummy_sensor_queue;
}
static int a_ASensorManager_destroyEventQueue(void* mgr, void* queue) { (void)mgr; (void)queue; return 0; }
static int a_ASensorEventQueue_enableSensor(void* q, const void* s) { (void)q; (void)s; return 0; }
static int a_ASensorEventQueue_disableSensor(void* q, const void* s) { (void)q; (void)s; return 0; }
static int a_ASensorEventQueue_setEventRate(void* q, const void* s, int32_t usec) { (void)q; (void)s; (void)usec; return 0; }
static int a_ASensorEventQueue_hasEvents(void* q) { (void)q; return 0; }
static ssize_t a_ASensorEventQueue_getEvents(void* q, void* events, size_t count) { (void)q; (void)events; (void)count; return 0; }
static int a_ASensor_getMinDelay(const void* s) { (void)s; return 10000; }
static const char* a_ASensor_getName(const void* s) { (void)s; return "none"; }
static float a_ASensor_getResolution(const void* s) { (void)s; return 0.01f; }
static int a_ASensor_getType(const void* s) { (void)s; return 1; }
static const char* a_ASensor_getVendor(const void* s) { (void)s; return "Switch"; }

// ---------------------------------------------------------------------------
// 5. AHardwareBuffer (minimal stubs)
// ---------------------------------------------------------------------------

static void a_AHardwareBuffer_acquire(void* buf) { (void)buf; }
static void a_AHardwareBuffer_release(void* buf) { (void)buf; }
static void a_AHardwareBuffer_describe(const void* buf, void* outDesc) {
    (void)buf;
    if (outDesc) memset(outDesc, 0, 40); // sizeof(AHardwareBuffer_Desc) == 40
}
static void* a_AHardwareBuffer_fromHardwareBuffer(void* env, void* hwBufObj) {
    (void)env; (void)hwBufObj;
    return NULL;
}

// ---------------------------------------------------------------------------
// Exported symbol table (40 M4 symbols + AAsset_seek64)
// ---------------------------------------------------------------------------

#define S(name) { #name, (void*)a_##name }

static const SoSymbol g_libandroid_symbols[] = {
    S(AAssetManager_fromJava),
    S(AAssetManager_open),
    S(AAsset_close),
    S(AAsset_getLength64),
    S(AAsset_openFileDescriptor64),
    S(AAsset_read),
    S(AAsset_seek),
    S(AAsset_seek64),

    S(ANativeWindow_fromSurface),
    S(ANativeWindow_acquire),
    S(ANativeWindow_release),
    S(ANativeWindow_getWidth),
    S(ANativeWindow_getHeight),
    S(ANativeWindow_setBuffersGeometry),

    S(ALooper_forThread),
    S(ALooper_prepare),
    S(ALooper_acquire),
    S(ALooper_release),
    S(ALooper_wake),
    S(ALooper_pollOnce),
    S(ALooper_addFd),
    S(ALooper_removeFd),

    S(ASensorManager_getInstance),
    S(ASensorManager_getDefaultSensor),
    S(ASensorManager_getSensorList),
    S(ASensorManager_createEventQueue),
    S(ASensorManager_destroyEventQueue),
    S(ASensorEventQueue_enableSensor),
    S(ASensorEventQueue_disableSensor),
    S(ASensorEventQueue_setEventRate),
    S(ASensorEventQueue_hasEvents),
    S(ASensorEventQueue_getEvents),
    S(ASensor_getMinDelay),
    S(ASensor_getName),
    S(ASensor_getResolution),
    S(ASensor_getType),
    S(ASensor_getVendor),

    S(AHardwareBuffer_acquire),
    S(AHardwareBuffer_release),
    S(AHardwareBuffer_describe),
    S(AHardwareBuffer_fromHardwareBuffer),
};

const SoSymbol* libandroid_nx_symbols(size_t* count) {
    if (count) *count = sizeof(g_libandroid_symbols) / sizeof(g_libandroid_symbols[0]);
    return g_libandroid_symbols;
}
