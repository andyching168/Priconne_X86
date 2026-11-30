// SPDX-License-Identifier: GPL-3.0-or-later
// M2 adapter test: the native -> HLE call adapter (gles_nx/adapter). Trampolines are called as plain C function
// pointers (AAPCS64), the way the game's code will call the GLES/EGL entry points.
// Output: stdout (nxlink) and sdmc:/switch/m2_adapter_test/log.txt. Prints PASS/FAIL per case and "M2A: n/m passed".
#include <switch.h>

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "hle_adapter.h"

static inline uint64_t tpidr_el0_read(void) {
    uint64_t v;
    asm volatile("mrs %0, tpidr_el0" : "=r"(v));
    return v;
}
static inline void tpidr_el0_write(uint64_t v) { asm volatile("msr tpidr_el0, %0" ::"r"(v)); }

#define DIR "sdmc:/switch/m2_adapter_test"

static FILE* g_log;
static Mutex g_log_lock;
static int g_pass, g_total;

static void LOG(const char* fmt, ...) {
    mutexLock(&g_log_lock);
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    fflush(stdout);
    if (g_log) {
        va_start(a, fmt);
        vfprintf(g_log, fmt, a);
        va_end(a);
        fflush(g_log);
    }
    mutexUnlock(&g_log_lock);
}

static void check(bool ok, const char* what, const char* detail_fmt, ...) {
    char detail[256] = "";
    if (detail_fmt) {
        va_list a;
        va_start(a, detail_fmt);
        vsnprintf(detail, sizeof detail, detail_fmt, a);
        va_end(a);
    }
    LOG("%s %-40s %s\n", ok ? "PASS" : "FAIL", what, detail);
    g_total++;
    if (ok) g_pass++;
}

typedef unsigned long long ull;
typedef uint64_t u64v;

// ---- 1: 0..12 integer arguments ----

#define ARG(i) ((((u64v)(i) + 1) << 40) | (0xABC0u + (unsigned)(i)))
static u64v expected_sum(unsigned n) {
    u64v s = 0;
    for (unsigned i = 0; i < n; i++) s += ARG(i) * (i + 1);
    return s;
}

// data = the argument count; returns sum(arg[i]*(i+1)); arguments 8.. are on the caller's stack at x[31]
static void int_handler(CPU* c, void* data) {
    unsigned n = (unsigned)(uintptr_t)data;
    u64v s = 0;
    for (unsigned i = 0; i < n; i++) {
        u64v a = i < 8 ? c->x[i] : ((const u64v*)(uintptr_t)c->x[31])[i - 8];
        s += a * (i + 1);
    }
    c->x[0] = ((c->x[31] & 15) == 0) ? s : ~s; // the caller's SP is 16-byte aligned at a call
}

typedef u64v U;
typedef U (*F0)(void);
typedef U (*F1)(U);
typedef U (*F2)(U, U);
typedef U (*F3)(U, U, U);
typedef U (*F4)(U, U, U, U);
typedef U (*F5)(U, U, U, U, U);
typedef U (*F6)(U, U, U, U, U, U);
typedef U (*F7)(U, U, U, U, U, U, U);
typedef U (*F8)(U, U, U, U, U, U, U, U);
typedef U (*F9)(U, U, U, U, U, U, U, U, U);
typedef U (*F10)(U, U, U, U, U, U, U, U, U, U);
typedef U (*F11)(U, U, U, U, U, U, U, U, U, U, U);
typedef U (*F12)(U, U, U, U, U, U, U, U, U, U, U, U);

static U call_int(void* f, unsigned n) {
#define A(i) ARG(i)
    switch (n) {
    case 0: return ((F0)f)();
    case 1: return ((F1)f)(A(0));
    case 2: return ((F2)f)(A(0), A(1));
    case 3: return ((F3)f)(A(0), A(1), A(2));
    case 4: return ((F4)f)(A(0), A(1), A(2), A(3));
    case 5: return ((F5)f)(A(0), A(1), A(2), A(3), A(4));
    case 6: return ((F6)f)(A(0), A(1), A(2), A(3), A(4), A(5));
    case 7: return ((F7)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6));
    case 8: return ((F8)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7));
    case 9: return ((F9)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7), A(8));
    case 10: return ((F10)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7), A(8), A(9));
    case 11: return ((F11)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7), A(8), A(9), A(10));
    default: return ((F12)f)(A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7), A(8), A(9), A(10), A(11));
    }
#undef A
}

static void test_int_args(void) {
    LOG("== 1. integer arguments\n");
    for (unsigned n = 0; n <= 12; n++) {
        void* f = hle_adapter_make(int_handler, (void*)(uintptr_t)n);
        char name[48];
        snprintf(name, sizeof name, "%u integer args", n);
        if (!f) {
            check(false, name, "no trampoline");
            continue;
        }
        U got = call_int(f, n), want = expected_sum(n);
        check(got == want, name, "got 0x%016llx want 0x%016llx", (ull)got, (ull)want);
    }
}

// ---- 2: floating arguments and results ----

// f(int a, float b, double c, long d, float e, double f, int g, float h)  -> double a+b*2+c*3+d*4+e*5+f*6+g*7+h*8
static void mixed_handler(CPU* c, void* data) {
    double r = (double)c->x[0] + hle_f(c, 0) * 2 + hle_d(c, 1) * 3 + (double)(int64_t)c->x[1] * 4 + hle_f(c, 2) * 5 +
               hle_d(c, 3) * 6 + (double)(int)c->x[2] * 7 + hle_f(c, 4) * 8;
    hle_set_d(c, r);
}
typedef double (*MixedFn)(int, float, double, long, float, double, int, float);

// 8 doubles in v0-v7 plus 10 integers (two on the stack): returns double sum(d[i]*(i+1)) and int sum into x0 check
static void wide_handler(CPU* c, void* data) {
    double s = 0;
    for (unsigned i = 0; i < 8; i++) s += hle_d(c, i) * (i + 1);
    u64v t = 0;
    for (unsigned i = 0; i < 8; i++) t += c->x[i] * (i + 1);
    t += ((const u64v*)(uintptr_t)c->x[31])[0] * 9 + ((const u64v*)(uintptr_t)c->x[31])[1] * 10;
    hle_set_d(c, s + (double)(t % 1000003));
}
typedef double (*WideFn)(U, U, U, U, U, U, U, U, double, double, double, double, double, double, double, double, U, U);

static void float_ret_handler(CPU* c, void* data) { hle_set_f(c, hle_f(c, 0) * hle_f(c, 1) + 0.25f); }
typedef float (*FloatRetFn)(float, float);

static void double_ret_handler(CPU* c, void* data) { hle_set_d(c, hle_d(c, 0) / hle_d(c, 1)); }
typedef double (*DoubleRetFn)(double, double);

// float then double then int args interleaved: float f(float, int, float, int) - ints and floats count separately
static void interleave_handler(CPU* c, void* data) {
    hle_set_f(c, hle_f(c, 0) + (float)c->x[0] * 10.f + hle_f(c, 1) * 100.f + (float)c->x[1] * 1000.f);
}
typedef float (*InterleaveFn)(float, int, float, int);

// two-register integer result (a struct of two u64 comes back in x0:x1)
typedef struct {
    u64v a, b;
} Pair;
static void pair_handler(CPU* c, void* data) {
    u64v a = c->x[0], b = c->x[1];
    c->x[0] = a + b;
    c->x[1] = a * b;
}
typedef Pair (*PairFn)(U, U);

static bool near(double a, double b) { return a == b || (a - b < 1e-9 && b - a < 1e-9); }

static void test_float_args(void) {
    LOG("== 2. floating point arguments and results\n");
    void* f = hle_adapter_make(mixed_handler, NULL);
    if (f) {
        double got = ((MixedFn)f)(3, 1.5f, 2.25, -7, 0.5f, 100.125, 11, -2.f);
        double want = 3 + 1.5f * 2 + 2.25 * 3 + (-7) * 4 + 0.5f * 5 + 100.125 * 6 + 11 * 7 + -2.f * 8;
        check(near(got, want), "mixed int/float/double args", "got %.6f want %.6f", got, want);
    } else
        check(false, "mixed int/float/double args", "no trampoline");

    f = hle_adapter_make(wide_handler, NULL);
    if (f) {
        double got = ((WideFn)f)(1, 2, 3, 4, 5, 6, 7, 8, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5, 9, 10);
        double s = 0;
        for (unsigned i = 0; i < 8; i++) s += (1.5 + i) * (i + 1);
        u64v t = 0;
        for (unsigned i = 0; i < 8; i++) t += (i + 1) * (i + 1);
        t += 9 * 9 + 10 * 10;
        double want = s + (double)(t % 1000003);
        check(near(got, want), "8 doubles + 8 ints + 2 stack ints", "got %.6f want %.6f", got, want);
    } else
        check(false, "8 doubles + 8 ints + 2 stack ints", "no trampoline");

    f = hle_adapter_make(float_ret_handler, NULL);
    if (f) {
        float got = ((FloatRetFn)f)(3.5f, -2.f);
        check(got == 3.5f * -2.f + 0.25f, "float return", "got %f", (double)got);
    } else
        check(false, "float return", "no trampoline");

    f = hle_adapter_make(double_ret_handler, NULL);
    if (f) {
        double got = ((DoubleRetFn)f)(1.0, 3.0);
        check(got == 1.0 / 3.0, "double return", "got %.17g", got);
    } else
        check(false, "double return", "no trampoline");

    f = hle_adapter_make(interleave_handler, NULL);
    if (f) {
        float got = ((InterleaveFn)f)(1.f, 2, 3.f, 4);
        check(got == 1.f + 20.f + 300.f + 4000.f, "float/int interleaved", "got %f", (double)got);
    } else
        check(false, "float/int interleaved", "no trampoline");

    f = hle_adapter_make(pair_handler, NULL);
    if (f) {
        Pair p = ((PairFn)f)(0x100000003ull, 7);
        check(p.a == 0x100000003ull + 7 && p.b == 0x100000003ull * 7, "x0:x1 result", "got 0x%llx 0x%llx",
              (ull)p.a, (ull)p.b);
    } else
        check(false, "x0:x1 result", "no trampoline");
}

// ---- 3: pointers, memory, and the other CPU fields ----

static void ptr_handler(CPU* c, void* data) {
    // size_t fill(char* dst, const char* src, size_t n, int* out): copies src reversed into dst, *out = strlen
    char* dst = (char*)(uintptr_t)c->x[0];
    const char* src = (const char*)(uintptr_t)c->x[1];
    size_t n = c->x[2];
    int* out = (int*)(uintptr_t)c->x[3];
    size_t len = strlen(src);
    for (size_t i = 0; i < len && i < n; i++) dst[i] = src[len - 1 - i];
    dst[len < n ? len : n - 1] = 0;
    *out = (int)len;
    c->x[0] = (uint64_t)(uintptr_t)dst;
}
typedef char* (*PtrFn)(char*, const char*, size_t, int*);

static uint64_t g_seen_tpidr, g_seen_x8, g_seen_mem, g_seen_pc, g_seen_v31;
static void field_handler(CPU* c, void* data) {
    g_seen_tpidr = c->tpidr;
    g_seen_x8 = c->x[8];
    g_seen_mem = (uint64_t)(uintptr_t)c->mem;
    g_seen_pc = c->pc;
    g_seen_v31 = c->v[31].d[0] | c->v[31].d[1] | c->v[9].d[0];
}
typedef void (*VoidFn)(void);

static void test_pointers(void) {
    LOG("== 3. pointers and CPU fields\n");
    void* f = hle_adapter_make(ptr_handler, NULL);
    if (f) {
        char buf[32];
        int len = -1;
        char* r = ((PtrFn)f)(buf, "hello switch", sizeof buf, &len);
        check(r == buf && len == 12 && strcmp(buf, "hctiws olleh") == 0, "pointer args and result", "'%s' len %d",
              buf, len);
    } else
        check(false, "pointer args and result", "no trampoline");

    f = hle_adapter_make(field_handler, NULL);
    if (f) {
        u64v mark = 0x7E57C0DE12345678ull;
        u64v tp = tpidr_el0_read();
        register u64v x8v asm("x8") = mark;
        asm volatile("blr %[fn]"
                     : "+r"(x8v)
                     : [fn] "r"(f)
                     : "x0", "x9", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x10", "x11", "x12", "x13", "x14", "x15", "x16",
                       "x17", "x30", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "v19", "v20",
                       "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31", "memory", "cc");
        check(g_seen_tpidr == tp && g_seen_x8 == mark, "tpidr and x8 delivered", "tpidr %llx/%llx x8 %llx",
              (ull)g_seen_tpidr, (ull)tp, (ull)g_seen_x8);
        check(g_seen_mem == 0 && g_seen_pc == 0 && g_seen_v31 == 0, "other CPU fields zero", "mem %llx pc %llx",
              (ull)g_seen_mem, (ull)g_seen_pc);
    } else
        check(false, "tpidr and x8 delivered", "no trampoline");
}

// ---- 4: callee-saved registers survive a call ----

static void clobber_handler(CPU* c, void* data) {
    // a C function the compiler may use callee-saved registers in; scribble over the CPU's own registers too
    for (int i = 0; i < 8; i++) c->x[i] ^= 0x5555;
    c->x[0] = 42;
}

void m2a_callee_saved_check(void* fn, u64v out[20]);
static void test_callee_saved(void) {
    LOG("== 4. callee-saved registers\n");
    void* f = hle_adapter_make(clobber_handler, NULL);
    if (!f) {
        check(false, "callee-saved registers", "no trampoline");
        return;
    }
    u64v out[20];
    m2a_callee_saved_check(f, out);
    int bad = 0;
    for (int i = 0; i < 10; i++) bad += out[i] != (u64v)(0x1913 + 0x101 * i);
    for (int i = 0; i < 8; i++) bad += out[10 + i] != (u64v)(0xd8 + i);
    check(bad == 0, "callee-saved x19-x28 and d8-d15", "%d changed", bad);
    check(out[18] == 0 && out[19] == 0, "sp and frame pointer restored", "sp diff %llx fp diff %llx",
          (ull)out[18], (ull)out[19]);
}

// ---- 5: threads ----

typedef struct {
    int id, core;
    void* tramp_int;   // 12 integer args
    void* tramp_fp;    // double result from mixed args
    unsigned iterations;
    unsigned errors;
    u64v tpidr_value;
    atomic_uint tpidr_bad;
} ThreadJob;

static void tid_handler(CPU* c, void* data) {
    // data = the job: checks the thread's TPIDR_EL0 arrived, then sums 12 args with the job id folded in
    ThreadJob* j = data;
    u64v s = 0;
    for (unsigned i = 0; i < 12; i++) s += (i < 8 ? c->x[i] : ((const u64v*)(uintptr_t)c->x[31])[i - 8]) * (i + 1);
    if (c->tpidr != j->tpidr_value) atomic_fetch_add(&j->tpidr_bad, 1);
    c->x[0] = s + (u64v)j->id;
}
static void tfp_handler(CPU* c, void* data) {
    ThreadJob* j = data;
    hle_set_d(c, hle_d(c, 0) * (j->id + 1) + hle_f(c, 1) + (double)c->x[0]);
}

static void thread_main(void* arg) {
    ThreadJob* j = arg;
    tpidr_el0_write(j->tpidr_value);
    for (unsigned it = 0; it < j->iterations; it++) {
        U k = ARG(it & 7);
        U got = ((F12)j->tramp_int)(k + 1, k + 2, k + 3, k + 4, k + 5, k + 6, k + 7, k + 8, k + 9, k + 10, k + 11,
                                    k + 12);
        U want = (U)j->id;
        for (unsigned i = 0; i < 12; i++) want += (k + i + 1) * (i + 1);
        if (got != want) j->errors++;
        double d = (double)(it & 255) + 0.5;
        double r = ((double (*)(double, float, U))j->tramp_fp)(d, 1.25f, it);
        if (r != d * (j->id + 1) + 1.25 + (double)it) j->errors++;
        if ((it % 7) == 0) svcSleepThread(0); // yield: lets the others interleave in the middle of the sequence
    }
}

static void test_threads(void) {
    LOG("== 5. concurrent calls from several threads\n");
    enum { N = 6, ITER = 20000 };
    static ThreadJob jobs[N];
    Thread th[N];
    for (int i = 0; i < N; i++) {
        jobs[i].id = i + 1;
        jobs[i].core = i % 3;
        jobs[i].iterations = ITER;
        jobs[i].tpidr_value = 0x7A7A000000000000ull | ((u64v)i << 32) | 0xBEEF;
        jobs[i].tramp_int = hle_adapter_make(tid_handler, &jobs[i]);
        jobs[i].tramp_fp = hle_adapter_make(tfp_handler, &jobs[i]);
        if (!jobs[i].tramp_int || !jobs[i].tramp_fp) {
            check(false, "thread setup", "no trampoline");
            return;
        }
    }
    int started = 0;
    for (int i = 0; i < N; i++) {
        Result rc = threadCreate(&th[i], thread_main, &jobs[i], NULL, 0x20000, 0x2C, jobs[i].core);
        if (R_FAILED(rc)) {
            check(false, "threadCreate", "0x%x", rc);
            break;
        }
        started++;
    }
    for (int i = 0; i < started; i++) threadStart(&th[i]);
    for (int i = 0; i < started; i++) {
        threadWaitForExit(&th[i]);
        threadClose(&th[i]);
    }
    unsigned errors = 0, tp = 0;
    for (int i = 0; i < started; i++) {
        errors += jobs[i].errors;
        tp += atomic_load(&jobs[i].tpidr_bad);
    }
    check(started == N && errors == 0, "results correct under concurrency", "%d threads x %d iterations, %u errors",
          started, ITER, errors);
    check(started == N && tp == 0, "TPIDR_EL0 seen per thread", "%u mismatches", tp);
}

// ---- 6: concurrent allocation, slot identity, exhaustion ----

static void id_handler(CPU* c, void* data) { c->x[0] = (u64v)(uintptr_t)data; }

enum { PER_THREAD = 64, ALLOC_THREADS = 4 };
static void* g_alloc[ALLOC_THREADS][PER_THREAD];
static void alloc_main(void* arg) {
    int t = (int)(uintptr_t)arg;
    for (int i = 0; i < PER_THREAD; i++) {
        g_alloc[t][i] = hle_adapter_make(id_handler, (void*)(uintptr_t)(0x10000 * (t + 1) + i));
        if ((i & 15) == 0) svcSleepThread(0);
    }
}

static int cmp_ptr(const void* a, const void* b) {
    void* x = *(void* const*)a;
    void* y = *(void* const*)b;
    return x < y ? -1 : x > y;
}

static void test_allocation(void) {
    LOG("== 6. allocation\n");
    unsigned before = hle_adapter_used();
    Thread th[ALLOC_THREADS];
    int started = 0;
    for (int i = 0; i < ALLOC_THREADS; i++) {
        if (R_FAILED(threadCreate(&th[i], alloc_main, (void*)(uintptr_t)i, NULL, 0x10000, 0x2C, i % 3))) break;
        started++;
    }
    for (int i = 0; i < started; i++) threadStart(&th[i]);
    for (int i = 0; i < started; i++) {
        threadWaitForExit(&th[i]);
        threadClose(&th[i]);
    }
    bool ok = started == ALLOC_THREADS;
    void* all[ALLOC_THREADS * PER_THREAD];
    int n = 0;
    for (int t = 0; t < ALLOC_THREADS; t++)
        for (int i = 0; i < PER_THREAD; i++) {
            if (!g_alloc[t][i]) ok = false;
            all[n++] = g_alloc[t][i];
        }
    qsort(all, n, sizeof all[0], cmp_ptr);
    int dup = 0;
    for (int i = 1; i < n; i++) dup += all[i] == all[i - 1];
    check(ok && dup == 0 && hle_adapter_used() - before == (unsigned)n, "concurrent make: distinct, counted",
          "%d made, %d duplicates, used +%u", n, dup, hle_adapter_used() - before);
    int wrong = 0;
    for (int t = 0; t < ALLOC_THREADS; t++)
        for (int i = 0; i < PER_THREAD; i++)
            if (g_alloc[t][i] && ((U(*)(void))g_alloc[t][i])() != (U)(0x10000 * (t + 1) + i)) wrong++;
    check(wrong == 0, "each trampoline runs its own slot", "%d wrong", wrong);

    // exhaust the pool; every trampoline still maps to its own slot (first, last, and all in between)
    unsigned cap = hle_adapter_capacity();
    static void* tramps[4096];
    unsigned have = 0;
    for (;;) {
        void* f = hle_adapter_make(id_handler, (void*)(uintptr_t)(0x900000 + hle_adapter_used()));
        if (!f) break;
        if (have < 4096) tramps[have++] = f;
    }
    check(hle_adapter_used() == cap && cap >= 2048, "pool exhausted", "capacity %u, used %u", cap, hle_adapter_used());
    check(hle_adapter_make(id_handler, NULL) == NULL && hle_adapter_make(id_handler, NULL) == NULL,
          "make returns NULL when exhausted", NULL);
    check(hle_adapter_used() == cap, "used stays at capacity", "%u", hle_adapter_used());
    wrong = 0;
    for (unsigned i = 0; i < have; i++) {
        unsigned slot = cap - (unsigned)(have) + i; // the last `have` slots, in order
        if (((U(*)(void))tramps[i])() != (U)(0x900000 + slot)) wrong++;
    }
    check(wrong == 0 && have > 0, "slot identity across the pool", "%u checked, %d wrong", have, wrong);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    mutexInit(&g_log_lock);
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    mkdir(DIR, 0777);
    g_log = fopen(DIR "/log.txt", "w");
    LOG("m2_adapter_test, nxlink %s, pool %u\n", nxlink >= 0 ? "on" : "off", hle_adapter_capacity());

    test_int_args();
    test_float_args();
    test_pointers();
    test_callee_saved();
    test_threads();
    test_allocation(); // last: it uses up the pool

    LOG("M2A: %d/%d passed\n", g_pass, g_total);
    if (g_log) fclose(g_log);
    socketExit();
    return 0;
}
