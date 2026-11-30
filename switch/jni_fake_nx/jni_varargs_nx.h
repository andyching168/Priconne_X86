// SPDX-License-Identifier: MIT
// Native AArch64 variadic (...) and va_list (V) JNIEnv/JavaVM wrapper for jni_fake on Switch.
#pragma once

#include "jni_abi.h"

// Wrap jni_fake's raw JavaVM* and JNIEnv* so all variadic (...) and va_list (V)
// JNI calls unpack their AArch64 arguments into jvalue[] and forward to *A.
void    jni_fake_nx_wrap_init(void);
JavaVM* jni_fake_nx_get_vm(void);
JNIEnv* jni_fake_nx_get_env(void);
