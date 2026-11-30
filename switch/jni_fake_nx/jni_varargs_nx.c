// SPDX-License-Identifier: MIT
// Native AArch64 variadic (...) and va_list (V) JNIEnv/JavaVM wrapper for jni_fake on Switch.

#include "jni_varargs_nx.h"
#include "jni_fake.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static JavaVM* g_raw_vm = NULL;
static JNIEnv* g_raw_env = NULL;

static struct JNIInvokeInterface_ g_vm_vtable;
static struct JNINativeInterface_ g_env_vtable;

static JavaVM g_wrapped_vm_iface = &g_vm_vtable;
static JNIEnv g_wrapped_env_iface = &g_env_vtable;

static bool g_wrapped_ready = false;

static int unpack_va_to_jvalues(jmethodID mid, va_list ap, jvalue* out, int max_args) {
    char sig[512];
    size_t n = jni_fake_method_signature(mid, sig, sizeof sig);
    if (n == 0 || sig[0] != '(') return 0;

    const char* p = sig + 1;
    int idx = 0;
    while (*p && *p != ')' && idx < max_args) {
        char ty = *p;
        if (ty == 'L') {
            while (*p && *p != ';') p++;
            if (*p == ';') p++;
        } else if (ty == '[') {
            while (*p == '[') p++;
            if (*p == 'L') {
                while (*p && *p != ';') p++;
                if (*p == ';') p++;
            } else if (*p) {
                p++;
            }
        } else {
            p++;
        }

        memset(&out[idx], 0, sizeof out[idx]);
        switch (ty) {
            case 'Z': out[idx].z = (jboolean)va_arg(ap, int); break;
            case 'B': out[idx].b = (jbyte)va_arg(ap, int); break;
            case 'C': out[idx].c = (jchar)va_arg(ap, int); break;
            case 'S': out[idx].s = (jshort)va_arg(ap, int); break;
            case 'I': out[idx].i = (jint)va_arg(ap, jint); break;
            case 'J': out[idx].j = (jlong)va_arg(ap, jlong); break;
            case 'F': out[idx].f = (jfloat)va_arg(ap, double); break; // default arg promotion
            case 'D': out[idx].d = (jdouble)va_arg(ap, double); break;
            default:  out[idx].l = (jobject)va_arg(ap, jobject); break;
        }
        idx++;
    }
    return idx;
}

// ---- NewObject / NewObjectV ----

static jobject wrap_NewObjectV(JNIEnv* env, jclass clazz, jmethodID mid, va_list args) {
    jvalue jv[32];
    va_list copy;
    va_copy(copy, args);
    unpack_va_to_jvalues(mid, copy, jv, 32);
    va_end(copy);
    return (*g_raw_env)->NewObjectA(env, clazz, mid, jv);
}

static jobject wrap_NewObject(JNIEnv* env, jclass clazz, jmethodID mid, ...) {
    va_list ap;
    va_start(ap, mid);
    jobject r = wrap_NewObjectV(env, clazz, mid, ap);
    va_end(ap);
    return r;
}

// ---- Call<Type>Method / Call<Type>MethodV ----

#define DEF_CALL_METHOD(NAME, RET)                                                              \
    static RET wrap_Call##NAME##MethodV(JNIEnv* env, jobject obj, jmethodID mid, va_list args) {\
        jvalue jv[32];                                                                          \
        va_list copy;                                                                           \
        va_copy(copy, args);                                                                    \
        unpack_va_to_jvalues(mid, copy, jv, 32);                                                \
        va_end(copy);                                                                           \
        return (*g_raw_env)->Call##NAME##MethodA(env, obj, mid, jv);                            \
    }                                                                                           \
    static RET wrap_Call##NAME##Method(JNIEnv* env, jobject obj, jmethodID mid, ...) {          \
        va_list ap;                                                                             \
        va_start(ap, mid);                                                                      \
        RET r = wrap_Call##NAME##MethodV(env, obj, mid, ap);                                    \
        va_end(ap);                                                                             \
        return r;                                                                               \
    }

DEF_CALL_METHOD(Object, jobject)
DEF_CALL_METHOD(Boolean, jboolean)
DEF_CALL_METHOD(Byte, jbyte)
DEF_CALL_METHOD(Char, jchar)
DEF_CALL_METHOD(Short, jshort)
DEF_CALL_METHOD(Int, jint)
DEF_CALL_METHOD(Long, jlong)
DEF_CALL_METHOD(Float, jfloat)
DEF_CALL_METHOD(Double, jdouble)

static void wrap_CallVoidMethodV(JNIEnv* env, jobject obj, jmethodID mid, va_list args) {
    jvalue jv[32];
    va_list copy;
    va_copy(copy, args);
    unpack_va_to_jvalues(mid, copy, jv, 32);
    va_end(copy);
    (*g_raw_env)->CallVoidMethodA(env, obj, mid, jv);
}

static void wrap_CallVoidMethod(JNIEnv* env, jobject obj, jmethodID mid, ...) {
    va_list ap;
    va_start(ap, mid);
    wrap_CallVoidMethodV(env, obj, mid, ap);
    va_end(ap);
}

// ---- CallStatic<Type>Method / CallStatic<Type>MethodV ----

#define DEF_CALL_STATIC_METHOD(NAME, RET)                                                            \
    static RET wrap_CallStatic##NAME##MethodV(JNIEnv* env, jclass cls, jmethodID mid, va_list args) {\
        jvalue jv[32];                                                                               \
        va_list copy;                                                                                \
        va_copy(copy, args);                                                                         \
        unpack_va_to_jvalues(mid, copy, jv, 32);                                                     \
        va_end(copy);                                                                                \
        return (*g_raw_env)->CallStatic##NAME##MethodA(env, cls, mid, jv);                           \
    }                                                                                                \
    static RET wrap_CallStatic##NAME##Method(JNIEnv* env, jclass cls, jmethodID mid, ...) {          \
        va_list ap;                                                                                  \
        va_start(ap, mid);                                                                           \
        RET r = wrap_CallStatic##NAME##MethodV(env, cls, mid, ap);                                   \
        va_end(ap);                                                                                  \
        return r;                                                                                    \
    }

DEF_CALL_STATIC_METHOD(Object, jobject)
DEF_CALL_STATIC_METHOD(Boolean, jboolean)
DEF_CALL_STATIC_METHOD(Byte, jbyte)
DEF_CALL_STATIC_METHOD(Char, jchar)
DEF_CALL_STATIC_METHOD(Short, jshort)
DEF_CALL_STATIC_METHOD(Int, jint)
DEF_CALL_STATIC_METHOD(Long, jlong)
DEF_CALL_STATIC_METHOD(Float, jfloat)
DEF_CALL_STATIC_METHOD(Double, jdouble)

static void wrap_CallStaticVoidMethodV(JNIEnv* env, jclass cls, jmethodID mid, va_list args) {
    jvalue jv[32];
    va_list copy;
    va_copy(copy, args);
    unpack_va_to_jvalues(mid, copy, jv, 32);
    va_end(copy);
    (*g_raw_env)->CallStaticVoidMethodA(env, cls, mid, jv);
}

static void wrap_CallStaticVoidMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
    va_list ap;
    va_start(ap, mid);
    wrap_CallStaticVoidMethodV(env, cls, mid, ap);
    va_end(ap);
}

// ---- GetJavaVM / JavaVM wrappers ----

static jint wrap_GetJavaVM(JNIEnv* env, JavaVM** out_vm) {
    (void)env;
    if (out_vm) *out_vm = &g_wrapped_vm_iface;
    return JNI_OK;
}

static jint wrap_GetEnv(JavaVM* vm, void** penv, jint version) {
    (void)vm;
    jint rc = (*g_raw_vm)->GetEnv(g_raw_vm, penv, version);
    if (rc == JNI_OK && penv) *penv = (void*)&g_wrapped_env_iface;
    return rc;
}

static jint wrap_AttachCurrentThread(JavaVM* vm, void** penv, void* args) {
    (void)vm;
    jint rc = (*g_raw_vm)->AttachCurrentThread(g_raw_vm, penv, args);
    if (rc == JNI_OK && penv) *penv = (void*)&g_wrapped_env_iface;
    return rc;
}

static jint wrap_AttachCurrentThreadAsDaemon(JavaVM* vm, void** penv, void* args) {
    (void)vm;
    jint rc = (*g_raw_vm)->AttachCurrentThreadAsDaemon(g_raw_vm, penv, args);
    if (rc == JNI_OK && penv) *penv = (void*)&g_wrapped_env_iface;
    return rc;
}

void jni_fake_nx_wrap_init(void) {
    g_raw_vm = (JavaVM*)jni_fake_get_vm();
    g_raw_env = (JNIEnv*)jni_fake_get_env();
    memcpy(&g_vm_vtable, *g_raw_vm, sizeof g_vm_vtable);
    memcpy(&g_env_vtable, *g_raw_env, sizeof g_env_vtable);

    g_vm_vtable.GetEnv = wrap_GetEnv;
    g_vm_vtable.AttachCurrentThread = wrap_AttachCurrentThread;
    g_vm_vtable.AttachCurrentThreadAsDaemon = wrap_AttachCurrentThreadAsDaemon;

    g_env_vtable.NewObject = wrap_NewObject;
    g_env_vtable.NewObjectV = wrap_NewObjectV;

    g_env_vtable.CallObjectMethod = wrap_CallObjectMethod;
    g_env_vtable.CallObjectMethodV = wrap_CallObjectMethodV;
    g_env_vtable.CallBooleanMethod = wrap_CallBooleanMethod;
    g_env_vtable.CallBooleanMethodV = wrap_CallBooleanMethodV;
    g_env_vtable.CallByteMethod = wrap_CallByteMethod;
    g_env_vtable.CallByteMethodV = wrap_CallByteMethodV;
    g_env_vtable.CallCharMethod = wrap_CallCharMethod;
    g_env_vtable.CallCharMethodV = wrap_CallCharMethodV;
    g_env_vtable.CallShortMethod = wrap_CallShortMethod;
    g_env_vtable.CallShortMethodV = wrap_CallShortMethodV;
    g_env_vtable.CallIntMethod = wrap_CallIntMethod;
    g_env_vtable.CallIntMethodV = wrap_CallIntMethodV;
    g_env_vtable.CallLongMethod = wrap_CallLongMethod;
    g_env_vtable.CallLongMethodV = wrap_CallLongMethodV;
    g_env_vtable.CallFloatMethod = wrap_CallFloatMethod;
    g_env_vtable.CallFloatMethodV = wrap_CallFloatMethodV;
    g_env_vtable.CallDoubleMethod = wrap_CallDoubleMethod;
    g_env_vtable.CallDoubleMethodV = wrap_CallDoubleMethodV;
    g_env_vtable.CallVoidMethod = wrap_CallVoidMethod;
    g_env_vtable.CallVoidMethodV = wrap_CallVoidMethodV;

    g_env_vtable.CallStaticObjectMethod = wrap_CallStaticObjectMethod;
    g_env_vtable.CallStaticObjectMethodV = wrap_CallStaticObjectMethodV;
    g_env_vtable.CallStaticBooleanMethod = wrap_CallStaticBooleanMethod;
    g_env_vtable.CallStaticBooleanMethodV = wrap_CallStaticBooleanMethodV;
    g_env_vtable.CallStaticByteMethod = wrap_CallStaticByteMethod;
    g_env_vtable.CallStaticByteMethodV = wrap_CallStaticByteMethodV;
    g_env_vtable.CallStaticCharMethod = wrap_CallStaticCharMethod;
    g_env_vtable.CallStaticCharMethodV = wrap_CallStaticCharMethodV;
    g_env_vtable.CallStaticShortMethod = wrap_CallStaticShortMethod;
    g_env_vtable.CallStaticShortMethodV = wrap_CallStaticShortMethodV;
    g_env_vtable.CallStaticIntMethod = wrap_CallStaticIntMethod;
    g_env_vtable.CallStaticIntMethodV = wrap_CallStaticIntMethodV;
    g_env_vtable.CallStaticLongMethod = wrap_CallStaticLongMethod;
    g_env_vtable.CallStaticLongMethodV = wrap_CallStaticLongMethodV;
    g_env_vtable.CallStaticFloatMethod = wrap_CallStaticFloatMethod;
    g_env_vtable.CallStaticFloatMethodV = wrap_CallStaticFloatMethodV;
    g_env_vtable.CallStaticDoubleMethod = wrap_CallStaticDoubleMethod;
    g_env_vtable.CallStaticDoubleMethodV = wrap_CallStaticDoubleMethodV;
    g_env_vtable.CallStaticVoidMethod = wrap_CallStaticVoidMethod;
    g_env_vtable.CallStaticVoidMethodV = wrap_CallStaticVoidMethodV;

    g_env_vtable.GetJavaVM = wrap_GetJavaVM;
    g_wrapped_ready = true;
}

JavaVM* jni_fake_nx_get_vm(void) {
    if (!g_wrapped_ready) jni_fake_nx_wrap_init();
    return &g_wrapped_vm_iface;
}

JNIEnv* jni_fake_nx_get_env(void) {
    if (!g_wrapped_ready) jni_fake_nx_wrap_init();
    return &g_wrapped_env_iface;
}
