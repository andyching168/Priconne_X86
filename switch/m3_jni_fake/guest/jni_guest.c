// SPDX-License-Identifier: MIT
// Android AArch64 guest .so for M3: exercises jni_fake's JavaVM/JNIEnv ABI from native guest code.

#include "jni_abi.h"

#include <stddef.h>
#include <stdint.h>

static int g_native_render_calls = 0;

static jboolean guest_native_render(JNIEnv* env, jobject thiz) {
    (void)env;
    (void)thiz;
    g_native_render_calls++;
    return JNI_TRUE;
}

static int str_eq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

__attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    (void)reserved;
    if (!vm || !*vm) return -100;

    JNIEnv* env = NULL;
    jint rc = (*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6);
    if (rc != JNI_OK || !env || !*env) return -101;

    if ((*env)->GetVersion(env) != JNI_VERSION_1_6) return -102;

    // 1. RegisterNatives on UnityPlayerForActivityOrService
    jclass unity_cls = (*env)->FindClass(env, "com/unity3d/player/UnityPlayerForActivityOrService");
    if (!unity_cls) return -103;

    JNINativeMethod methods[] = {
        { "nativeRender", "()Z", (void*)guest_native_render },
    };
    if ((*env)->RegisterNatives(env, unity_cls, methods, 1) != JNI_OK) return -104;

    // 2. String roundtrip across guest <-> Rust jni_fake
    jstring js = (*env)->NewStringUTF(env, "hello-from-guest-aarch64");
    if (!js) return -105;
    const char* utf = (*env)->GetStringUTFChars(env, js, NULL);
    int ok = str_eq(utf, "hello-from-guest-aarch64");
    (*env)->ReleaseStringUTFChars(env, js, utf);
    (*env)->DeleteLocalRef(env, js);
    if (!ok) return -106;

    // 3. CallStaticLongMethodA on java/lang/System.currentTimeMillis()
    jclass sys_cls = (*env)->FindClass(env, "java/lang/System");
    if (!sys_cls) return -107;
    jmethodID mid_ms = (*env)->GetStaticMethodID(env, sys_cls, "currentTimeMillis", "()J");
    if (!mid_ms) return -108;
    jlong ms = (*env)->CallStaticLongMethodA(env, sys_cls, mid_ms, NULL);
    if (ms <= 1700000000000LL) return -109;

    // 4. Exception throw / check / clear
    jclass exc_cls = (*env)->FindClass(env, "java/lang/RuntimeException");
    if (!exc_cls) return -110;
    if ((*env)->ThrowNew(env, exc_cls, "guest-test-exc") != JNI_OK) return -111;
    if ((*env)->ExceptionCheck(env) != JNI_TRUE) return -112;
    (*env)->ExceptionClear(env);
    if ((*env)->ExceptionCheck(env) != JNI_FALSE) return -113;

    return JNI_VERSION_1_6;
}

__attribute__((visibility("default")))
int guest_get_render_calls(void) {
    return g_native_render_calls;
}
