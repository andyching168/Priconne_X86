// SPDX-License-Identifier: MIT
// The host symbols M1's guest binds to. newlib's functions go in as they are where bionic's AArch64 ABI agrees
// with them (same AAPCS64 calls, va_list and LP64 layouts; bionic's __errno and newlib's are both int* (void)).
// Functions whose types differ (FILE*, pthread_*, stat, ...) wait for ScarletNX's HLE in M1b.
#include <switch.h>

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "so_loader.h"

void m1_log(const char* fmt, ...);

int host_counter; // a data object the guest imports (GLOB_DAT)

static void shim_host_log(const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    m1_log("[guest] %s\n", buf);
}

static int shim_android_log_print(int prio, const char* tag, const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    m1_log("[logcat %d %s] %s\n", prio, tag ? tag : "", buf);
    return 1;
}

static void shim_stack_chk_fail(void) {
    m1_log("FATAL: __stack_chk_fail (guest stack canary mismatch)\n");
    abort();
}

static void shim_abort(void) {
    m1_log("FATAL: guest called abort()\n");
    abort();
}

#define S(name) {#name, (void*)(name)}
const SoSymbol g_host_symbols[] = {
    // string.h
    S(strlen), S(strcmp), S(strncmp), S(strcpy), S(strncpy), S(strchr), S(strrchr), S(strstr), S(strdup),
    S(memcpy), S(memmove), S(memset), S(memcmp), S(memchr),
    // stdlib.h
    S(malloc), S(free), S(calloc), S(realloc), S(qsort), S(strtol), S(strtoul), S(atoi), S(abs),
    // stdio.h, the parts with no FILE*
    S(snprintf), S(vsnprintf), S(sprintf),
    // math.h
    S(sqrt), S(sin), S(cos), S(pow), S(floor), S(ceil), S(fabs), S(exp), S(log), S(sqrtf), S(sinf), S(cosf),
    // bionic
    {"__errno", (void*)__errno},
    {"__stack_chk_fail", (void*)shim_stack_chk_fail},
    {"abort", (void*)shim_abort},
    {"__android_log_print", (void*)shim_android_log_print},
    // the test's own
    {"host_log", (void*)shim_host_log},
    {"host_counter", (void*)&host_counter},
};
const size_t g_host_symbol_count = sizeof g_host_symbols / sizeof *g_host_symbols;
