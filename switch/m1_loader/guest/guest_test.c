// SPDX-License-Identifier: MIT
// M1's guest: an Android AArch64 shared library (bionic ABI), built with clang for aarch64-linux-android29 without
// the NDK. Each export exercises one part of native loading on Horizon; main.c calls them and checks the results.
#include <stddef.h>
#include <stdint.h>

#define EXPORT __attribute__((visibility("default")))

// imports: bionic's libc / libm, and the host's own
size_t strlen(const char*);
int snprintf(char*, size_t, const char*, ...);
void* malloc(size_t);
void free(void*);
void* memset(void*, int, size_t);
void* memcpy(void*, const void*, size_t);
void qsort(void*, size_t, size_t, int (*)(const void*, const void*));
double pow(double, double);
int* __errno(void);
int __android_log_print(int, const char*, const char*, ...);
void host_log(const char*, ...);
extern int host_counter;
int missing_function(int); // nothing provides it: a trap stub answers

// DT_INIT_ARRAY
static int init_value;
__attribute__((constructor)) static void guest_init(void) { init_value = 0x1234; }
EXPORT int guest_init_value(void) { return init_value; }

EXPORT int guest_add(int a, int b) { return a + b; }

// an import through the PLT (JUMP_SLOT)
EXPORT int guest_strlen(const char* s) { return (int)strlen(s); }

// varargs into the host, with integer, pointer, double and 64-bit arguments
EXPORT int guest_format(char* out, int n) {
    return snprintf(out, (size_t)n, "x=%d y=%s z=%.2f w=%lld", 42, "ok", 3.14159, (long long)-7);
}

// the host's qsort calling back into guest code
static int cmp_int(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }
EXPORT void guest_sort(int* v, int n) { qsort(v, (size_t)n, sizeof *v, cmp_int); }

// floating point arguments and results through an import
EXPORT double guest_hypot(double a, double b) { return pow(a * a + b * b, 0.5); }

// -fstack-protector-strong: the canary is read from [TPIDR_EL0 + 0x28]
EXPORT int guest_canary(int n) {
    volatile char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = (char)(i * n);
    int s = 0;
    for (int i = 0; i < 64; i++) s += buf[i];
    return s;
}

// a host data object (GLOB_DAT)
EXPORT int guest_read_host_counter(void) { return host_counter; }
EXPORT void guest_bump_host_counter(void) { host_counter++; }

// tables of pointers (R_AARCH64_RELATIVE)
static int f0(int x) { return x + 1; }
static int f1(int x) { return x * 2; }
static int f2(int x) { return x * x; }
static int (*const table[])(int) = {f0, f1, f2};
static const char* const words[] = {"zero", "one", "two"};
EXPORT int guest_table(int i, int x) { return table[i](x); }
EXPORT const char* guest_word(int i) { return words[i]; }

// an import nothing provides
EXPORT int guest_call_missing(void) { return missing_function(1) + 100; }

// bionic's errno
EXPORT void guest_set_errno(int v) { *__errno() = v; }

// a host function pointer called from the guest
EXPORT double guest_call_host(double (*fn)(int, double, const char*), int a) { return fn(a, 1.5, "cb") * 2; }

// heap from the host, used by the guest
EXPORT int guest_heap(int n) {
    unsigned char* p = malloc((size_t)n);
    if (!p) return -1;
    memset(p, 3, (size_t)n);
    int s = 0;
    for (int i = 0; i < n; i++) s += p[i];
    free(p);
    return s;
}

EXPORT void guest_log(void) {
    __android_log_print(4, "guest", "hello from guest code at %p, %d %s", (void*)guest_log, 7, "seven");
    host_log("host_log from guest, init_value=0x%x", init_value);
}
