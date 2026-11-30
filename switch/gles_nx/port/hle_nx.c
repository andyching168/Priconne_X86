// SPDX-License-Identifier: GPL-3.0-or-later
// What ScarletNX's EGL, GLES and glslc sources reference outside themselves, for the Switch: hle.h's window, GPU name
// and symbol lookups, bridge.h's thread-exit hooks, hle_impl.h's errno helpers, the JNI registration (a Java EGL
// binding that has no JVM here). A stub says so once on stderr when it matters.
#include "gles_nx_internal.h"
#include "../gles_nx.h"
#include "android/bridge/hle.h"
#include "android/bridge/hle_impl.h"
#include "android/bridge/jni.h"
#include "android/runtime/jvm.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- hle.h ----

// the name GL_RENDERER and Vulkan's device properties give: the same Mali the engines' lists of Vulkan GPUs hold
const char hle_gpu_name[] = "Mali-G710";

uint64_t hle_android_window(int* width, int* height) {
    gnx_window_size(width, height);
    return (uint64_t)(uintptr_t)gles_nx_native_window();
}

bool hle_android_is_texture_window(uint64_t window) {
    (void)window; // a SurfaceTexture's window is Java's; the guest's only one is the screen
    return false;
}

const HleSymbol* hle_find(const char* name) { return gnx_find(name); }

uint64_t hle_symbol(const char* name) {
    void* a = gnx_address(name);
    return (uint64_t)(uintptr_t)a;
}

uint64_t hle_missing(const char* name) {
    fprintf(stderr, "gles_nx: %s (no HLE) requested: 0\n", name ? name : "(null)");
    return 0;
}

// ---- bridge.h: a thread's exit hooks ----
// hle_egl.c asks for a context and surface to be let go of when the thread ends (the bridge's threads call this on exit).
// The Switch's guest threads are bionic_thread.c's pthreads: a key's destructor runs the hooks of a thread that ends
// through pthread_exit or return; the main thread's stay until gles_nx_shutdown.
typedef struct Hook {
    void (*end)(void*);
    void* what;
    struct Hook* next;
} Hook;
static pthread_key_t hooks_key;
static pthread_once_t hooks_once = PTHREAD_ONCE_INIT;

static void hooks_run(void* p) {
    Hook* h = p;
    while (h) {
        Hook* next = h->next;
        if (h->end) h->end(h->what);
        free(h);
        h = next;
    }
}
static void hooks_init(void) { pthread_key_create(&hooks_key, hooks_run); }

void bridge_thread_keep(void (*end)(void* what), void* what) {
    pthread_once(&hooks_once, hooks_init);
    Hook* head = pthread_getspecific(hooks_key);
    for (Hook* h = head; h; h = h->next)
        if (h->end == end) { // one what for each end: a later one replaces it, NULL takes it back
            h->what = what;
            if (!what) h->end = NULL;
            return;
        }
    if (!what) return;
    Hook* h = malloc(sizeof *h);
    if (!h) return;
    *h = (Hook){end, what, head};
    pthread_setspecific(hooks_key, h);
}

void bridge_thread_end(void) {
    pthread_once(&hooks_once, hooks_init);
    Hook* h = pthread_getspecific(hooks_key);
    pthread_setspecific(hooks_key, NULL);
    hooks_run(h);
}

// ---- hle_impl.h: errno ----
// The guest's errno is the host's (newlib's, bionic's numbers for the codes GLES code can see: ENOMEM, EINVAL...).
int* hle_errno_location(void) { return &errno; }
void hle_errno_begin(void) {}
void hle_errno_end(void) {}
void hle_set_errno(int linux_error) { errno = linux_error; }

// ---- jni.h / jvm.h: the Java EGL binding, which nothing registers here ----
bool android_jvm_register(JNIEnv* env, const char* class_name, const JNINativeMethod* methods, int count) {
    (void)env; (void)class_name; (void)methods; (void)count;
    return false;
}
