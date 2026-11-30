/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A reduced jni.h for the Switch (no JVM here). ScarletNX's hle_egl.c has a Java EGL binding (snx.android.opengl.*)
   that is never registered on the Switch: it only needs the types and the JNIEnv functions it names to compile. The
   function table lists exactly those, with the real JNI signatures. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JNICALL
#define JNIEXPORT
#define JNI_FALSE 0
#define JNI_TRUE  1
#define JNI_ABORT 2
#define JNI_COMMIT 1

typedef uint8_t jboolean;
typedef int8_t jbyte;
typedef uint16_t jchar;
typedef int16_t jshort;
typedef int32_t jint;
typedef int64_t jlong;
typedef float jfloat;
typedef double jdouble;
typedef jint jsize;
typedef void* jobject;
typedef jobject jclass;
typedef jobject jstring;
typedef jobject jarray;
typedef jarray jintArray;
typedef jarray jlongArray;
typedef jarray jfloatArray;
typedef jarray jobjectArray;
typedef void* jmethodID;
typedef void* jfieldID;

typedef struct JNINativeInterface_ JNINativeInterface_;
typedef const struct JNINativeInterface_* JNIEnv;
typedef const struct JNIInvokeInterface_* JavaVM;

struct JNINativeInterface_ {
    void (*DeleteLocalRef)(JNIEnv* env, jobject ref);
    jsize (*GetArrayLength)(JNIEnv* env, jarray array);
    void* (*GetDirectBufferAddress)(JNIEnv* env, jobject buffer);
    void (*GetFloatArrayRegion)(JNIEnv* env, jfloatArray array, jsize start, jsize len, jfloat* buf);
    jint* (*GetIntArrayElements)(JNIEnv* env, jintArray array, jboolean* isCopy);
    void (*GetIntArrayRegion)(JNIEnv* env, jintArray array, jsize start, jsize len, jint* buf);
    void (*GetLongArrayRegion)(JNIEnv* env, jlongArray array, jsize start, jsize len, jlong* buf);
    jobject (*GetObjectArrayElement)(JNIEnv* env, jobjectArray array, jsize index);
    void* (*GetPrimitiveArrayCritical)(JNIEnv* env, jarray array, jboolean* isCopy);
    const char* (*GetStringUTFChars)(JNIEnv* env, jstring string, jboolean* isCopy);
    jstring (*NewStringUTF)(JNIEnv* env, const char* utf);
    void (*ReleaseIntArrayElements)(JNIEnv* env, jintArray array, jint* elems, jint mode);
    void (*ReleasePrimitiveArrayCritical)(JNIEnv* env, jarray array, void* carray, jint mode);
    void (*ReleaseStringUTFChars)(JNIEnv* env, jstring string, const char* utf);
    void (*SetIntArrayRegion)(JNIEnv* env, jintArray array, jsize start, jsize len, const jint* buf);
    void (*SetLongArrayRegion)(JNIEnv* env, jlongArray array, jsize start, jsize len, const jlong* buf);
};

typedef struct {
    const char* name;
    const char* signature;
    void* fnPtr;
} JNINativeMethod;
