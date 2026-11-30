//! Standard JNI 1.6 C ABI `JavaVM` (`JNIInvokeInterface_`) and `JNIEnv` (`JNINativeInterface_`) vtables.

#![allow(non_snake_case, non_camel_case_types)]

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec;
use alloc::vec::Vec;
use core::ffi::{c_char, c_void, CStr};
use core::ptr;

use crate::sync::{Mutex, OnceLock};

use crate::types::*;
use crate::{global_runtime, JniRuntime};

// ---------------------------------------------------------------------------
// Public C ABI types
// ---------------------------------------------------------------------------

pub type JavaVM = *const JNIInvokeInterface;
pub type JNIEnv = *const JNINativeInterface;

#[repr(C)]
pub struct JNIInvokeInterface {
    pub reserved0: *mut c_void,
    pub reserved1: *mut c_void,
    pub reserved2: *mut c_void,
    pub DestroyJavaVM: unsafe extern "C" fn(vm: *mut JavaVM) -> jint,
    pub AttachCurrentThread:
        unsafe extern "C" fn(vm: *mut JavaVM, penv: *mut *mut c_void, args: *mut c_void) -> jint,
    pub DetachCurrentThread: unsafe extern "C" fn(vm: *mut JavaVM) -> jint,
    pub GetEnv:
        unsafe extern "C" fn(vm: *mut JavaVM, penv: *mut *mut c_void, version: jint) -> jint,
    pub AttachCurrentThreadAsDaemon:
        unsafe extern "C" fn(vm: *mut JavaVM, penv: *mut *mut c_void, args: *mut c_void) -> jint,
}

/// Official JNI 1.6 `JNINativeInterface_` function table (233 slots: indices 0..=232).
#[repr(C)]
pub struct JNINativeInterface {
    // 0..=3
    pub reserved0: *mut c_void,
    pub reserved1: *mut c_void,
    pub reserved2: *mut c_void,
    pub reserved3: *mut c_void,

    // 4..=12
    pub GetVersion: unsafe extern "C" fn(env: *mut JNIEnv) -> jint,
    pub DefineClass: unsafe extern "C" fn(
        env: *mut JNIEnv,
        name: *const c_char,
        loader: jobject,
        buf: *const jbyte,
        buf_len: jsize,
    ) -> jclass,
    pub FindClass: unsafe extern "C" fn(env: *mut JNIEnv, name: *const c_char) -> jclass,
    pub FromReflectedMethod: unsafe extern "C" fn(env: *mut JNIEnv, method: jobject) -> jmethodID,
    pub FromReflectedField: unsafe extern "C" fn(env: *mut JNIEnv, field: jobject) -> jfieldID,
    pub ToReflectedMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        cls: jclass,
        method_id: jmethodID,
        is_static: jboolean,
    ) -> jobject,
    pub GetSuperclass: unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass) -> jclass,
    pub IsAssignableFrom:
        unsafe extern "C" fn(env: *mut JNIEnv, sub: jclass, sup: jclass) -> jboolean,
    pub ToReflectedField: unsafe extern "C" fn(
        env: *mut JNIEnv,
        cls: jclass,
        field_id: jfieldID,
        is_static: jboolean,
    ) -> jobject,

    // 13..=18
    pub Throw: unsafe extern "C" fn(env: *mut JNIEnv, obj: jthrowable) -> jint,
    pub ThrowNew:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, message: *const c_char) -> jint,
    pub ExceptionOccurred: unsafe extern "C" fn(env: *mut JNIEnv) -> jthrowable,
    pub ExceptionDescribe: unsafe extern "C" fn(env: *mut JNIEnv),
    pub ExceptionClear: unsafe extern "C" fn(env: *mut JNIEnv),
    pub FatalError: unsafe extern "C" fn(env: *mut JNIEnv, msg: *const c_char),

    // 19..=26
    pub PushLocalFrame: unsafe extern "C" fn(env: *mut JNIEnv, capacity: jint) -> jint,
    pub PopLocalFrame: unsafe extern "C" fn(env: *mut JNIEnv, result: jobject) -> jobject,
    pub NewGlobalRef: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jobject,
    pub DeleteGlobalRef: unsafe extern "C" fn(env: *mut JNIEnv, global_ref: jobject),
    pub DeleteLocalRef: unsafe extern "C" fn(env: *mut JNIEnv, local_ref: jobject),
    pub IsSameObject:
        unsafe extern "C" fn(env: *mut JNIEnv, ref1: jobject, ref2: jobject) -> jboolean,
    pub NewLocalRef: unsafe extern "C" fn(env: *mut JNIEnv, r: jobject) -> jobject,
    pub EnsureLocalCapacity: unsafe extern "C" fn(env: *mut JNIEnv, capacity: jint) -> jint,

    // 27..=33
    pub AllocObject: unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass) -> jobject,
    pub NewObject:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jobject,
    pub NewObjectV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jobject,
    pub NewObjectA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jobject,
    pub GetObjectClass: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jclass,
    pub IsInstanceOf:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, clazz: jclass) -> jboolean,
    pub GetMethodID: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        name: *const c_char,
        sig: *const c_char,
    ) -> jmethodID,

    // 34..=63: Call<Type>Method[ / V / A ]
    pub CallObjectMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jobject,
    pub CallObjectMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jobject,
    pub CallObjectMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jobject,

    pub CallBooleanMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jboolean,
    pub CallBooleanMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jboolean,
    pub CallBooleanMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jboolean,

    pub CallByteMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jbyte,
    pub CallByteMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jbyte,
    pub CallByteMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jbyte,

    pub CallCharMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jchar,
    pub CallCharMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jchar,
    pub CallCharMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jchar,

    pub CallShortMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jshort,
    pub CallShortMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jshort,
    pub CallShortMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jshort,

    pub CallIntMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jint,
    pub CallIntMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jint,
    pub CallIntMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jint,

    pub CallLongMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jlong,
    pub CallLongMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jlong,
    pub CallLongMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jlong,

    pub CallFloatMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jfloat,
    pub CallFloatMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jfloat,
    pub CallFloatMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jfloat,

    pub CallDoubleMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID) -> jdouble,
    pub CallDoubleMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jdouble,
    pub CallDoubleMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jdouble,

    pub CallVoidMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, method_id: jmethodID),
    pub CallVoidMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *mut c_void,
    ),
    pub CallVoidMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        method_id: jmethodID,
        args: *const jvalue,
    ),

    // 64..=93: CallNonvirtual<Type>Method[ / V / A ]
    pub CallNonvirtualObjectMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jobject,
    pub CallNonvirtualObjectMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jobject,
    pub CallNonvirtualObjectMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jobject,

    pub CallNonvirtualBooleanMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jboolean,
    pub CallNonvirtualBooleanMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jboolean,
    pub CallNonvirtualBooleanMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jboolean,

    pub CallNonvirtualByteMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jbyte,
    pub CallNonvirtualByteMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jbyte,
    pub CallNonvirtualByteMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jbyte,

    pub CallNonvirtualCharMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jchar,
    pub CallNonvirtualCharMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jchar,
    pub CallNonvirtualCharMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jchar,

    pub CallNonvirtualShortMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jshort,
    pub CallNonvirtualShortMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jshort,
    pub CallNonvirtualShortMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jshort,

    pub CallNonvirtualIntMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jint,
    pub CallNonvirtualIntMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jint,
    pub CallNonvirtualIntMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jint,

    pub CallNonvirtualLongMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jlong,
    pub CallNonvirtualLongMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jlong,
    pub CallNonvirtualLongMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jlong,

    pub CallNonvirtualFloatMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jfloat,
    pub CallNonvirtualFloatMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jfloat,
    pub CallNonvirtualFloatMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jfloat,

    pub CallNonvirtualDoubleMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ) -> jdouble,
    pub CallNonvirtualDoubleMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jdouble,
    pub CallNonvirtualDoubleMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jdouble,

    pub CallNonvirtualVoidMethod: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
    ),
    pub CallNonvirtualVoidMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ),
    pub CallNonvirtualVoidMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        obj: jobject,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ),

    // 94..=112: Instance Fields
    pub GetFieldID: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        name: *const c_char,
        sig: *const c_char,
    ) -> jfieldID,
    pub GetObjectField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jobject,
    pub GetBooleanField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jboolean,
    pub GetByteField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jbyte,
    pub GetCharField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jchar,
    pub GetShortField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jshort,
    pub GetIntField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jint,
    pub GetLongField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jlong,
    pub GetFloatField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jfloat,
    pub GetDoubleField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> jdouble,
    pub SetObjectField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jobject),
    pub SetBooleanField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jboolean),
    pub SetByteField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jbyte),
    pub SetCharField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jchar),
    pub SetShortField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jshort),
    pub SetIntField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jint),
    pub SetLongField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jlong),
    pub SetFloatField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jfloat),
    pub SetDoubleField:
        unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: jdouble),

    // 113..=143: Static Methods
    pub GetStaticMethodID: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        name: *const c_char,
        sig: *const c_char,
    ) -> jmethodID,

    pub CallStaticObjectMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jobject,
    pub CallStaticObjectMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jobject,
    pub CallStaticObjectMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jobject,

    pub CallStaticBooleanMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jboolean,
    pub CallStaticBooleanMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jboolean,
    pub CallStaticBooleanMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jboolean,

    pub CallStaticByteMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jbyte,
    pub CallStaticByteMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jbyte,
    pub CallStaticByteMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jbyte,

    pub CallStaticCharMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jchar,
    pub CallStaticCharMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jchar,
    pub CallStaticCharMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jchar,

    pub CallStaticShortMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jshort,
    pub CallStaticShortMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jshort,
    pub CallStaticShortMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jshort,

    pub CallStaticIntMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jint,
    pub CallStaticIntMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jint,
    pub CallStaticIntMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jint,

    pub CallStaticLongMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jlong,
    pub CallStaticLongMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jlong,
    pub CallStaticLongMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jlong,

    pub CallStaticFloatMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jfloat,
    pub CallStaticFloatMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jfloat,
    pub CallStaticFloatMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jfloat,

    pub CallStaticDoubleMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID) -> jdouble,
    pub CallStaticDoubleMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ) -> jdouble,
    pub CallStaticDoubleMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ) -> jdouble,

    pub CallStaticVoidMethod:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, method_id: jmethodID),
    pub CallStaticVoidMethodV: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *mut c_void,
    ),
    pub CallStaticVoidMethodA: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        method_id: jmethodID,
        args: *const jvalue,
    ),

    // 144..=162: Static Fields
    pub GetStaticFieldID: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        name: *const c_char,
        sig: *const c_char,
    ) -> jfieldID,
    pub GetStaticObjectField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jobject,
    pub GetStaticBooleanField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jboolean,
    pub GetStaticByteField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jbyte,
    pub GetStaticCharField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jchar,
    pub GetStaticShortField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jshort,
    pub GetStaticIntField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jint,
    pub GetStaticLongField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jlong,
    pub GetStaticFloatField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jfloat,
    pub GetStaticDoubleField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> jdouble,
    pub SetStaticObjectField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jobject),
    pub SetStaticBooleanField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jboolean),
    pub SetStaticByteField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jbyte),
    pub SetStaticCharField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jchar),
    pub SetStaticShortField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jshort),
    pub SetStaticIntField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jint),
    pub SetStaticLongField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jlong),
    pub SetStaticFloatField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jfloat),
    pub SetStaticDoubleField:
        unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass, field_id: jfieldID, val: jdouble),

    // 163..=170: Strings
    pub NewString:
        unsafe extern "C" fn(env: *mut JNIEnv, unicode_chars: *const jchar, len: jsize) -> jstring,
    pub GetStringLength: unsafe extern "C" fn(env: *mut JNIEnv, string: jstring) -> jsize,
    pub GetStringChars: unsafe extern "C" fn(
        env: *mut JNIEnv,
        string: jstring,
        is_copy: *mut jboolean,
    ) -> *const jchar,
    pub ReleaseStringChars:
        unsafe extern "C" fn(env: *mut JNIEnv, string: jstring, chars: *const jchar),
    pub NewStringUTF: unsafe extern "C" fn(env: *mut JNIEnv, bytes: *const c_char) -> jstring,
    pub GetStringUTFLength: unsafe extern "C" fn(env: *mut JNIEnv, string: jstring) -> jsize,
    pub GetStringUTFChars: unsafe extern "C" fn(
        env: *mut JNIEnv,
        string: jstring,
        is_copy: *mut jboolean,
    ) -> *const c_char,
    pub ReleaseStringUTFChars:
        unsafe extern "C" fn(env: *mut JNIEnv, string: jstring, utf: *const c_char),

    // 171..=174: Object Arrays
    pub GetArrayLength: unsafe extern "C" fn(env: *mut JNIEnv, array: jarray) -> jsize,
    pub NewObjectArray: unsafe extern "C" fn(
        env: *mut JNIEnv,
        len: jsize,
        element_class: jclass,
        initial_element: jobject,
    ) -> jobjectArray,
    pub GetObjectArrayElement:
        unsafe extern "C" fn(env: *mut JNIEnv, array: jobjectArray, index: jsize) -> jobject,
    pub SetObjectArrayElement: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jobjectArray,
        index: jsize,
        value: jobject,
    ),

    // 175..=182: New Primitive Arrays
    pub NewBooleanArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jbooleanArray,
    pub NewByteArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jbyteArray,
    pub NewCharArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jcharArray,
    pub NewShortArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jshortArray,
    pub NewIntArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jintArray,
    pub NewLongArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jlongArray,
    pub NewFloatArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jfloatArray,
    pub NewDoubleArray: unsafe extern "C" fn(env: *mut JNIEnv, len: jsize) -> jdoubleArray,

    // 183..=190: Get Primitive Array Elements
    pub GetBooleanArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbooleanArray,
        is_copy: *mut jboolean,
    ) -> *mut jboolean,
    pub GetByteArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbyteArray,
        is_copy: *mut jboolean,
    ) -> *mut jbyte,
    pub GetCharArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jcharArray,
        is_copy: *mut jboolean,
    ) -> *mut jchar,
    pub GetShortArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jshortArray,
        is_copy: *mut jboolean,
    ) -> *mut jshort,
    pub GetIntArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jintArray,
        is_copy: *mut jboolean,
    ) -> *mut jint,
    pub GetLongArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jlongArray,
        is_copy: *mut jboolean,
    ) -> *mut jlong,
    pub GetFloatArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jfloatArray,
        is_copy: *mut jboolean,
    ) -> *mut jfloat,
    pub GetDoubleArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jdoubleArray,
        is_copy: *mut jboolean,
    ) -> *mut jdouble,

    // 191..=198: Release Primitive Array Elements
    pub ReleaseBooleanArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbooleanArray,
        elems: *mut jboolean,
        mode: jint,
    ),
    pub ReleaseByteArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbyteArray,
        elems: *mut jbyte,
        mode: jint,
    ),
    pub ReleaseCharArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jcharArray,
        elems: *mut jchar,
        mode: jint,
    ),
    pub ReleaseShortArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jshortArray,
        elems: *mut jshort,
        mode: jint,
    ),
    pub ReleaseIntArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jintArray,
        elems: *mut jint,
        mode: jint,
    ),
    pub ReleaseLongArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jlongArray,
        elems: *mut jlong,
        mode: jint,
    ),
    pub ReleaseFloatArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jfloatArray,
        elems: *mut jfloat,
        mode: jint,
    ),
    pub ReleaseDoubleArrayElements: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jdoubleArray,
        elems: *mut jdouble,
        mode: jint,
    ),

    // 199..=206: Get Primitive Array Region
    pub GetBooleanArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbooleanArray,
        start: jsize,
        len: jsize,
        buf: *mut jboolean,
    ),
    pub GetByteArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbyteArray,
        start: jsize,
        len: jsize,
        buf: *mut jbyte,
    ),
    pub GetCharArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jcharArray,
        start: jsize,
        len: jsize,
        buf: *mut jchar,
    ),
    pub GetShortArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jshortArray,
        start: jsize,
        len: jsize,
        buf: *mut jshort,
    ),
    pub GetIntArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jintArray,
        start: jsize,
        len: jsize,
        buf: *mut jint,
    ),
    pub GetLongArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jlongArray,
        start: jsize,
        len: jsize,
        buf: *mut jlong,
    ),
    pub GetFloatArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jfloatArray,
        start: jsize,
        len: jsize,
        buf: *mut jfloat,
    ),
    pub GetDoubleArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jdoubleArray,
        start: jsize,
        len: jsize,
        buf: *mut jdouble,
    ),

    // 207..=214: Set Primitive Array Region
    pub SetBooleanArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbooleanArray,
        start: jsize,
        len: jsize,
        buf: *const jboolean,
    ),
    pub SetByteArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jbyteArray,
        start: jsize,
        len: jsize,
        buf: *const jbyte,
    ),
    pub SetCharArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jcharArray,
        start: jsize,
        len: jsize,
        buf: *const jchar,
    ),
    pub SetShortArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jshortArray,
        start: jsize,
        len: jsize,
        buf: *const jshort,
    ),
    pub SetIntArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jintArray,
        start: jsize,
        len: jsize,
        buf: *const jint,
    ),
    pub SetLongArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jlongArray,
        start: jsize,
        len: jsize,
        buf: *const jlong,
    ),
    pub SetFloatArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jfloatArray,
        start: jsize,
        len: jsize,
        buf: *const jfloat,
    ),
    pub SetDoubleArrayRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jdoubleArray,
        start: jsize,
        len: jsize,
        buf: *const jdouble,
    ),

    // 215..=232: Natives, Monitors, VM, String Regions, Critical, Weak, DirectBuffer, RefType
    pub RegisterNatives: unsafe extern "C" fn(
        env: *mut JNIEnv,
        clazz: jclass,
        methods: *const JNINativeMethod,
        n_methods: jint,
    ) -> jint,
    pub UnregisterNatives: unsafe extern "C" fn(env: *mut JNIEnv, clazz: jclass) -> jint,
    pub MonitorEnter: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jint,
    pub MonitorExit: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jint,
    pub GetJavaVM: unsafe extern "C" fn(env: *mut JNIEnv, vm: *mut *mut JavaVM) -> jint,
    pub GetStringRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        str_obj: jstring,
        start: jsize,
        len: jsize,
        buf: *mut jchar,
    ),
    pub GetStringUTFRegion: unsafe extern "C" fn(
        env: *mut JNIEnv,
        str_obj: jstring,
        start: jsize,
        len: jsize,
        buf: *mut c_char,
    ),
    pub GetPrimitiveArrayCritical: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jarray,
        is_copy: *mut jboolean,
    ) -> *mut c_void,
    pub ReleasePrimitiveArrayCritical: unsafe extern "C" fn(
        env: *mut JNIEnv,
        array: jarray,
        carray: *mut c_void,
        mode: jint,
    ),
    pub GetStringCritical: unsafe extern "C" fn(
        env: *mut JNIEnv,
        string: jstring,
        is_copy: *mut jboolean,
    ) -> *const jchar,
    pub ReleaseStringCritical:
        unsafe extern "C" fn(env: *mut JNIEnv, string: jstring, carray: *const jchar),
    pub NewWeakGlobalRef: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jweak,
    pub DeleteWeakGlobalRef: unsafe extern "C" fn(env: *mut JNIEnv, obj: jweak),
    pub ExceptionCheck: unsafe extern "C" fn(env: *mut JNIEnv) -> jboolean,
    pub NewDirectByteBuffer:
        unsafe extern "C" fn(env: *mut JNIEnv, address: *mut c_void, capacity: jlong) -> jobject,
    pub GetDirectBufferAddress: unsafe extern "C" fn(env: *mut JNIEnv, buf: jobject) -> *mut c_void,
    pub GetDirectBufferCapacity: unsafe extern "C" fn(env: *mut JNIEnv, buf: jobject) -> jlong,
    pub GetObjectRefType: unsafe extern "C" fn(env: *mut JNIEnv, obj: jobject) -> jint,
}

unsafe impl Sync for JNIInvokeInterface {}
unsafe impl Sync for JNINativeInterface {}

#[repr(transparent)]
struct SyncConstPtr<T>(*const T);
unsafe impl<T> Sync for SyncConstPtr<T> {}

static JAVA_VM_INSTANCE: SyncConstPtr<JNIInvokeInterface> =
    SyncConstPtr(&JNI_INVOKE_VTABLE as *const JNIInvokeInterface);

static JNI_ENV_INSTANCE: SyncConstPtr<JNINativeInterface> =
    SyncConstPtr(&JNI_NATIVE_VTABLE as *const JNINativeInterface);

/// Returns the `*mut JavaVM` pointer (`JavaVM *` in C) to pass to `JNI_OnLoad`.
pub fn get_java_vm_ptr() -> *mut c_void {
    &JAVA_VM_INSTANCE as *const SyncConstPtr<JNIInvokeInterface> as *mut c_void
}

/// Returns the `*mut JNIEnv` pointer (`JNIEnv *` in C) for the current thread.
pub fn get_jni_env_ptr() -> *mut c_void {
    &JNI_ENV_INSTANCE as *const SyncConstPtr<JNINativeInterface> as *mut c_void
}

// ---------------------------------------------------------------------------
// Per-thread Exception State
// ---------------------------------------------------------------------------

#[cfg(feature = "std")]
mod pending_exc {
    use super::*;
    use core::cell::RefCell;

    std::thread_local! {
        /// Stores a global ref handle to the current thread's pending exception, if any.
        static PENDING_EXCEPTION: RefCell<Option<JHandle>> = const { RefCell::new(None) };
    }

    pub fn get() -> Option<JHandle> {
        PENDING_EXCEPTION.with(|cell| *cell.borrow())
    }

    pub fn replace(val: Option<JHandle>) -> Option<JHandle> {
        PENDING_EXCEPTION.with(|cell| core::mem::replace(&mut *cell.borrow_mut(), val))
    }

    pub fn take() -> Option<JHandle> {
        PENDING_EXCEPTION.with(|cell| cell.borrow_mut().take())
    }

    pub fn is_some() -> bool {
        PENDING_EXCEPTION.with(|cell| cell.borrow().is_some())
    }
}

#[cfg(not(feature = "std"))]
mod pending_exc {
    use super::*;

    static PENDING_EXCEPTIONS: OnceLock<Mutex<BTreeMap<u64, JHandle>>> = OnceLock::new();

    fn map() -> &'static Mutex<BTreeMap<u64, JHandle>> {
        PENDING_EXCEPTIONS.get_or_init(|| Mutex::new(BTreeMap::new()))
    }

    pub fn get() -> Option<JHandle> {
        let tid = crate::pal::current_thread_id();
        map().lock().unwrap().get(&tid).copied()
    }

    pub fn replace(val: Option<JHandle>) -> Option<JHandle> {
        let tid = crate::pal::current_thread_id();
        let mut guard = map().lock().unwrap();
        match val {
            Some(h) => guard.insert(tid, h),
            None => guard.remove(&tid),
        }
    }

    pub fn take() -> Option<JHandle> {
        let tid = crate::pal::current_thread_id();
        map().lock().unwrap().remove(&tid)
    }

    pub fn is_some() -> bool {
        let tid = crate::pal::current_thread_id();
        map().lock().unwrap().contains_key(&tid)
    }
}

fn set_pending_exception_handle(rt: &JniRuntime, handle: JHandle) {
    let global = if handle == NULL_HANDLE {
        None
    } else {
        let g = rt.objects.new_global_ref(handle);
        if g == NULL_HANDLE {
            None
        } else {
            Some(g)
        }
    };
    if let Some(old) = pending_exc::replace(global) {
        rt.objects.delete_global_ref(old);
    }
}

pub fn throw_exception(rt: &JniRuntime, exc: &JniException) {
    let h = rt.objects.alloc_local(JObjectData::Throwable {
        class_name: exc.class_name.clone(),
        message: exc.message.clone(),
    });
    set_pending_exception_handle(rt, h);
    rt.objects.delete_local_ref(h);
}

fn clear_pending_exception(rt: &JniRuntime) {
    if let Some(old) = pending_exc::take() {
        rt.objects.delete_global_ref(old);
    }
}

fn has_pending_exception() -> bool {
    pending_exc::is_some()
}

// ---------------------------------------------------------------------------
// Pinned String & Array Allocations (safe Release* without leaks or UB)
// ---------------------------------------------------------------------------

enum PinnedArray {
    Boolean(Box<[jboolean]>),
    Byte(Box<[jbyte]>),
    Char(Box<[jchar]>),
    Short(Box<[jshort]>),
    Int(Box<[jint]>),
    Long(Box<[jlong]>),
    Float(Box<[jfloat]>),
    Double(Box<[jdouble]>),
}

fn utf8_pins() -> &'static Mutex<BTreeMap<usize, Box<[u8]>>> {
    static MAP: OnceLock<Mutex<BTreeMap<usize, Box<[u8]>>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(BTreeMap::new()))
}

fn utf16_pins() -> &'static Mutex<BTreeMap<usize, Box<[jchar]>>> {
    static MAP: OnceLock<Mutex<BTreeMap<usize, Box<[jchar]>>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(BTreeMap::new()))
}

fn array_pins() -> &'static Mutex<BTreeMap<usize, PinnedArray>> {
    static MAP: OnceLock<Mutex<BTreeMap<usize, PinnedArray>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(BTreeMap::new()))
}

// ---------------------------------------------------------------------------
// Helpers: C string reading, class name extraction, signature parsing
// ---------------------------------------------------------------------------

unsafe fn read_cstr(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    CStr::from_ptr(p).to_string_lossy().into_owned()
}

fn class_name_from_jclass(rt: &JniRuntime, clazz: jclass) -> Option<String> {
    let h = jobject_to_handle(clazz);
    rt.objects.with_object(h, |obj| match obj {
        JObjectData::Class(name) => name.clone(),
        other => other.class_name().to_string(),
    })
}

/// Parses the parameter portion of a JNI method signature (e.g. `(ILjava/lang/String;[B)V`)
/// and extracts the corresponding values from a `jvalue` array.
pub unsafe fn parse_jvalue_args(sig: &str, args: *const jvalue) -> Vec<JniArg> {
    let mut out = Vec::new();
    let bytes = sig.as_bytes();
    let mut i = 0;
    if bytes.first() != Some(&b'(') {
        return out;
    }
    i += 1;
    let mut arg_idx = 0usize;

    while i < bytes.len() && bytes[i] != b')' {
        let jv = if args.is_null() {
            jvalue::default()
        } else {
            *args.add(arg_idx)
        };
        arg_idx += 1;

        match bytes[i] {
            b'Z' => {
                out.push(JniArg::Bool(jv.z != 0));
                i += 1;
            }
            b'B' => {
                out.push(JniArg::Byte(jv.b));
                i += 1;
            }
            b'C' => {
                out.push(JniArg::Char(jv.c));
                i += 1;
            }
            b'S' => {
                out.push(JniArg::Short(jv.s));
                i += 1;
            }
            b'I' => {
                out.push(JniArg::Int(jv.i));
                i += 1;
            }
            b'J' => {
                out.push(JniArg::Long(jv.j));
                i += 1;
            }
            b'F' => {
                out.push(JniArg::Float(jv.f));
                i += 1;
            }
            b'D' => {
                out.push(JniArg::Double(jv.d));
                i += 1;
            }
            b'L' => {
                out.push(JniArg::Object(jobject_to_handle(jv.l)));
                i += 1;
                while i < bytes.len() && bytes[i] != b';' {
                    i += 1;
                }
                if i < bytes.len() {
                    i += 1; // skip ';'
                }
            }
            b'[' => {
                out.push(JniArg::Object(jobject_to_handle(jv.l)));
                while i < bytes.len() && bytes[i] == b'[' {
                    i += 1;
                }
                if i < bytes.len() {
                    if bytes[i] == b'L' {
                        i += 1;
                        while i < bytes.len() && bytes[i] != b';' {
                            i += 1;
                        }
                        if i < bytes.len() {
                            i += 1;
                        }
                    } else {
                        i += 1;
                    }
                }
            }
            _ => {
                i += 1;
            }
        }
    }
    out
}

unsafe fn invoke_method_a(
    this: jobject,
    method_id: jmethodID,
    args: *const jvalue,
) -> Option<JniRet> {
    if method_id.is_null() {
        return None;
    }
    let rt = global_runtime();
    let desc = &*method_id;
    let parsed = parse_jvalue_args(&desc.sig, args);
    match (desc.handler)(rt, jobject_to_handle(this), &parsed) {
        Ok(ret) => Some(ret),
        Err(exc) => {
            throw_exception(rt, &exc);
            None
        }
    }
}

unsafe fn invoke_method_noargs(this: jobject, method_id: jmethodID) -> Option<JniRet> {
    if method_id.is_null() {
        return None;
    }
    let rt = global_runtime();
    let desc = &*method_id;
    match (desc.handler)(rt, jobject_to_handle(this), &[]) {
        Ok(ret) => Some(ret),
        Err(exc) => {
            throw_exception(rt, &exc);
            None
        }
    }
}

// ---------------------------------------------------------------------------
// JavaVM Functions
// ---------------------------------------------------------------------------

unsafe extern "C" fn vm_destroy_java_vm(_vm: *mut JavaVM) -> jint {
    JNI_OK
}

unsafe extern "C" fn vm_attach_current_thread(
    _vm: *mut JavaVM,
    penv: *mut *mut c_void,
    _args: *mut c_void,
) -> jint {
    if !penv.is_null() {
        *penv = get_jni_env_ptr();
    }
    JNI_OK
}

unsafe extern "C" fn vm_detach_current_thread(_vm: *mut JavaVM) -> jint {
    JNI_OK
}

unsafe extern "C" fn vm_get_env(
    _vm: *mut JavaVM,
    penv: *mut *mut c_void,
    version: jint,
) -> jint {
    if penv.is_null() {
        return JNI_EINVAL;
    }
    if (JNI_VERSION_1_1..=JNI_VERSION_1_6).contains(&version) {
        *penv = get_jni_env_ptr();
        JNI_OK
    } else {
        *penv = ptr::null_mut();
        JNI_EVERSION
    }
}

unsafe extern "C" fn vm_attach_current_thread_as_daemon(
    vm: *mut JavaVM,
    penv: *mut *mut c_void,
    args: *mut c_void,
) -> jint {
    vm_attach_current_thread(vm, penv, args)
}

// ---------------------------------------------------------------------------
// JNIEnv: Version, Class, Reflection
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_get_version(_env: *mut JNIEnv) -> jint {
    JNI_VERSION_1_6
}

unsafe extern "C" fn env_define_class(
    _env: *mut JNIEnv,
    _name: *const c_char,
    _loader: jobject,
    _buf: *const jbyte,
    _buf_len: jsize,
) -> jclass {
    ptr::null_mut()
}

unsafe extern "C" fn env_find_class(_env: *mut JNIEnv, name: *const c_char) -> jclass {
    if name.is_null() {
        return ptr::null_mut();
    }
    let class_name = read_cstr(name);
    if class_name.is_empty() {
        return ptr::null_mut();
    }
    let rt = global_runtime();
    handle_to_jobject(rt.find_class_handle(&class_name))
}

unsafe extern "C" fn env_from_reflected_method(_env: *mut JNIEnv, method: jobject) -> jmethodID {
    let rt = global_runtime();
    let info = rt.objects.with_object(jobject_to_handle(method), |obj| match obj {
        JObjectData::ReflectMethod {
            class_name,
            method_name,
            sig,
            is_static,
            ..
        } => Some((class_name.clone(), method_name.clone(), sig.clone(), *is_static)),
        _ => None,
    });
    let Some(Some((cls, name, sig, is_static))) = info else {
        return ptr::null();
    };
    let reg = rt.registry.read().unwrap();
    let found = reg
        .find_method(&cls, &name, &sig, is_static)
        .or_else(|| reg.find_method_fuzzy(&cls, &name, &sig, is_static));
    if let Some(m) = found {
        return m as jmethodID;
    }
    drop(reg);
    crate::registry::make_noop_method(&cls, &name, &sig, is_static) as jmethodID
}

unsafe extern "C" fn env_from_reflected_field(_env: *mut JNIEnv, field: jobject) -> jfieldID {
    let rt = global_runtime();
    let info = rt.objects.with_object(jobject_to_handle(field), |obj| match obj {
        JObjectData::ReflectField {
            class_name,
            field_name,
            sig,
            is_static,
        } => Some((class_name.clone(), field_name.clone(), sig.clone(), *is_static)),
        _ => None,
    });
    let Some(Some((cls, name, sig, is_static))) = info else {
        return ptr::null();
    };
    let reg = rt.registry.read().unwrap();
    reg.find_field(&cls, &name, &sig, is_static)
        .map(|f| f as jfieldID)
        .unwrap_or(ptr::null())
}

unsafe extern "C" fn env_to_reflected_method(
    _env: *mut JNIEnv,
    _cls: jclass,
    method_id: jmethodID,
    is_static: jboolean,
) -> jobject {
    if method_id.is_null() {
        return ptr::null_mut();
    }
    let rt = global_runtime();
    let desc = &*method_id;
    let h = rt.objects.alloc_local(JObjectData::ReflectMethod {
        class_name: desc.class_name.clone(),
        method_name: desc.name.clone(),
        sig: desc.sig.clone(),
        is_static: is_static != 0 || desc.is_static,
        is_ctor: desc.name == "<init>",
    });
    handle_to_jobject(h)
}

unsafe extern "C" fn env_to_reflected_field(
    _env: *mut JNIEnv,
    _cls: jclass,
    field_id: jfieldID,
    is_static: jboolean,
) -> jobject {
    if field_id.is_null() {
        return ptr::null_mut();
    }
    let rt = global_runtime();
    let desc = &*field_id;
    let h = rt.objects.alloc_local(JObjectData::ReflectField {
        class_name: desc.class_name.clone(),
        field_name: desc.name.clone(),
        sig: desc.sig.clone(),
        is_static: is_static != 0 || desc.is_static,
    });
    handle_to_jobject(h)
}

unsafe extern "C" fn env_get_superclass(_env: *mut JNIEnv, clazz: jclass) -> jclass {
    let rt = global_runtime();
    let Some(name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null_mut();
    };
    if name == "java/lang/Object" {
        return ptr::null_mut();
    }
    let sup = rt
        .registry
        .read()
        .unwrap()
        .get_class(&name)
        .and_then(|c| c.super_class.clone());
    match sup {
        Some(s) => handle_to_jobject(rt.find_class_handle(&s)),
        None => ptr::null_mut(),
    }
}

unsafe extern "C" fn env_is_assignable_from(
    _env: *mut JNIEnv,
    sub: jclass,
    sup: jclass,
) -> jboolean {
    let rt = global_runtime();
    let (Some(sub_name), Some(sup_name)) = (
        class_name_from_jclass(rt, sub),
        class_name_from_jclass(rt, sup),
    ) else {
        return JNI_FALSE;
    };
    if rt
        .registry
        .read()
        .unwrap()
        .is_assignable_from(&sub_name, &sup_name)
    {
        JNI_TRUE
    } else {
        JNI_FALSE
    }
}

// ---------------------------------------------------------------------------
// JNIEnv: Exceptions
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_throw(_env: *mut JNIEnv, obj: jthrowable) -> jint {
    let h = jobject_to_handle(obj);
    if h == NULL_HANDLE {
        return JNI_ERR;
    }
    let rt = global_runtime();
    set_pending_exception_handle(rt, h);
    JNI_OK
}

unsafe extern "C" fn env_throw_new(
    _env: *mut JNIEnv,
    clazz: jclass,
    message: *const c_char,
) -> jint {
    let rt = global_runtime();
    let class_name =
        class_name_from_jclass(rt, clazz).unwrap_or_else(|| "java/lang/RuntimeException".into());
    let msg = read_cstr(message);
    throw_exception(rt, &JniException::new(class_name, msg));
    JNI_OK
}

unsafe extern "C" fn env_exception_occurred(_env: *mut JNIEnv) -> jthrowable {
    let rt = global_runtime();
    let g = pending_exc::get();
    match g {
        Some(h) => handle_to_jobject(rt.objects.new_local_ref(h)),
        None => ptr::null_mut(),
    }
}

unsafe extern "C" fn env_exception_describe(_env: *mut JNIEnv) {
    let rt = global_runtime();
    let g = pending_exc::get();
    if let Some(h) = g {
        rt.objects.with_object(h, |obj| match obj {
            JObjectData::Throwable {
                class_name,
                message,
            } => {
                crate::jf_eprintln!("[jni_fake] Exception in thread: {class_name}: {message}");
            }
            other => {
                crate::jf_eprintln!("[jni_fake] Exception in thread: {}", other.class_name());
            }
        });
    }
}

unsafe extern "C" fn env_exception_clear(_env: *mut JNIEnv) {
    clear_pending_exception(global_runtime());
}

unsafe extern "C" fn env_fatal_error(_env: *mut JNIEnv, msg: *const c_char) {
    let s = read_cstr(msg);
    crate::jf_eprintln!("[jni_fake] FatalError: {s}");
}

unsafe extern "C" fn env_exception_check(_env: *mut JNIEnv) -> jboolean {
    if has_pending_exception() {
        JNI_TRUE
    } else {
        JNI_FALSE
    }
}

// ---------------------------------------------------------------------------
// JNIEnv: References & Local Frames
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_push_local_frame(_env: *mut JNIEnv, capacity: jint) -> jint {
    global_runtime().objects.push_local_frame(capacity)
}

unsafe extern "C" fn env_pop_local_frame(_env: *mut JNIEnv, result: jobject) -> jobject {
    handle_to_jobject(
        global_runtime()
            .objects
            .pop_local_frame(jobject_to_handle(result)),
    )
}

unsafe extern "C" fn env_new_global_ref(_env: *mut JNIEnv, obj: jobject) -> jobject {
    handle_to_jobject(
        global_runtime()
            .objects
            .new_global_ref(jobject_to_handle(obj)),
    )
}

unsafe extern "C" fn env_delete_global_ref(_env: *mut JNIEnv, global_ref: jobject) {
    global_runtime()
        .objects
        .delete_global_ref(jobject_to_handle(global_ref));
}

unsafe extern "C" fn env_delete_local_ref(_env: *mut JNIEnv, local_ref: jobject) {
    global_runtime()
        .objects
        .delete_local_ref(jobject_to_handle(local_ref));
}

unsafe extern "C" fn env_is_same_object(
    _env: *mut JNIEnv,
    ref1: jobject,
    ref2: jobject,
) -> jboolean {
    if global_runtime()
        .objects
        .is_same_object(jobject_to_handle(ref1), jobject_to_handle(ref2))
    {
        JNI_TRUE
    } else {
        JNI_FALSE
    }
}

unsafe extern "C" fn env_new_local_ref(_env: *mut JNIEnv, r: jobject) -> jobject {
    handle_to_jobject(global_runtime().objects.new_local_ref(jobject_to_handle(r)))
}

unsafe extern "C" fn env_ensure_local_capacity(_env: *mut JNIEnv, _capacity: jint) -> jint {
    JNI_OK
}

unsafe extern "C" fn env_new_weak_global_ref(_env: *mut JNIEnv, obj: jobject) -> jweak {
    handle_to_jobject(
        global_runtime()
            .objects
            .new_weak_global_ref(jobject_to_handle(obj)),
    )
}

unsafe extern "C" fn env_delete_weak_global_ref(_env: *mut JNIEnv, obj: jweak) {
    global_runtime()
        .objects
        .delete_weak_global_ref(jobject_to_handle(obj));
}

unsafe extern "C" fn env_get_object_ref_type(_env: *mut JNIEnv, obj: jobject) -> jint {
    global_runtime().objects.ref_type(jobject_to_handle(obj))
}

// ---------------------------------------------------------------------------
// JNIEnv: Objects, Classes, Method IDs, Calls
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_alloc_object(_env: *mut JNIEnv, clazz: jclass) -> jobject {
    let rt = global_runtime();
    let Some(name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null_mut();
    };
    handle_to_jobject(rt.new_empty_instance(name))
}

unsafe extern "C" fn env_new_object_a(
    _env: *mut JNIEnv,
    clazz: jclass,
    method_id: jmethodID,
    args: *const jvalue,
) -> jobject {
    let rt = global_runtime();
    let Some(name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null_mut();
    };
    let this = rt.new_empty_instance(name);
    if method_id.is_null() {
        return handle_to_jobject(this);
    }
    let desc = &*method_id;
    let parsed = parse_jvalue_args(&desc.sig, args);
    match (desc.handler)(rt, this, &parsed) {
        Ok(JniRet::Object(h)) if h != NULL_HANDLE => {
            if h != this {
                rt.objects.delete_local_ref(this);
            }
            handle_to_jobject(h)
        }
        Ok(_) => handle_to_jobject(this),
        Err(exc) => {
            rt.objects.delete_local_ref(this);
            throw_exception(rt, &exc);
            ptr::null_mut()
        }
    }
}

unsafe extern "C" fn env_new_object(
    env: *mut JNIEnv,
    clazz: jclass,
    method_id: jmethodID,
) -> jobject {
    env_new_object_a(env, clazz, method_id, ptr::null())
}

unsafe extern "C" fn env_new_object_v(
    env: *mut JNIEnv,
    clazz: jclass,
    method_id: jmethodID,
    _args: *mut c_void,
) -> jobject {
    env_new_object_a(env, clazz, method_id, ptr::null())
}

unsafe extern "C" fn env_get_object_class(_env: *mut JNIEnv, obj: jobject) -> jclass {
    let rt = global_runtime();
    let Some(name) = rt.objects.class_name_of(jobject_to_handle(obj)) else {
        return ptr::null_mut();
    };
    handle_to_jobject(rt.find_class_handle(&name))
}

unsafe extern "C" fn env_is_instance_of(
    _env: *mut JNIEnv,
    obj: jobject,
    clazz: jclass,
) -> jboolean {
    if obj.is_null() {
        // Per JNI specification, NULL is an instance of any class.
        return JNI_TRUE;
    }
    let rt = global_runtime();
    let (Some(obj_cls), Some(target_cls)) = (
        rt.objects.class_name_of(jobject_to_handle(obj)),
        class_name_from_jclass(rt, clazz),
    ) else {
        return JNI_FALSE;
    };
    if rt
        .registry
        .read()
        .unwrap()
        .is_assignable_from(&obj_cls, &target_cls)
    {
        JNI_TRUE
    } else {
        JNI_FALSE
    }
}

unsafe extern "C" fn env_get_method_id(
    _env: *mut JNIEnv,
    clazz: jclass,
    name: *const c_char,
    sig: *const c_char,
) -> jmethodID {
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null();
    };
    let mname = read_cstr(name);
    let msig = read_cstr(sig);
    let found = rt
        .registry
        .read()
        .unwrap()
        .find_method(&class_name, &mname, &msig, false);
    match found {
        Some(desc) => desc as jmethodID,
        None => {
            if class_name != "snx/dalvik/Runtime" {
                jf_debug!("[jni_fake] MISS method: {class_name}.{mname}{msig}");
            }
            throw_exception(
                rt,
                &JniException::new(
                    "java/lang/NoSuchMethodError",
                    format!("{class_name}.{mname}{msig}"),
                ),
            );
            ptr::null()
        }
    }
}

unsafe extern "C" fn env_get_static_method_id(
    _env: *mut JNIEnv,
    clazz: jclass,
    name: *const c_char,
    sig: *const c_char,
) -> jmethodID {
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null();
    };
    let mname = read_cstr(name);
    let msig = read_cstr(sig);
    let found = rt
        .registry
        .read()
        .unwrap()
        .find_method(&class_name, &mname, &msig, true);
    match found {
        Some(desc) => desc as jmethodID,
        None => {
            if class_name != "snx/dalvik/Runtime" {
                jf_debug!("[jni_fake] MISS method: {class_name}.{mname}{msig}");
            }
            throw_exception(
                rt,
                &JniException::new(
                    "java/lang/NoSuchMethodError",
                    format!("{class_name}.{mname}{msig}"),
                ),
            );
            ptr::null()
        }
    }
}

// Helper macro without external `paste` crate: explicit function names per type.
macro_rules! impl_call_family {
    (
        $call:ident, $call_v:ident, $call_a:ident,
        $nv:ident, $nv_v:ident, $nv_a:ident,
        $st:ident, $st_v:ident, $st_a:ident,
        $ret_ty:ty, $default:expr, $conv:expr
    ) => {
        unsafe extern "C" fn $call(
            _env: *mut JNIEnv,
            obj: jobject,
            method_id: jmethodID,
        ) -> $ret_ty {
            invoke_method_noargs(obj, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $call_v(
            _env: *mut JNIEnv,
            obj: jobject,
            method_id: jmethodID,
            _args: *mut c_void,
        ) -> $ret_ty {
            invoke_method_noargs(obj, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $call_a(
            _env: *mut JNIEnv,
            obj: jobject,
            method_id: jmethodID,
            args: *const jvalue,
        ) -> $ret_ty {
            invoke_method_a(obj, method_id, args)
                .map($conv)
                .unwrap_or($default)
        }

        unsafe extern "C" fn $nv(
            _env: *mut JNIEnv,
            obj: jobject,
            _clazz: jclass,
            method_id: jmethodID,
        ) -> $ret_ty {
            invoke_method_noargs(obj, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $nv_v(
            _env: *mut JNIEnv,
            obj: jobject,
            _clazz: jclass,
            method_id: jmethodID,
            _args: *mut c_void,
        ) -> $ret_ty {
            invoke_method_noargs(obj, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $nv_a(
            _env: *mut JNIEnv,
            obj: jobject,
            _clazz: jclass,
            method_id: jmethodID,
            args: *const jvalue,
        ) -> $ret_ty {
            invoke_method_a(obj, method_id, args)
                .map($conv)
                .unwrap_or($default)
        }

        unsafe extern "C" fn $st(
            _env: *mut JNIEnv,
            clazz: jclass,
            method_id: jmethodID,
        ) -> $ret_ty {
            invoke_method_noargs(clazz, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $st_v(
            _env: *mut JNIEnv,
            clazz: jclass,
            method_id: jmethodID,
            _args: *mut c_void,
        ) -> $ret_ty {
            invoke_method_noargs(clazz, method_id)
                .map($conv)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $st_a(
            _env: *mut JNIEnv,
            clazz: jclass,
            method_id: jmethodID,
            args: *const jvalue,
        ) -> $ret_ty {
            invoke_method_a(clazz, method_id, args)
                .map($conv)
                .unwrap_or($default)
        }
    };
}

impl_call_family!(
    env_call_object_method, env_call_object_method_v, env_call_object_method_a,
    env_call_nv_object_method, env_call_nv_object_method_v, env_call_nv_object_method_a,
    env_call_static_object_method, env_call_static_object_method_v, env_call_static_object_method_a,
    jobject, ptr::null_mut(), |r: JniRet| handle_to_jobject(r.into_handle())
);
impl_call_family!(
    env_call_boolean_method, env_call_boolean_method_v, env_call_boolean_method_a,
    env_call_nv_boolean_method, env_call_nv_boolean_method_v, env_call_nv_boolean_method_a,
    env_call_static_boolean_method, env_call_static_boolean_method_v, env_call_static_boolean_method_a,
    jboolean, JNI_FALSE, |r: JniRet| if r.into_bool() { JNI_TRUE } else { JNI_FALSE }
);
impl_call_family!(
    env_call_byte_method, env_call_byte_method_v, env_call_byte_method_a,
    env_call_nv_byte_method, env_call_nv_byte_method_v, env_call_nv_byte_method_a,
    env_call_static_byte_method, env_call_static_byte_method_v, env_call_static_byte_method_a,
    jbyte, 0, |r: JniRet| r.into_byte()
);
impl_call_family!(
    env_call_char_method, env_call_char_method_v, env_call_char_method_a,
    env_call_nv_char_method, env_call_nv_char_method_v, env_call_nv_char_method_a,
    env_call_static_char_method, env_call_static_char_method_v, env_call_static_char_method_a,
    jchar, 0, |r: JniRet| r.into_char()
);
impl_call_family!(
    env_call_short_method, env_call_short_method_v, env_call_short_method_a,
    env_call_nv_short_method, env_call_nv_short_method_v, env_call_nv_short_method_a,
    env_call_static_short_method, env_call_static_short_method_v, env_call_static_short_method_a,
    jshort, 0, |r: JniRet| r.into_short()
);
impl_call_family!(
    env_call_int_method, env_call_int_method_v, env_call_int_method_a,
    env_call_nv_int_method, env_call_nv_int_method_v, env_call_nv_int_method_a,
    env_call_static_int_method, env_call_static_int_method_v, env_call_static_int_method_a,
    jint, 0, |r: JniRet| r.into_int()
);
impl_call_family!(
    env_call_long_method, env_call_long_method_v, env_call_long_method_a,
    env_call_nv_long_method, env_call_nv_long_method_v, env_call_nv_long_method_a,
    env_call_static_long_method, env_call_static_long_method_v, env_call_static_long_method_a,
    jlong, 0, |r: JniRet| r.into_long()
);
impl_call_family!(
    env_call_float_method, env_call_float_method_v, env_call_float_method_a,
    env_call_nv_float_method, env_call_nv_float_method_v, env_call_nv_float_method_a,
    env_call_static_float_method, env_call_static_float_method_v, env_call_static_float_method_a,
    jfloat, 0.0, |r: JniRet| r.into_float()
);
impl_call_family!(
    env_call_double_method, env_call_double_method_v, env_call_double_method_a,
    env_call_nv_double_method, env_call_nv_double_method_v, env_call_nv_double_method_a,
    env_call_static_double_method, env_call_static_double_method_v, env_call_static_double_method_a,
    jdouble, 0.0, |r: JniRet| r.into_double()
);
impl_call_family!(
    env_call_void_method, env_call_void_method_v, env_call_void_method_a,
    env_call_nv_void_method, env_call_nv_void_method_v, env_call_nv_void_method_a,
    env_call_static_void_method, env_call_static_void_method_v, env_call_static_void_method_a,
    (), (), |_: JniRet| ()
);

// ---------------------------------------------------------------------------
// JNIEnv: Fields (Instance & Static)
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_get_field_id(
    _env: *mut JNIEnv,
    clazz: jclass,
    name: *const c_char,
    sig: *const c_char,
) -> jfieldID {
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null();
    };
    let fname = read_cstr(name);
    let fsig = read_cstr(sig);
    let found = rt
        .registry
        .read()
        .unwrap()
        .find_field(&class_name, &fname, &fsig, false);
    match found {
        Some(desc) => desc as jfieldID,
        None => {
            throw_exception(
                rt,
                &JniException::new(
                    "java/lang/NoSuchFieldError",
                    format!("{class_name}.{fname}:{fsig}"),
                ),
            );
            ptr::null()
        }
    }
}

unsafe extern "C" fn env_get_static_field_id(
    _env: *mut JNIEnv,
    clazz: jclass,
    name: *const c_char,
    sig: *const c_char,
) -> jfieldID {
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return ptr::null();
    };
    let fname = read_cstr(name);
    let fsig = read_cstr(sig);
    let found = rt
        .registry
        .read()
        .unwrap()
        .find_field(&class_name, &fname, &fsig, true);
    match found {
        Some(desc) => desc as jfieldID,
        None => {
            throw_exception(
                rt,
                &JniException::new(
                    "java/lang/NoSuchFieldError",
                    format!("{class_name}.{fname}:{fsig}"),
                ),
            );
            ptr::null()
        }
    }
}

unsafe fn get_field_inner(this: jobject, field_id: jfieldID) -> Option<JniRet> {
    if field_id.is_null() {
        return None;
    }
    let rt = global_runtime();
    let desc = &*field_id;
    match (desc.getter)(rt, jobject_to_handle(this)) {
        Ok(ret) => Some(ret),
        Err(exc) => {
            throw_exception(rt, &exc);
            None
        }
    }
}

unsafe fn set_field_inner(this: jobject, field_id: jfieldID, val: JniArg) {
    if field_id.is_null() {
        return;
    }
    let rt = global_runtime();
    let desc = &*field_id;
    if let Some(setter) = desc.setter {
        if let Err(exc) = setter(rt, jobject_to_handle(this), val) {
            throw_exception(rt, &exc);
        }
    }
}

macro_rules! impl_field_family {
    (
        $get:ident, $set:ident, $sget:ident, $sset:ident,
        $ty:ty, $default:expr, $conv_ret:expr, $to_arg:expr
    ) => {
        unsafe extern "C" fn $get(_env: *mut JNIEnv, obj: jobject, field_id: jfieldID) -> $ty {
            get_field_inner(obj, field_id)
                .map($conv_ret)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $set(_env: *mut JNIEnv, obj: jobject, field_id: jfieldID, val: $ty) {
            set_field_inner(obj, field_id, ($to_arg)(val));
        }
        unsafe extern "C" fn $sget(_env: *mut JNIEnv, clazz: jclass, field_id: jfieldID) -> $ty {
            get_field_inner(clazz, field_id)
                .map($conv_ret)
                .unwrap_or($default)
        }
        unsafe extern "C" fn $sset(
            _env: *mut JNIEnv,
            clazz: jclass,
            field_id: jfieldID,
            val: $ty,
        ) {
            set_field_inner(clazz, field_id, ($to_arg)(val));
        }
    };
}

impl_field_family!(
    env_get_object_field, env_set_object_field, env_get_static_object_field, env_set_static_object_field,
    jobject, ptr::null_mut(), |r: JniRet| handle_to_jobject(r.into_handle()), |v: jobject| JniArg::Object(jobject_to_handle(v))
);
impl_field_family!(
    env_get_boolean_field, env_set_boolean_field, env_get_static_boolean_field, env_set_static_boolean_field,
    jboolean, JNI_FALSE, |r: JniRet| if r.into_bool() { JNI_TRUE } else { JNI_FALSE }, |v: jboolean| JniArg::Bool(v != 0)
);
impl_field_family!(
    env_get_byte_field, env_set_byte_field, env_get_static_byte_field, env_set_static_byte_field,
    jbyte, 0, |r: JniRet| r.into_byte(), JniArg::Byte
);
impl_field_family!(
    env_get_char_field, env_set_char_field, env_get_static_char_field, env_set_static_char_field,
    jchar, 0, |r: JniRet| r.into_char(), JniArg::Char
);
impl_field_family!(
    env_get_short_field, env_set_short_field, env_get_static_short_field, env_set_static_short_field,
    jshort, 0, |r: JniRet| r.into_short(), JniArg::Short
);
impl_field_family!(
    env_get_int_field, env_set_int_field, env_get_static_int_field, env_set_static_int_field,
    jint, 0, |r: JniRet| r.into_int(), JniArg::Int
);
impl_field_family!(
    env_get_long_field, env_set_long_field, env_get_static_long_field, env_set_static_long_field,
    jlong, 0, |r: JniRet| r.into_long(), JniArg::Long
);
impl_field_family!(
    env_get_float_field, env_set_float_field, env_get_static_float_field, env_set_static_float_field,
    jfloat, 0.0, |r: JniRet| r.into_float(), JniArg::Float
);
impl_field_family!(
    env_get_double_field, env_set_double_field, env_get_static_double_field, env_set_static_double_field,
    jdouble, 0.0, |r: JniRet| r.into_double(), JniArg::Double
);

// ---------------------------------------------------------------------------
// JNIEnv: Strings
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_new_string(
    _env: *mut JNIEnv,
    unicode_chars: *const jchar,
    len: jsize,
) -> jstring {
    let s = if unicode_chars.is_null() || len <= 0 {
        String::new()
    } else {
        let slice = core::slice::from_raw_parts(unicode_chars, len as usize);
        String::from_utf16_lossy(slice)
    };
    handle_to_jobject(global_runtime().new_string(s))
}

unsafe extern "C" fn env_get_string_length(_env: *mut JNIEnv, string: jstring) -> jsize {
    global_runtime()
        .get_string(jobject_to_handle(string))
        .map(|s| s.encode_utf16().count() as jsize)
        .unwrap_or(0)
}

unsafe extern "C" fn env_get_string_chars(
    _env: *mut JNIEnv,
    string: jstring,
    is_copy: *mut jboolean,
) -> *const jchar {
    let Some(s) = global_runtime().get_string(jobject_to_handle(string)) else {
        return ptr::null();
    };
    if !is_copy.is_null() {
        *is_copy = JNI_TRUE;
    }
    let mut buf: Vec<jchar> = s.encode_utf16().collect();
    buf.push(0);
    let boxed = buf.into_boxed_slice();
    let ptr = boxed.as_ptr();
    utf16_pins().lock().unwrap().insert(ptr as usize, boxed);
    ptr
}

unsafe extern "C" fn env_release_string_chars(
    _env: *mut JNIEnv,
    _string: jstring,
    chars: *const jchar,
) {
    if !chars.is_null() {
        utf16_pins().lock().unwrap().remove(&(chars as usize));
    }
}

unsafe extern "C" fn env_new_string_utf(_env: *mut JNIEnv, bytes: *const c_char) -> jstring {
    if bytes.is_null() {
        return ptr::null_mut();
    }
    let s = read_cstr(bytes);
    handle_to_jobject(global_runtime().new_string(s))
}

unsafe extern "C" fn env_get_string_utf_length(_env: *mut JNIEnv, string: jstring) -> jsize {
    global_runtime()
        .get_string(jobject_to_handle(string))
        .map(|s| s.len() as jsize)
        .unwrap_or(0)
}

unsafe extern "C" fn env_get_string_utf_chars(
    _env: *mut JNIEnv,
    string: jstring,
    is_copy: *mut jboolean,
) -> *const c_char {
    let Some(s) = global_runtime().get_string(jobject_to_handle(string)) else {
        return ptr::null();
    };
    if !is_copy.is_null() {
        *is_copy = JNI_TRUE;
    }
    let mut buf = Vec::with_capacity(s.len() + 1);
    for &b in s.as_bytes() {
        if b == 0 {
            // Modified UTF-8 encoding for embedded NUL
            buf.push(0xC0);
            buf.push(0x80);
        } else {
            buf.push(b);
        }
    }
    buf.push(0);
    let boxed = buf.into_boxed_slice();
    let ptr = boxed.as_ptr() as *const c_char;
    utf8_pins().lock().unwrap().insert(ptr as usize, boxed);
    ptr
}

unsafe extern "C" fn env_release_string_utf_chars(
    _env: *mut JNIEnv,
    _string: jstring,
    utf: *const c_char,
) {
    if !utf.is_null() {
        utf8_pins().lock().unwrap().remove(&(utf as usize));
    }
}

unsafe extern "C" fn env_get_string_region(
    _env: *mut JNIEnv,
    str_obj: jstring,
    start: jsize,
    len: jsize,
    buf: *mut jchar,
) {
    let rt = global_runtime();
    let Some(s) = rt.get_string(jobject_to_handle(str_obj)) else {
        return;
    };
    let units: Vec<jchar> = s.encode_utf16().collect();
    if start < 0 || len < 0 || (start as usize + len as usize) > units.len() {
        throw_exception(
            rt,
            &JniException::new("java/lang/StringIndexOutOfBoundsException", "GetStringRegion"),
        );
        return;
    }
    if !buf.is_null() && len > 0 {
        ptr::copy_nonoverlapping(units.as_ptr().add(start as usize), buf, len as usize);
    }
}

unsafe extern "C" fn env_get_string_utf_region(
    _env: *mut JNIEnv,
    str_obj: jstring,
    start: jsize,
    len: jsize,
    buf: *mut c_char,
) {
    let rt = global_runtime();
    let Some(s) = rt.get_string(jobject_to_handle(str_obj)) else {
        return;
    };
    let units: Vec<jchar> = s.encode_utf16().collect();
    if start < 0 || len < 0 || (start as usize + len as usize) > units.len() {
        throw_exception(
            rt,
            &JniException::new(
                "java/lang/StringIndexOutOfBoundsException",
                "GetStringUTFRegion",
            ),
        );
        return;
    }
    if !buf.is_null() {
        let sub = String::from_utf16_lossy(&units[start as usize..(start + len) as usize]);
        let bytes = sub.as_bytes();
        ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, bytes.len());
        *(buf as *mut u8).add(bytes.len()) = 0;
    }
}

unsafe extern "C" fn env_get_string_critical(
    env: *mut JNIEnv,
    string: jstring,
    is_copy: *mut jboolean,
) -> *const jchar {
    env_get_string_chars(env, string, is_copy)
}

unsafe extern "C" fn env_release_string_critical(
    env: *mut JNIEnv,
    string: jstring,
    carray: *const jchar,
) {
    env_release_string_chars(env, string, carray);
}

// ---------------------------------------------------------------------------
// JNIEnv: Arrays (Object & Primitive)
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_get_array_length(_env: *mut JNIEnv, array: jarray) -> jsize {
    global_runtime()
        .objects
        .with_object(jobject_to_handle(array), |obj| match obj {
            JObjectData::BooleanArray(v) => v.len() as jsize,
            JObjectData::ByteArray(v) => v.len() as jsize,
            JObjectData::CharArray(v) => v.len() as jsize,
            JObjectData::ShortArray(v) => v.len() as jsize,
            JObjectData::IntArray(v) => v.len() as jsize,
            JObjectData::LongArray(v) => v.len() as jsize,
            JObjectData::FloatArray(v) => v.len() as jsize,
            JObjectData::DoubleArray(v) => v.len() as jsize,
            JObjectData::ObjectArray { elems, .. } => elems.len() as jsize,
            _ => 0,
        })
        .unwrap_or(0)
}

unsafe extern "C" fn env_new_object_array(
    _env: *mut JNIEnv,
    len: jsize,
    element_class: jclass,
    initial_element: jobject,
) -> jobjectArray {
    if len < 0 {
        return ptr::null_mut();
    }
    let rt = global_runtime();
    let elem_cls =
        class_name_from_jclass(rt, element_class).unwrap_or_else(|| "java/lang/Object".into());
    let init_h = jobject_to_handle(initial_element);
    let elems = vec![init_h; len as usize];
    handle_to_jobject(rt.new_object_array(elem_cls, elems))
}

unsafe extern "C" fn env_get_object_array_element(
    _env: *mut JNIEnv,
    array: jobjectArray,
    index: jsize,
) -> jobject {
    let rt = global_runtime();
    let res = rt.objects.with_object(jobject_to_handle(array), |obj| match obj {
        JObjectData::ObjectArray { elems, .. } => {
            if index < 0 || (index as usize) >= elems.len() {
                Err(())
            } else {
                Ok(elems[index as usize])
            }
        }
        _ => Err(()),
    });
    match res {
        Some(Ok(h)) => {
            if h == NULL_HANDLE {
                ptr::null_mut()
            } else {
                handle_to_jobject(rt.objects.new_local_ref(h))
            }
        }
        _ => {
            throw_exception(
                rt,
                &JniException::new(
                    "java/lang/ArrayIndexOutOfBoundsException",
                    format!("index {index}"),
                ),
            );
            ptr::null_mut()
        }
    }
}

unsafe extern "C" fn env_set_object_array_element(
    _env: *mut JNIEnv,
    array: jobjectArray,
    index: jsize,
    value: jobject,
) {
    let rt = global_runtime();
    let val_h = jobject_to_handle(value);
    let res = rt
        .objects
        .with_object_mut(jobject_to_handle(array), |obj| match obj {
            JObjectData::ObjectArray { elems, .. } => {
                if index < 0 || (index as usize) >= elems.len() {
                    Err(())
                } else {
                    elems[index as usize] = val_h;
                    Ok(())
                }
            }
            _ => Err(()),
        });
    if !matches!(res, Some(Ok(()))) {
        throw_exception(
            rt,
            &JniException::new(
                "java/lang/ArrayIndexOutOfBoundsException",
                format!("index {index}"),
            ),
        );
    }
}

macro_rules! impl_prim_array {
    (
        $variant:ident, $pin_variant:ident, $elem_ty:ty, $zero:expr,
        $new_fn:ident, $get_elems:ident, $rel_elems:ident, $get_reg:ident, $set_reg:ident
    ) => {
        unsafe extern "C" fn $new_fn(_env: *mut JNIEnv, len: jsize) -> jarray {
            if len < 0 {
                return ptr::null_mut();
            }
            let h = global_runtime()
                .objects
                .alloc_local(JObjectData::$variant(vec![$zero; len as usize]));
            handle_to_jobject(h)
        }

        unsafe extern "C" fn $get_elems(
            _env: *mut JNIEnv,
            array: jarray,
            is_copy: *mut jboolean,
        ) -> *mut $elem_ty {
            let rt = global_runtime();
            let cloned = rt.objects.with_object(jobject_to_handle(array), |obj| match obj {
                JObjectData::$variant(v) => Some(v.clone().into_boxed_slice()),
                _ => None,
            });
            let Some(Some(mut boxed)) = cloned else {
                return ptr::null_mut();
            };
            if !is_copy.is_null() {
                *is_copy = JNI_TRUE;
            }
            let ptr = boxed.as_mut_ptr();
            array_pins()
                .lock()
                .unwrap()
                .insert(ptr as usize, PinnedArray::$pin_variant(boxed));
            ptr
        }

        unsafe extern "C" fn $rel_elems(
            _env: *mut JNIEnv,
            array: jarray,
            elems: *mut $elem_ty,
            mode: jint,
        ) {
            if elems.is_null() {
                return;
            }
            let key = elems as usize;
            let mut pins = array_pins().lock().unwrap();
            if mode != JNI_ABORT {
                if let Some(PinnedArray::$pin_variant(boxed)) = pins.get(&key) {
                    let data: Vec<$elem_ty> = boxed.to_vec();
                    drop(pins);
                    global_runtime()
                        .objects
                        .with_object_mut(jobject_to_handle(array), |obj| {
                            if let JObjectData::$variant(v) = obj {
                                let n = v.len().min(data.len());
                                v[..n].copy_from_slice(&data[..n]);
                            }
                        });
                    if mode != JNI_COMMIT {
                        array_pins().lock().unwrap().remove(&key);
                    }
                    return;
                }
            }
            if mode != JNI_COMMIT {
                pins.remove(&key);
            }
        }

        unsafe extern "C" fn $get_reg(
            _env: *mut JNIEnv,
            array: jarray,
            start: jsize,
            len: jsize,
            buf: *mut $elem_ty,
        ) {
            let rt = global_runtime();
            let ok = rt.objects.with_object(jobject_to_handle(array), |obj| match obj {
                JObjectData::$variant(v) => {
                    if start < 0 || len < 0 || (start as usize + len as usize) > v.len() {
                        false
                    } else {
                        if !buf.is_null() && len > 0 {
                            ptr::copy_nonoverlapping(
                                v.as_ptr().add(start as usize),
                                buf,
                                len as usize,
                            );
                        }
                        true
                    }
                }
                _ => false,
            });
            if ok != Some(true) {
                throw_exception(
                    rt,
                    &JniException::new("java/lang/ArrayIndexOutOfBoundsException", "GetArrayRegion"),
                );
            }
        }

        unsafe extern "C" fn $set_reg(
            _env: *mut JNIEnv,
            array: jarray,
            start: jsize,
            len: jsize,
            buf: *const $elem_ty,
        ) {
            let rt = global_runtime();
            let ok = rt
                .objects
                .with_object_mut(jobject_to_handle(array), |obj| match obj {
                    JObjectData::$variant(v) => {
                        if start < 0 || len < 0 || (start as usize + len as usize) > v.len() {
                            false
                        } else {
                            if !buf.is_null() && len > 0 {
                                ptr::copy_nonoverlapping(
                                    buf,
                                    v.as_mut_ptr().add(start as usize),
                                    len as usize,
                                );
                            }
                            true
                        }
                    }
                    _ => false,
                });
            if ok != Some(true) {
                throw_exception(
                    rt,
                    &JniException::new("java/lang/ArrayIndexOutOfBoundsException", "SetArrayRegion"),
                );
            }
        }
    };
}

impl_prim_array!(
    BooleanArray, Boolean, jboolean, 0,
    env_new_boolean_array, env_get_boolean_array_elements, env_release_boolean_array_elements,
    env_get_boolean_array_region, env_set_boolean_array_region
);
impl_prim_array!(
    ByteArray, Byte, jbyte, 0,
    env_new_byte_array, env_get_byte_array_elements, env_release_byte_array_elements,
    env_get_byte_array_region, env_set_byte_array_region
);
impl_prim_array!(
    CharArray, Char, jchar, 0,
    env_new_char_array, env_get_char_array_elements, env_release_char_array_elements,
    env_get_char_array_region, env_set_char_array_region
);
impl_prim_array!(
    ShortArray, Short, jshort, 0,
    env_new_short_array, env_get_short_array_elements, env_release_short_array_elements,
    env_get_short_array_region, env_set_short_array_region
);
impl_prim_array!(
    IntArray, Int, jint, 0,
    env_new_int_array, env_get_int_array_elements, env_release_int_array_elements,
    env_get_int_array_region, env_set_int_array_region
);
impl_prim_array!(
    LongArray, Long, jlong, 0,
    env_new_long_array, env_get_long_array_elements, env_release_long_array_elements,
    env_get_long_array_region, env_set_long_array_region
);
impl_prim_array!(
    FloatArray, Float, jfloat, 0.0,
    env_new_float_array, env_get_float_array_elements, env_release_float_array_elements,
    env_get_float_array_region, env_set_float_array_region
);
impl_prim_array!(
    DoubleArray, Double, jdouble, 0.0,
    env_new_double_array, env_get_double_array_elements, env_release_double_array_elements,
    env_get_double_array_region, env_set_double_array_region
);

unsafe extern "C" fn env_get_primitive_array_critical(
    env: *mut JNIEnv,
    array: jarray,
    is_copy: *mut jboolean,
) -> *mut c_void {
    let kind = global_runtime()
        .objects
        .with_object(jobject_to_handle(array), |obj| match obj {
            JObjectData::BooleanArray(_) => 1,
            JObjectData::ByteArray(_) => 2,
            JObjectData::CharArray(_) => 3,
            JObjectData::ShortArray(_) => 4,
            JObjectData::IntArray(_) => 5,
            JObjectData::LongArray(_) => 6,
            JObjectData::FloatArray(_) => 7,
            JObjectData::DoubleArray(_) => 8,
            _ => 0,
        })
        .unwrap_or(0);
    match kind {
        1 => env_get_boolean_array_elements(env, array, is_copy) as *mut c_void,
        2 => env_get_byte_array_elements(env, array, is_copy) as *mut c_void,
        3 => env_get_char_array_elements(env, array, is_copy) as *mut c_void,
        4 => env_get_short_array_elements(env, array, is_copy) as *mut c_void,
        5 => env_get_int_array_elements(env, array, is_copy) as *mut c_void,
        6 => env_get_long_array_elements(env, array, is_copy) as *mut c_void,
        7 => env_get_float_array_elements(env, array, is_copy) as *mut c_void,
        8 => env_get_double_array_elements(env, array, is_copy) as *mut c_void,
        _ => ptr::null_mut(),
    }
}

unsafe extern "C" fn env_release_primitive_array_critical(
    env: *mut JNIEnv,
    array: jarray,
    carray: *mut c_void,
    mode: jint,
) {
    let kind = global_runtime()
        .objects
        .with_object(jobject_to_handle(array), |obj| match obj {
            JObjectData::BooleanArray(_) => 1,
            JObjectData::ByteArray(_) => 2,
            JObjectData::CharArray(_) => 3,
            JObjectData::ShortArray(_) => 4,
            JObjectData::IntArray(_) => 5,
            JObjectData::LongArray(_) => 6,
            JObjectData::FloatArray(_) => 7,
            JObjectData::DoubleArray(_) => 8,
            _ => 0,
        })
        .unwrap_or(0);
    match kind {
        1 => env_release_boolean_array_elements(env, array, carray as *mut jboolean, mode),
        2 => env_release_byte_array_elements(env, array, carray as *mut jbyte, mode),
        3 => env_release_char_array_elements(env, array, carray as *mut jchar, mode),
        4 => env_release_short_array_elements(env, array, carray as *mut jshort, mode),
        5 => env_release_int_array_elements(env, array, carray as *mut jint, mode),
        6 => env_release_long_array_elements(env, array, carray as *mut jlong, mode),
        7 => env_release_float_array_elements(env, array, carray as *mut jfloat, mode),
        8 => env_release_double_array_elements(env, array, carray as *mut jdouble, mode),
        _ => {}
    }
}

// ---------------------------------------------------------------------------
// JNIEnv: Direct Buffers, Natives, Monitors, GetJavaVM
// ---------------------------------------------------------------------------

unsafe extern "C" fn env_register_natives(
    _env: *mut JNIEnv,
    clazz: jclass,
    methods: *const JNINativeMethod,
    n_methods: jint,
) -> jint {
    if methods.is_null() || n_methods < 0 {
        return JNI_ERR;
    }
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return JNI_ERR;
    };
    for i in 0..(n_methods as usize) {
        let m = &*methods.add(i);
        let name = read_cstr(m.name);
        let sig = read_cstr(m.signature);
        rt.register_native(&class_name, &name, &sig, m.fn_ptr as usize);
    }
    JNI_OK
}

unsafe extern "C" fn env_unregister_natives(_env: *mut JNIEnv, clazz: jclass) -> jint {
    let rt = global_runtime();
    let Some(class_name) = class_name_from_jclass(rt, clazz) else {
        return JNI_ERR;
    };
    rt.natives
        .write()
        .unwrap()
        .retain(|(cls, _, _), _| cls != &class_name);
    JNI_OK
}

unsafe extern "C" fn env_monitor_enter(_env: *mut JNIEnv, _obj: jobject) -> jint {
    JNI_OK
}

unsafe extern "C" fn env_monitor_exit(_env: *mut JNIEnv, _obj: jobject) -> jint {
    JNI_OK
}

unsafe extern "C" fn env_get_java_vm(_env: *mut JNIEnv, vm: *mut *mut JavaVM) -> jint {
    if vm.is_null() {
        return JNI_EINVAL;
    }
    *vm = get_java_vm_ptr() as *mut JavaVM;
    JNI_OK
}

unsafe extern "C" fn env_new_direct_byte_buffer(
    _env: *mut JNIEnv,
    address: *mut c_void,
    capacity: jlong,
) -> jobject {
    if capacity < 0 {
        return ptr::null_mut();
    }
    handle_to_jobject(
        global_runtime().new_external_direct_buffer(address as *mut u8, capacity as usize),
    )
}

unsafe extern "C" fn env_get_direct_buffer_address(_env: *mut JNIEnv, buf: jobject) -> *mut c_void {
    global_runtime()
        .objects
        .with_object(jobject_to_handle(buf), |obj| match obj {
            JObjectData::DirectBuffer { ptr, .. } => ptr.0 as *mut c_void,
            _ => ptr::null_mut(),
        })
        .unwrap_or(ptr::null_mut())
}

unsafe extern "C" fn env_get_direct_buffer_capacity(_env: *mut JNIEnv, buf: jobject) -> jlong {
    global_runtime()
        .objects
        .with_object(jobject_to_handle(buf), |obj| match obj {
            JObjectData::DirectBuffer { cap, .. } => *cap as jlong,
            _ => -1,
        })
        .unwrap_or(-1)
}

// ---------------------------------------------------------------------------
// Static Vtable Instances
// ---------------------------------------------------------------------------

static JNI_INVOKE_VTABLE: JNIInvokeInterface = JNIInvokeInterface {
    reserved0: ptr::null_mut(),
    reserved1: ptr::null_mut(),
    reserved2: ptr::null_mut(),
    DestroyJavaVM: vm_destroy_java_vm,
    AttachCurrentThread: vm_attach_current_thread,
    DetachCurrentThread: vm_detach_current_thread,
    GetEnv: vm_get_env,
    AttachCurrentThreadAsDaemon: vm_attach_current_thread_as_daemon,
};

static JNI_NATIVE_VTABLE: JNINativeInterface = JNINativeInterface {
    reserved0: ptr::null_mut(),
    reserved1: ptr::null_mut(),
    reserved2: ptr::null_mut(),
    reserved3: ptr::null_mut(),

    GetVersion: env_get_version,
    DefineClass: env_define_class,
    FindClass: env_find_class,
    FromReflectedMethod: env_from_reflected_method,
    FromReflectedField: env_from_reflected_field,
    ToReflectedMethod: env_to_reflected_method,
    GetSuperclass: env_get_superclass,
    IsAssignableFrom: env_is_assignable_from,
    ToReflectedField: env_to_reflected_field,

    Throw: env_throw,
    ThrowNew: env_throw_new,
    ExceptionOccurred: env_exception_occurred,
    ExceptionDescribe: env_exception_describe,
    ExceptionClear: env_exception_clear,
    FatalError: env_fatal_error,

    PushLocalFrame: env_push_local_frame,
    PopLocalFrame: env_pop_local_frame,
    NewGlobalRef: env_new_global_ref,
    DeleteGlobalRef: env_delete_global_ref,
    DeleteLocalRef: env_delete_local_ref,
    IsSameObject: env_is_same_object,
    NewLocalRef: env_new_local_ref,
    EnsureLocalCapacity: env_ensure_local_capacity,

    AllocObject: env_alloc_object,
    NewObject: env_new_object,
    NewObjectV: env_new_object_v,
    NewObjectA: env_new_object_a,
    GetObjectClass: env_get_object_class,
    IsInstanceOf: env_is_instance_of,
    GetMethodID: env_get_method_id,

    CallObjectMethod: env_call_object_method,
    CallObjectMethodV: env_call_object_method_v,
    CallObjectMethodA: env_call_object_method_a,
    CallBooleanMethod: env_call_boolean_method,
    CallBooleanMethodV: env_call_boolean_method_v,
    CallBooleanMethodA: env_call_boolean_method_a,
    CallByteMethod: env_call_byte_method,
    CallByteMethodV: env_call_byte_method_v,
    CallByteMethodA: env_call_byte_method_a,
    CallCharMethod: env_call_char_method,
    CallCharMethodV: env_call_char_method_v,
    CallCharMethodA: env_call_char_method_a,
    CallShortMethod: env_call_short_method,
    CallShortMethodV: env_call_short_method_v,
    CallShortMethodA: env_call_short_method_a,
    CallIntMethod: env_call_int_method,
    CallIntMethodV: env_call_int_method_v,
    CallIntMethodA: env_call_int_method_a,
    CallLongMethod: env_call_long_method,
    CallLongMethodV: env_call_long_method_v,
    CallLongMethodA: env_call_long_method_a,
    CallFloatMethod: env_call_float_method,
    CallFloatMethodV: env_call_float_method_v,
    CallFloatMethodA: env_call_float_method_a,
    CallDoubleMethod: env_call_double_method,
    CallDoubleMethodV: env_call_double_method_v,
    CallDoubleMethodA: env_call_double_method_a,
    CallVoidMethod: env_call_void_method,
    CallVoidMethodV: env_call_void_method_v,
    CallVoidMethodA: env_call_void_method_a,

    CallNonvirtualObjectMethod: env_call_nv_object_method,
    CallNonvirtualObjectMethodV: env_call_nv_object_method_v,
    CallNonvirtualObjectMethodA: env_call_nv_object_method_a,
    CallNonvirtualBooleanMethod: env_call_nv_boolean_method,
    CallNonvirtualBooleanMethodV: env_call_nv_boolean_method_v,
    CallNonvirtualBooleanMethodA: env_call_nv_boolean_method_a,
    CallNonvirtualByteMethod: env_call_nv_byte_method,
    CallNonvirtualByteMethodV: env_call_nv_byte_method_v,
    CallNonvirtualByteMethodA: env_call_nv_byte_method_a,
    CallNonvirtualCharMethod: env_call_nv_char_method,
    CallNonvirtualCharMethodV: env_call_nv_char_method_v,
    CallNonvirtualCharMethodA: env_call_nv_char_method_a,
    CallNonvirtualShortMethod: env_call_nv_short_method,
    CallNonvirtualShortMethodV: env_call_nv_short_method_v,
    CallNonvirtualShortMethodA: env_call_nv_short_method_a,
    CallNonvirtualIntMethod: env_call_nv_int_method,
    CallNonvirtualIntMethodV: env_call_nv_int_method_v,
    CallNonvirtualIntMethodA: env_call_nv_int_method_a,
    CallNonvirtualLongMethod: env_call_nv_long_method,
    CallNonvirtualLongMethodV: env_call_nv_long_method_v,
    CallNonvirtualLongMethodA: env_call_nv_long_method_a,
    CallNonvirtualFloatMethod: env_call_nv_float_method,
    CallNonvirtualFloatMethodV: env_call_nv_float_method_v,
    CallNonvirtualFloatMethodA: env_call_nv_float_method_a,
    CallNonvirtualDoubleMethod: env_call_nv_double_method,
    CallNonvirtualDoubleMethodV: env_call_nv_double_method_v,
    CallNonvirtualDoubleMethodA: env_call_nv_double_method_a,
    CallNonvirtualVoidMethod: env_call_nv_void_method,
    CallNonvirtualVoidMethodV: env_call_nv_void_method_v,
    CallNonvirtualVoidMethodA: env_call_nv_void_method_a,

    GetFieldID: env_get_field_id,
    GetObjectField: env_get_object_field,
    GetBooleanField: env_get_boolean_field,
    GetByteField: env_get_byte_field,
    GetCharField: env_get_char_field,
    GetShortField: env_get_short_field,
    GetIntField: env_get_int_field,
    GetLongField: env_get_long_field,
    GetFloatField: env_get_float_field,
    GetDoubleField: env_get_double_field,
    SetObjectField: env_set_object_field,
    SetBooleanField: env_set_boolean_field,
    SetByteField: env_set_byte_field,
    SetCharField: env_set_char_field,
    SetShortField: env_set_short_field,
    SetIntField: env_set_int_field,
    SetLongField: env_set_long_field,
    SetFloatField: env_set_float_field,
    SetDoubleField: env_set_double_field,

    GetStaticMethodID: env_get_static_method_id,
    CallStaticObjectMethod: env_call_static_object_method,
    CallStaticObjectMethodV: env_call_static_object_method_v,
    CallStaticObjectMethodA: env_call_static_object_method_a,
    CallStaticBooleanMethod: env_call_static_boolean_method,
    CallStaticBooleanMethodV: env_call_static_boolean_method_v,
    CallStaticBooleanMethodA: env_call_static_boolean_method_a,
    CallStaticByteMethod: env_call_static_byte_method,
    CallStaticByteMethodV: env_call_static_byte_method_v,
    CallStaticByteMethodA: env_call_static_byte_method_a,
    CallStaticCharMethod: env_call_static_char_method,
    CallStaticCharMethodV: env_call_static_char_method_v,
    CallStaticCharMethodA: env_call_static_char_method_a,
    CallStaticShortMethod: env_call_static_short_method,
    CallStaticShortMethodV: env_call_static_short_method_v,
    CallStaticShortMethodA: env_call_static_short_method_a,
    CallStaticIntMethod: env_call_static_int_method,
    CallStaticIntMethodV: env_call_static_int_method_v,
    CallStaticIntMethodA: env_call_static_int_method_a,
    CallStaticLongMethod: env_call_static_long_method,
    CallStaticLongMethodV: env_call_static_long_method_v,
    CallStaticLongMethodA: env_call_static_long_method_a,
    CallStaticFloatMethod: env_call_static_float_method,
    CallStaticFloatMethodV: env_call_static_float_method_v,
    CallStaticFloatMethodA: env_call_static_float_method_a,
    CallStaticDoubleMethod: env_call_static_double_method,
    CallStaticDoubleMethodV: env_call_static_double_method_v,
    CallStaticDoubleMethodA: env_call_static_double_method_a,
    CallStaticVoidMethod: env_call_static_void_method,
    CallStaticVoidMethodV: env_call_static_void_method_v,
    CallStaticVoidMethodA: env_call_static_void_method_a,

    GetStaticFieldID: env_get_static_field_id,
    GetStaticObjectField: env_get_static_object_field,
    GetStaticBooleanField: env_get_static_boolean_field,
    GetStaticByteField: env_get_static_byte_field,
    GetStaticCharField: env_get_static_char_field,
    GetStaticShortField: env_get_static_short_field,
    GetStaticIntField: env_get_static_int_field,
    GetStaticLongField: env_get_static_long_field,
    GetStaticFloatField: env_get_static_float_field,
    GetStaticDoubleField: env_get_static_double_field,
    SetStaticObjectField: env_set_static_object_field,
    SetStaticBooleanField: env_set_static_boolean_field,
    SetStaticByteField: env_set_static_byte_field,
    SetStaticCharField: env_set_static_char_field,
    SetStaticShortField: env_set_static_short_field,
    SetStaticIntField: env_set_static_int_field,
    SetStaticLongField: env_set_static_long_field,
    SetStaticFloatField: env_set_static_float_field,
    SetStaticDoubleField: env_set_static_double_field,

    NewString: env_new_string,
    GetStringLength: env_get_string_length,
    GetStringChars: env_get_string_chars,
    ReleaseStringChars: env_release_string_chars,
    NewStringUTF: env_new_string_utf,
    GetStringUTFLength: env_get_string_utf_length,
    GetStringUTFChars: env_get_string_utf_chars,
    ReleaseStringUTFChars: env_release_string_utf_chars,

    GetArrayLength: env_get_array_length,
    NewObjectArray: env_new_object_array,
    GetObjectArrayElement: env_get_object_array_element,
    SetObjectArrayElement: env_set_object_array_element,

    NewBooleanArray: env_new_boolean_array,
    NewByteArray: env_new_byte_array,
    NewCharArray: env_new_char_array,
    NewShortArray: env_new_short_array,
    NewIntArray: env_new_int_array,
    NewLongArray: env_new_long_array,
    NewFloatArray: env_new_float_array,
    NewDoubleArray: env_new_double_array,

    GetBooleanArrayElements: env_get_boolean_array_elements,
    GetByteArrayElements: env_get_byte_array_elements,
    GetCharArrayElements: env_get_char_array_elements,
    GetShortArrayElements: env_get_short_array_elements,
    GetIntArrayElements: env_get_int_array_elements,
    GetLongArrayElements: env_get_long_array_elements,
    GetFloatArrayElements: env_get_float_array_elements,
    GetDoubleArrayElements: env_get_double_array_elements,

    ReleaseBooleanArrayElements: env_release_boolean_array_elements,
    ReleaseByteArrayElements: env_release_byte_array_elements,
    ReleaseCharArrayElements: env_release_char_array_elements,
    ReleaseShortArrayElements: env_release_short_array_elements,
    ReleaseIntArrayElements: env_release_int_array_elements,
    ReleaseLongArrayElements: env_release_long_array_elements,
    ReleaseFloatArrayElements: env_release_float_array_elements,
    ReleaseDoubleArrayElements: env_release_double_array_elements,

    GetBooleanArrayRegion: env_get_boolean_array_region,
    GetByteArrayRegion: env_get_byte_array_region,
    GetCharArrayRegion: env_get_char_array_region,
    GetShortArrayRegion: env_get_short_array_region,
    GetIntArrayRegion: env_get_int_array_region,
    GetLongArrayRegion: env_get_long_array_region,
    GetFloatArrayRegion: env_get_float_array_region,
    GetDoubleArrayRegion: env_get_double_array_region,

    SetBooleanArrayRegion: env_set_boolean_array_region,
    SetByteArrayRegion: env_set_byte_array_region,
    SetCharArrayRegion: env_set_char_array_region,
    SetShortArrayRegion: env_set_short_array_region,
    SetIntArrayRegion: env_set_int_array_region,
    SetLongArrayRegion: env_set_long_array_region,
    SetFloatArrayRegion: env_set_float_array_region,
    SetDoubleArrayRegion: env_set_double_array_region,

    RegisterNatives: env_register_natives,
    UnregisterNatives: env_unregister_natives,
    MonitorEnter: env_monitor_enter,
    MonitorExit: env_monitor_exit,
    GetJavaVM: env_get_java_vm,
    GetStringRegion: env_get_string_region,
    GetStringUTFRegion: env_get_string_utf_region,
    GetPrimitiveArrayCritical: env_get_primitive_array_critical,
    ReleasePrimitiveArrayCritical: env_release_primitive_array_critical,
    GetStringCritical: env_get_string_critical,
    ReleaseStringCritical: env_release_string_critical,
    NewWeakGlobalRef: env_new_weak_global_ref,
    DeleteWeakGlobalRef: env_delete_weak_global_ref,
    ExceptionCheck: env_exception_check,
    NewDirectByteBuffer: env_new_direct_byte_buffer,
    GetDirectBufferAddress: env_get_direct_buffer_address,
    GetDirectBufferCapacity: env_get_direct_buffer_capacity,
    GetObjectRefType: env_get_object_ref_type,
};

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;
    use std::mem::{offset_of, size_of};

    #[test]
    fn test_vtable_abi_layout() {
        let ptr_sz = size_of::<*const c_void>();
        assert_eq!(size_of::<JNIInvokeInterface>(), 8 * ptr_sz);
        assert_eq!(size_of::<JNINativeInterface>(), 233 * ptr_sz);

        // Verify landmark JNI 1.6 slot indices.
        assert_eq!(offset_of!(JNIInvokeInterface, DestroyJavaVM) / ptr_sz, 3);
        assert_eq!(offset_of!(JNIInvokeInterface, GetEnv) / ptr_sz, 6);
        assert_eq!(
            offset_of!(JNIInvokeInterface, AttachCurrentThreadAsDaemon) / ptr_sz,
            7
        );

        assert_eq!(offset_of!(JNINativeInterface, GetVersion) / ptr_sz, 4);
        assert_eq!(offset_of!(JNINativeInterface, FindClass) / ptr_sz, 6);
        assert_eq!(offset_of!(JNINativeInterface, PushLocalFrame) / ptr_sz, 19);
        assert_eq!(offset_of!(JNINativeInterface, NewGlobalRef) / ptr_sz, 21);
        assert_eq!(offset_of!(JNINativeInterface, GetMethodID) / ptr_sz, 33);
        assert_eq!(offset_of!(JNINativeInterface, CallObjectMethod) / ptr_sz, 34);
        assert_eq!(
            offset_of!(JNINativeInterface, CallNonvirtualObjectMethod) / ptr_sz,
            64
        );
        assert_eq!(offset_of!(JNINativeInterface, GetFieldID) / ptr_sz, 94);
        assert_eq!(
            offset_of!(JNINativeInterface, GetStaticMethodID) / ptr_sz,
            113
        );
        assert_eq!(
            offset_of!(JNINativeInterface, GetStaticFieldID) / ptr_sz,
            144
        );
        assert_eq!(offset_of!(JNINativeInterface, NewString) / ptr_sz, 163);
        assert_eq!(offset_of!(JNINativeInterface, GetArrayLength) / ptr_sz, 171);
        assert_eq!(offset_of!(JNINativeInterface, RegisterNatives) / ptr_sz, 215);
        assert_eq!(offset_of!(JNINativeInterface, GetJavaVM) / ptr_sz, 219);
        assert_eq!(offset_of!(JNINativeInterface, ExceptionCheck) / ptr_sz, 228);
        assert_eq!(
            offset_of!(JNINativeInterface, NewDirectByteBuffer) / ptr_sz,
            229
        );
        assert_eq!(
            offset_of!(JNINativeInterface, GetObjectRefType) / ptr_sz,
            232
        );
    }

    #[test]
    fn test_vm_and_env_version_and_attach() {
        unsafe {
            let vm = get_java_vm_ptr() as *mut JavaVM;
            assert!(!vm.is_null());

            let mut env_ptr: *mut c_void = ptr::null_mut();
            assert_eq!(
                ((**vm).GetEnv)(vm, &mut env_ptr, JNI_VERSION_1_6),
                JNI_OK
            );
            assert_eq!(env_ptr, get_jni_env_ptr());

            // Unsupported future version returns JNI_EVERSION.
            let mut bad_env: *mut c_void = ptr::null_mut();
            assert_eq!(((**vm).GetEnv)(vm, &mut bad_env, 0x0009_0000), JNI_EVERSION);
            assert!(bad_env.is_null());

            let mut attached_env: *mut c_void = ptr::null_mut();
            assert_eq!(
                ((**vm).AttachCurrentThread)(vm, &mut attached_env, ptr::null_mut()),
                JNI_OK
            );
            assert_eq!(attached_env, env_ptr);

            let env = env_ptr as *mut JNIEnv;
            assert_eq!(((**env).GetVersion)(env), JNI_VERSION_1_6);

            let mut vm_out: *mut JavaVM = ptr::null_mut();
            assert_eq!(((**env).GetJavaVM)(env, &mut vm_out), JNI_OK);
            assert_eq!(vm_out, vm);
        }
    }

    #[test]
    fn test_strings_via_vtable() {
        unsafe {
            let env = get_jni_env_ptr() as *mut JNIEnv;
            let raw = CString::new("Hello Priconne!").unwrap();
            let jstr = ((**env).NewStringUTF)(env, raw.as_ptr());
            assert!(!jstr.is_null());
            assert_eq!(((**env).GetStringUTFLength)(env, jstr), 15);
            assert_eq!(((**env).GetStringLength)(env, jstr), 15);

            let mut is_copy: jboolean = JNI_FALSE;
            let utf = ((**env).GetStringUTFChars)(env, jstr, &mut is_copy);
            assert!(!utf.is_null());
            assert_eq!(is_copy, JNI_TRUE);
            assert_eq!(CStr::from_ptr(utf).to_str().unwrap(), "Hello Priconne!");
            ((**env).ReleaseStringUTFChars)(env, jstr, utf);

            let mut region_buf = [0u16; 5];
            ((**env).GetStringRegion)(env, jstr, 0, 5, region_buf.as_mut_ptr());
            assert_eq!(String::from_utf16(&region_buf).unwrap(), "Hello");

            ((**env).DeleteLocalRef)(env, jstr);
        }
    }

    #[test]
    fn test_int_array_and_elements_via_vtable() {
        unsafe {
            let env = get_jni_env_ptr() as *mut JNIEnv;
            let arr = ((**env).NewIntArray)(env, 4);
            assert!(!arr.is_null());
            assert_eq!(((**env).GetArrayLength)(env, arr), 4);

            let src = [10i32, 20, 30, 40];
            ((**env).SetIntArrayRegion)(env, arr, 0, 4, src.as_ptr());

            let mut dst = [0i32; 4];
            ((**env).GetIntArrayRegion)(env, arr, 0, 4, dst.as_mut_ptr());
            assert_eq!(dst, src);

            // Modify via GetIntArrayElements + ReleaseIntArrayElements(mode=0)
            let elems = ((**env).GetIntArrayElements)(env, arr, ptr::null_mut());
            assert!(!elems.is_null());
            *elems.add(2) = 999;
            ((**env).ReleaseIntArrayElements)(env, arr, elems, 0);

            ((**env).GetIntArrayRegion)(env, arr, 0, 4, dst.as_mut_ptr());
            assert_eq!(dst, [10, 20, 999, 40]);

            ((**env).DeleteLocalRef)(env, arr);
        }
    }

    #[test]
    fn test_direct_byte_buffer_via_vtable() {
        unsafe {
            let env = get_jni_env_ptr() as *mut JNIEnv;
            let mut backing = [1u8, 2, 3, 4, 5, 6, 7, 8];
            let buf = ((**env).NewDirectByteBuffer)(
                env,
                backing.as_mut_ptr() as *mut c_void,
                backing.len() as jlong,
            );
            assert!(!buf.is_null());
            assert_eq!(
                ((**env).GetDirectBufferAddress)(env, buf),
                backing.as_mut_ptr() as *mut c_void
            );
            assert_eq!(((**env).GetDirectBufferCapacity)(env, buf), 8);
            ((**env).DeleteLocalRef)(env, buf);
        }
    }

    #[test]
    fn test_find_class_and_register_natives() {
        unsafe {
            let env = get_jni_env_ptr() as *mut JNIEnv;
            let cls_name = CString::new("com/unity3d/player/TestNative").unwrap();
            let cls = ((**env).FindClass)(env, cls_name.as_ptr());
            assert!(!cls.is_null());

            let mname = CString::new("nativeTick").unwrap();
            let msig = CString::new("(I)Z").unwrap();
            let dummy_ptr = 0x1234_5678usize as *mut c_void;
            let method = JNINativeMethod {
                name: mname.as_ptr(),
                signature: msig.as_ptr(),
                fn_ptr: dummy_ptr,
            };
            assert_eq!(((**env).RegisterNatives)(env, cls, &method, 1), JNI_OK);
            assert_eq!(
                global_runtime().lookup_native(
                    "com/unity3d/player/TestNative",
                    "nativeTick",
                    "(I)Z"
                ),
                Some(0x1234_5678)
            );
            assert_eq!(((**env).UnregisterNatives)(env, cls), JNI_OK);
            assert_eq!(
                global_runtime().lookup_native(
                    "com/unity3d/player/TestNative",
                    "nativeTick",
                    "(I)Z"
                ),
                None
            );
            ((**env).DeleteLocalRef)(env, cls);
        }
    }

    #[test]
    fn test_exceptions_via_vtable() {
        unsafe {
            let env = get_jni_env_ptr() as *mut JNIEnv;
            ((**env).ExceptionClear)(env);
            assert_eq!(((**env).ExceptionCheck)(env), JNI_FALSE);
            assert!(((**env).ExceptionOccurred)(env).is_null());

            let cls_name = CString::new("java/lang/IllegalStateException").unwrap();
            let cls = ((**env).FindClass)(env, cls_name.as_ptr());
            let msg = CString::new("boom").unwrap();
            assert_eq!(((**env).ThrowNew)(env, cls, msg.as_ptr()), JNI_OK);

            assert_eq!(((**env).ExceptionCheck)(env), JNI_TRUE);
            let exc = ((**env).ExceptionOccurred)(env);
            assert!(!exc.is_null());
            assert_eq!(
                global_runtime()
                    .objects
                    .class_name_of(jobject_to_handle(exc))
                    .as_deref(),
                Some("java/lang/IllegalStateException")
            );

            ((**env).ExceptionClear)(env);
            assert_eq!(((**env).ExceptionCheck)(env), JNI_FALSE);
            assert!(((**env).ExceptionOccurred)(env).is_null());

            ((**env).DeleteLocalRef)(env, exc);
            ((**env).DeleteLocalRef)(env, cls);
        }
    }

    #[test]
    fn test_parse_jvalue_args() {
        unsafe {
            let args = [
                jvalue { i: 42 },
                jvalue { z: JNI_TRUE },
                jvalue { l: 0x77usize as jobject },
                jvalue { d: 3.5 },
                jvalue { l: 0x88usize as jobject },
            ];
            let parsed = parse_jvalue_args("(IZLjava/lang/String;D[[I)V", args.as_ptr());
            assert_eq!(parsed.len(), 5);
            assert_eq!(parsed[0].as_int(), 42);
            assert!(parsed[1].as_bool());
            assert_eq!(parsed[2].as_handle(), 0x77);
            assert_eq!(parsed[3].as_double(), 3.5);
            assert_eq!(parsed[4].as_handle(), 0x88);
        }
    }
}
