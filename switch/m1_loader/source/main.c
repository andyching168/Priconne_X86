// SPDX-License-Identifier: MIT
// M1: native loading of Android AArch64 libraries on Horizon (docs/SWITCH_HOMEBREW_FEASIBILITY.md).
//
// 1. TPIDR_EL0 survives context switches, on every core (bionic's TLS lives behind it).
// 2. libguest.so (embedded; guest/guest_test.c) loads, relocates, runs its constructor, and each export works:
//    PLT imports, varargs, floats, callbacks both ways, host data, pointer tables, errno, the stack canary,
//    and a trap stub for an import nothing provides. Also from a second thread.
// 3. If sdmc:/switch/m1_loader/libs/ holds the game's libraries, each is loaded without running it, and its
//    unresolved imports are written to sdmc:/switch/m1_loader/unresolved_<lib>.txt.
//
// The program exits by itself; the log goes to stdout (nxlink) and sdmc:/switch/m1_loader/log.txt.
#include <switch.h>

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "bionic.h"
#include "bionic_tls.h"
#include "libguest_so.h"
#include "so_loader.h"

extern const SoSymbol g_test_symbols[];
extern const size_t g_test_symbol_count;
extern int host_counter;

#define DIR "sdmc:/switch/m1_loader"

// ---- logging ----

static FILE* g_log;
static Mutex g_log_lock;
static int g_pass, g_fail;

void m1_log(const char* fmt, ...) {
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
#define LOG(...) m1_log(__VA_ARGS__)

static void check(bool ok, const char* what, const char* detail_fmt, ...) {
    char detail[256] = "";
    if (detail_fmt) {
        va_list a;
        va_start(a, detail_fmt);
        vsnprintf(detail, sizeof detail, detail_fmt, a);
        va_end(a);
    }
    LOG("  %s %-34s %s\n", ok ? "PASS" : "FAIL", what, detail);
    if (ok)
        g_pass++;
    else
        g_fail++;
}

static u64 now_us(void) { return armTicksToNs(armGetSystemTick()) / 1000; }

// ---- 1: TPIDR_EL0 across context switches ----

typedef struct {
    int core;
    uint64_t value;
    int iterations;
    int mismatches;
    uint64_t seen;
} TpidrJob;

static void tpidr_worker(void* arg) {
    TpidrJob* j = arg;
    tpidr_el0_write(j->value);
    for (int i = 0; i < j->iterations; i++) {
        // yield (0), yield to any core (-1), or sleep: every way the kernel takes the core away
        s64 how = (i % 3 == 0) ? 0 : (i % 3 == 1) ? -1 : 50000;
        svcSleepThread(how);
        uint64_t v = tpidr_el0_read();
        if (v != j->value) {
            j->mismatches++;
            j->seen = v;
            tpidr_el0_write(j->value);
        }
    }
}

static void test_tpidr(void) {
    LOG("== 1. TPIDR_EL0 across context switches\n");
    enum { N = 6 };
    Thread th[N];
    TpidrJob jobs[N];
    for (int i = 0; i < N; i++) {
        jobs[i] = (TpidrJob){.core = i % 3, .value = 0x5A5A000000000000ull | ((uint64_t)i << 32) | 0xC0DE,
                             .iterations = 3000};
        Result rc = threadCreate(&th[i], tpidr_worker, &jobs[i], NULL, 0x10000, 0x2C, jobs[i].core);
        if (R_FAILED(rc)) {
            check(false, "threadCreate", "core %d: 0x%x", jobs[i].core, rc);
            return;
        }
    }
    u64 t0 = now_us();
    for (int i = 0; i < N; i++) threadStart(&th[i]);
    for (int i = 0; i < N; i++) {
        threadWaitForExit(&th[i]);
        threadClose(&th[i]);
    }
    int bad = 0;
    for (int i = 0; i < N; i++) {
        if (jobs[i].mismatches)
            LOG("  thread %d (core %d): %d mismatches, last saw 0x%016llx\n", i, jobs[i].core, jobs[i].mismatches,
                (unsigned long long)jobs[i].seen);
        bad += jobs[i].mismatches;
    }
    check(bad == 0, "TPIDR_EL0 preserved", "%d threads x %d switches on cores 0-2, %llu ms, %d lost", N,
          jobs[0].iterations, (unsigned long long)(now_us() - t0) / 1000, bad);
}

// ---- 2: libguest.so ----

static double host_callback(int a, double d, const char* s) { return a + d + (double)strlen(s); }

typedef struct {
    int (*canary)(int);
    int result;
} CanaryJob;

static void canary_worker(void* arg) {
    CanaryJob* j = arg;
    bionic_tls_install();
    j->result = j->canary(3);
}

#define SYM(type, name)                                     \
    __typeof__(type) name = (__typeof__(type))so_sym(m, #name); \
    if (!name) {                                            \
        check(false, "export " #name, "not found");         \
        goto out;                                           \
    }

static void test_bionic(SoModule* m);

static void test_guest(void) {
    LOG("== 2. libguest.so (embedded, %u bytes)\n", libguest_so_size);
    uint64_t* tp = bionic_tls_install();
    check(tp && tpidr_el0_read() == (uint64_t)(uintptr_t)tp && tp[BIONIC_TLS_SLOT_STACK_GUARD] == bionic_stack_guard(),
          "bionic TLS installed", "tp=%p guard=0x%016llx", tp, (unsigned long long)bionic_stack_guard());

    u64 t0 = now_us();
    SoModule* m = so_load_memory("libguest.so", libguest_so, libguest_so_size, true);
    check(m != NULL, "load + relocate + map", "%llu us", (unsigned long long)(now_us() - t0));
    if (!m) return;
    const SoInfo* info = so_info(m);
    check(info->unresolved == 1 && !strcmp(so_unresolved_name(m, 0), "missing_function"), "imports resolved",
          "%u host, %u unresolved (%s)", info->from_host, info->unresolved,
          info->unresolved ? so_unresolved_name(m, 0) : "-");

    SYM(int (*)(void), guest_init_value);
    SYM(int (*)(int, int), guest_add);
    SYM(int (*)(const char*), guest_strlen);
    SYM(int (*)(char*, int), guest_format);
    SYM(void (*)(int*, int), guest_sort);
    SYM(double (*)(double, double), guest_hypot);
    SYM(int (*)(int), guest_canary);
    SYM(int (*)(void), guest_read_host_counter);
    SYM(void (*)(void), guest_bump_host_counter);
    SYM(int (*)(int, int), guest_table);
    SYM(const char* (*)(int), guest_word);
    SYM(int (*)(void), guest_call_missing);
    SYM(void (*)(int), guest_set_errno);
    SYM(double (*)(double (*)(int, double, const char*), int), guest_call_host);
    SYM(int (*)(int), guest_heap);
    SYM(void (*)(void), guest_log);

    check(guest_init_value() == 0x1234, "DT_INIT_ARRAY constructor ran", "0x%x", guest_init_value());
    check(guest_add(2, 3) == 5, "plain call", "%d", guest_add(2, 3));
    check(guest_strlen("hello, switch") == 13, "PLT import (strlen)", "%d", guest_strlen("hello, switch"));

    char buf[64] = "";
    int n = guest_format(buf, sizeof buf);
    check(!strcmp(buf, "x=42 y=ok z=3.14 w=-7"), "varargs import (snprintf)", "\"%s\" (%d)", buf, n);

    int v[8] = {5, -3, 9, 0, 2, 2, -8, 7};
    guest_sort(v, 8);
    bool sorted = true;
    for (int i = 1; i < 8; i++) sorted &= v[i - 1] <= v[i];
    check(sorted, "host qsort -> guest comparator", "%d %d %d .. %d", v[0], v[1], v[2], v[7]);

    double h = guest_hypot(3.0, 4.0);
    check(fabs(h - 5.0) < 1e-12, "double args/result (pow)", "%.15f", h);

    int expect = 0;
    for (int i = 0; i < 64; i++) expect += (unsigned char)(i * 5); // AArch64 char is unsigned
    check(guest_canary(5) == expect, "stack protector via TPIDR_EL0", "%d", guest_canary(5));

    host_counter = 77;
    check(guest_read_host_counter() == 77, "host data import (GLOB_DAT)", "%d", guest_read_host_counter());
    guest_bump_host_counter();
    check(host_counter == 78, "guest writes host data", "%d", host_counter);

    check(guest_table(0, 5) == 6 && guest_table(1, 5) == 10 && guest_table(2, 5) == 25,
          "RELATIVE function table", "%d %d %d", guest_table(0, 5), guest_table(1, 5), guest_table(2, 5));
    check(!strcmp(guest_word(2), "two"), "RELATIVE string table", "\"%s\"", guest_word(2));

    uint32_t hits = so_trap_hits();
    int r = guest_call_missing();
    check(r == 100 && so_trap_hits() == hits + 1, "trap stub for missing import", "returned %d", r);

    guest_set_errno(110);
    check(*bionic_errno_slot() == 110, "guest errno is its own (Linux numbers)", "%d", *bionic_errno_slot());

    double cb = guest_call_host(host_callback, 4);
    check(fabs(cb - 15.0) < 1e-12, "guest -> host function pointer", "%.3f", cb);

    check(guest_heap(1000) == 3000, "host malloc from guest", "%d", guest_heap(1000));

    guest_log();

    CanaryJob job = {.canary = guest_canary};
    Thread t;
    if (R_SUCCEEDED(threadCreate(&t, canary_worker, &job, NULL, 0x10000, 0x2C, 1))) {
        threadStart(&t);
        threadWaitForExit(&t);
        threadClose(&t);
    }
    int expect3 = 0;
    for (int i = 0; i < 64; i++) expect3 += (unsigned char)(i * 3);
    check(job.result == expect3, "guest code on a second thread", "%d", job.result);

    test_bionic(m);

out:
    so_unload(m);
    LOG("  unloaded libguest.so\n");
}

// ---- 2b: the bionic layer, through the guest ----

static void test_bionic(SoModule* m) {
    LOG("== 2b. the bionic layer (switch/bionic)\n");
    static const char* const simple[] = {"guest_threads", "guest_recursive", "guest_sem", "guest_tids",
                                         "guest_files", "guest_streams", "guest_mmap", "guest_dl",
                                         "guest_system", "guest_rand", "guest_futex", "guest_setjmp",
                                         "guest_proc"};
    for (size_t i = 0; i < sizeof simple / sizeof *simple; i++) {
        int (*fn)(void) = (int (*)(void))so_sym(m, simple[i]);
        if (!fn) {
            check(false, simple[i], "not exported");
            continue;
        }
        u64 t0 = now_us();
        int r = fn();
        check(r == 0, simple[i], r ? "failed at step %d" : "%llu us", r ? (unsigned long long)r : now_us() - t0);
    }
    int (*cond)(int*) = (int (*)(int*))so_sym(m, "guest_cond_timeout");
    int ms = 0, rc = cond ? cond(&ms) : -1;
    check(rc == 110 && ms >= 40 && ms < 500, "guest_cond_timeout", "returned %d after %d ms", rc, ms);
    int (*tm)(int*) = (int (*)(int*))so_sym(m, "guest_time");
    ms = 0;
    rc = tm ? tm(&ms) : -1;
    check(rc == 0 && ms >= 18 && ms < 200, "guest_time", "step %d, usleep(20 ms) took %d ms", rc, ms);
}

// ---- 3: the game's libraries, load only ----

static void test_real_libs(void) {
    static const char* const libs[] = {"libmain.so", "libunity.so", "libil2cpp.so", "libcri_ware_unity.so",
                                       "libnative.so", "libsigner.so", "libunienc_c.so"};
    LOG("== 3. game libraries in " DIR "/libs (load only, nothing runs)\n");
    SoModule* loaded[sizeof libs / sizeof *libs] = {0};
    int found = 0;
    for (size_t i = 0; i < sizeof libs / sizeof *libs; i++) {
        char path[256];
        snprintf(path, sizeof path, DIR "/libs/%s", libs[i]);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        found++;
        u64 t0 = now_us();
        loaded[i] = so_load_file(libs[i], path, false);
        u64 dt = now_us() - t0;
        if (!loaded[i]) {
            check(false, libs[i], "failed to load (%lld bytes)", (long long)st.st_size);
            continue;
        }
        const SoInfo* info = so_info(loaded[i]);
        check(true, libs[i], "%lld MiB in %llu ms (read+map %llu ms), %u relocs, %u imports: %u host, %u modules, "
                             "%u weak, %u unresolved",
              (long long)st.st_size >> 20, (unsigned long long)dt / 1000,
              (unsigned long long)info->load_us / 1000, info->relocs, info->imports, info->from_host,
              info->from_module, info->weak_null, info->unresolved);
        char out[256];
        snprintf(out, sizeof out, DIR "/unresolved_%s.txt", libs[i]);
        FILE* f = fopen(out, "w");
        if (f) {
            for (uint32_t k = 0; k < so_unresolved_count(loaded[i]); k++)
                fprintf(f, "%s\n", so_unresolved_name(loaded[i], k));
            fclose(f);
        }
    }
    if (!found) LOG("  (none found: copy work/apk_arm64/lib/arm64-v8a/*.so there to try them)\n");
    for (size_t i = sizeof libs / sizeof *libs; i-- > 0;) so_unload(loaded[i]);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    mutexInit(&g_log_lock);
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    mkdir(DIR, 0777);
    g_log = fopen(DIR "/log.txt", "w");
    LOG("m1_loader (Priconne_X86 M1), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    AppletType type = appletGetAppletType();
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LOG("applet type %d, memory %llu/%llu MiB, own process handle 0x%x\n", type, (unsigned long long)(used >> 20),
        (unsigned long long)(total >> 20), envGetOwnProcessHandle());

    so_set_log(m1_log);
    static const BionicConfig config = {
        .root = DIR "/root",
        .lib_dir = DIR "/libs",
        .package = "tw.sonet.princessconnect",
        .log = m1_log,
    };
    mkdir(DIR "/root", 0777);
    bionic_init(&config);
    // the layer's symbols, then the test's own
    size_t nb;
    const SoSymbol* bs = bionic_symbols(&nb);
    static SoSymbol* all;
    all = malloc((nb + g_test_symbol_count) * sizeof *all);
    memcpy(all, bs, nb * sizeof *all);
    memcpy(all + nb, g_test_symbols, g_test_symbol_count * sizeof *all);
    so_set_host_symbols(all, nb + g_test_symbol_count);
    LOG("bionic layer: %zu symbols\n", nb);

    test_tpidr();
    test_guest();
    test_real_libs();

    LOG("== result: %s (%d passed, %d failed)\n", g_fail ? "FAILED" : "ALL PASS", g_pass, g_fail);
    if (g_log) fclose(g_log);
    socketExit();
    return 0;
}
