// SPDX-License-Identifier: MIT
// A sampling profiler and per-second counters for finding where loading time goes. Off unless
// sdmc:/switch/m4_unity/prof exists at startup or m4 gets --prof (nxlink --args --prof); when off it costs one predictable branch per counted call.
//
// Output goes to fd 1 (nxlink) with write(2), never stdio: a thread paused for a sample may hold stdout's lock.
//   M <name> <base> <size>              a loaded module (repeated when the set changes)
//   T <tid> <name>                      a thread's name, when first seen or renamed
//   W <ms> <counters...>                one line per second when anything happened (see report())
//   D <ms> | open a <calls> <ms> | ...  open/stat time by folder under files/ (a v s b m manifest other)
//   P <ms> <tid> <idle> <pc> <ret>...   one sample: idle = 1 when the thread sits in a supervisor call
// Addresses are absolute: subtract a module's M base, then symbolize nro offsets with m4_unity.elf
// (llvm-addr2line) and libil2cpp offsets with an Il2CppDumper script.json.
#include "bionic_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

bool g_bionic_prof;
BionicProfCounter g_bionic_prof_fs[BPROF_FS_KINDS];
uint64_t g_bionic_prof_stw_count, g_bionic_prof_stw_ns;
BionicProfCounter g_bionic_prof_dir[2][BPROF_DIRS];

enum { SAMPLE_NS = 5000000, REPORT_NS = 1000000000, MAX_FRAMES = 6, OUT_CAP = 64 * 1024 };

static Thread g_prof_thread;
static char g_out[OUT_CAP];
static size_t g_out_len;
static uint64_t g_frames, g_frame_ns, g_frame_max_ns, g_frames_slow; // written by the main thread only
static Mutex g_frame_lock;

static void out_flush(void) {
    size_t off = 0;
    while (off < g_out_len) {
        ssize_t w = write(1, g_out + off, g_out_len - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    g_out_len = 0;
}

static void out(const char* fmt, ...) {
    if (g_out_len > OUT_CAP - 512) out_flush();
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(g_out + g_out_len, OUT_CAP - g_out_len, fmt, a);
    va_end(a);
    if (n > 0) g_out_len += (size_t)n < OUT_CAP - g_out_len ? (size_t)n : OUT_CAP - g_out_len - 1;
}

static uint64_t now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

void bionic_prof_frame(uint64_t render_ns) {
    if (!g_bionic_prof) return;
    mutexLock(&g_frame_lock);
    g_frames++;
    g_frame_ns += render_ns;
    if (render_ns > g_frame_max_ns) g_frame_max_ns = render_ns;
    if (render_ns > 50000000ull) g_frames_slow++;
    mutexUnlock(&g_frame_lock);
}

static int mod_count(SoModule* m, void* ctx) { (void)m; (*(int*)ctx)++; return 0; }
static int mod_print(SoModule* m, void* ctx) {
    (void)ctx;
    const SoInfo* i = so_info(m);
    out("M %s %llx %llx\n", so_name(m), (unsigned long long)i->base, (unsigned long long)i->span);
    return 0;
}

static void report(uint64_t ms) {
    static uint64_t last_fs[BPROF_FS_KINDS][3], last_stw_n, last_stw_ns;
    static const char* const kind[BPROF_FS_KINDS] = {"open", "stat", "read", "opendir", "readdir", "write"};
    uint64_t d[BPROF_FS_KINDS][3];
    bool busy = false;
    for (int k = 0; k < BPROF_FS_KINDS; k++) {
        uint64_t c[3] = {__atomic_load_n(&g_bionic_prof_fs[k].calls, __ATOMIC_RELAXED),
                         __atomic_load_n(&g_bionic_prof_fs[k].ns, __ATOMIC_RELAXED),
                         __atomic_load_n(&g_bionic_prof_fs[k].bytes, __ATOMIC_RELAXED)};
        for (int j = 0; j < 3; j++) {
            d[k][j] = c[j] - last_fs[k][j];
            last_fs[k][j] = c[j];
        }
        busy |= d[k][0] != 0;
    }
    uint64_t stw_n = __atomic_load_n(&g_bionic_prof_stw_count, __ATOMIC_RELAXED) - last_stw_n;
    uint64_t stw_ns = __atomic_load_n(&g_bionic_prof_stw_ns, __ATOMIC_RELAXED) - last_stw_ns;
    last_stw_n += stw_n;
    last_stw_ns += stw_ns;
    mutexLock(&g_frame_lock);
    uint64_t fr = g_frames, fns = g_frame_ns, fmax = g_frame_max_ns, slow = g_frames_slow;
    g_frames = g_frame_ns = g_frame_max_ns = g_frames_slow = 0;
    mutexUnlock(&g_frame_lock);
    busy |= stw_n || slow || fmax > 34000000ull;
    if (!busy) return;
    out("W %llu frames %llu avg %.1f max %.1f slow %llu | gc %llu %.1fms", (unsigned long long)ms,
        (unsigned long long)fr, fr ? (double)fns / fr / 1e6 : 0.0, (double)fmax / 1e6, (unsigned long long)slow,
        (unsigned long long)stw_n, (double)stw_ns / 1e6);
    for (int k = 0; k < BPROF_FS_KINDS; k++)
        if (d[k][0])
            out(" | %s %llu %.1fms %lluK", kind[k], (unsigned long long)d[k][0], (double)d[k][1] / 1e6,
                (unsigned long long)(d[k][2] / 1024));
    out("\n");
    // open/stat by folder: "D <ms> | open a 12 437.5ms | ..." (calls, time)
    static uint64_t last_dir[2][BPROF_DIRS][2];
    static const char* const dname[BPROF_DIRS] = {"a", "v", "s", "b", "m", "manifest", "other"};
    bool any = false;
    for (int w = 0; w < 2; w++)
        for (int k = 0; k < BPROF_DIRS; k++) {
            uint64_t c = __atomic_load_n(&g_bionic_prof_dir[w][k].calls, __ATOMIC_RELAXED);
            uint64_t ns = __atomic_load_n(&g_bionic_prof_dir[w][k].ns, __ATOMIC_RELAXED);
            if (c == last_dir[w][k][0]) continue;
            if (!any) out("D %llu", (unsigned long long)ms);
            any = true;
            out(" | %s %s %llu %.1fms", w ? "stat" : "open", dname[k], (unsigned long long)(c - last_dir[w][k][0]),
                (double)(ns - last_dir[w][k][1]) / 1e6);
            last_dir[w][k][0] = c;
            last_dir[w][k][1] = ns;
        }
    if (any) out("\n");
}

static uint64_t g_nro_base, g_nro_size;

// whether pc - 4 is in code we know is mapped (a loaded module or the nro), so reading it cannot fault
static bool code_readable(uint64_t pc) {
    if (pc < 4) return false;
    if (pc - 4 >= g_nro_base && pc - g_nro_base <= g_nro_size) return true;
    return so_containing((const void*)(uintptr_t)(pc - 4)) != NULL;
}

static void sample_all(uint64_t ms) {
    Handle me = threadGetCurHandle();
    BThread* head = bthread_list_trylock();
    if (head == (BThread*)1) return; // a thread is being created or reaped: skip this round
    for (BThread* t = head; t; t = t->next) {
        if (t->magic != BTHREAD_MAGIC || !t->nx_handle || t->nx_handle == me) continue;
        if (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & BT_EXITED) continue;
        // never fight Boehm GC over a thread: it pauses and resumes them under sig_lock too
        if (!mutexTryLock(&t->sig_lock)) continue;
        if (t->sig_paused || R_FAILED(svcSetThreadActivity(t->nx_handle, ThreadActivity_Paused))) {
            mutexUnlock(&t->sig_lock);
            continue;
        }
        ThreadContext c;
        Result rc = svcGetThreadContext3(&c, t->nx_handle);
        uint64_t frames[MAX_FRAMES];
        int nf = 0;
        if (R_SUCCEEDED(rc)) {
            uint64_t fp = c.fp, lo = (uint64_t)(uintptr_t)t->stack_base, hi = lo + t->stack_size;
            // fp < hi && hi - fp >= 16, not fp + 16 <= hi: a garbage fp near 2^64 wraps that sum to 0
            while (nf < MAX_FRAMES && lo && fp >= lo && fp < hi && hi - fp >= 16 && !(fp & 7)) {
                uint64_t next = ((uint64_t*)(uintptr_t)fp)[0];
                frames[nf++] = ((uint64_t*)(uintptr_t)fp)[1];
                if (next <= fp) break;
                fp = next;
            }
        }
        svcSetThreadActivity(t->nx_handle, ThreadActivity_Runnable);
        mutexUnlock(&t->sig_lock);
        if (R_FAILED(rc)) continue;
        // a thread blocked in the kernel stops right after its svc instruction
        uint32_t prev = code_readable(c.pc.x) ? *(volatile uint32_t*)(uintptr_t)(c.pc.x - 4) : 0;
        bool idle = (prev & 0xFFE0001Fu) == 0xD4000001u;
        if (idle && t->tid != 4242) continue; // the main thread's waits count too: they are the frame's stalls
        static int named[8192];
        int slot = t->tid & 8191;
        unsigned h = 0;
        for (const char* p = t->name; *p; p++) h = h * 31 + (unsigned char)*p;
        if (named[slot] != (int)(h | 1)) {
            named[slot] = (int)(h | 1);
            out("T %d %s\n", t->tid, t->name[0] ? t->name : "-");
        }
        out("P %llu %d %d %llx %llx", (unsigned long long)ms, t->tid, idle ? 1 : 0, (unsigned long long)c.pc.x,
            (unsigned long long)c.lr);
        for (int i = 0; i < nf; i++) out(" %llx", (unsigned long long)frames[i]);
        out("\n");
    }
    bthread_list_unlock();
}

static void prof_main(void* arg) {
    (void)arg;
    MemoryInfo mi;
    u32 pi;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)prof_main))) {
        g_nro_base = mi.addr;
        g_nro_size = mi.size;
        out("M nro %llx %llx\n", (unsigned long long)mi.addr, (unsigned long long)mi.size);
    }
    int mods = 0;
    uint64_t next_report = armTicksToNs(armGetSystemTick()) + REPORT_NS;
    uint64_t next_flush = 0;
    for (;;) {
        svcSleepThread(SAMPLE_NS);
        uint64_t ns = armTicksToNs(armGetSystemTick()), ms = ns / 1000000ull;
        int n = 0;
        so_foreach(mod_count, &n);
        if (n != mods) {
            mods = n;
            so_foreach(mod_print, NULL);
        }
        sample_all(ms);
        // world stops over 20 ms: G <start ms> <threads> <collector tid> suspend <us> mark <us> resume <us>
        static uint32_t seen;
        uint32_t head = __atomic_load_n(&g_bionic_stw_ring_head, __ATOMIC_ACQUIRE);
        if (head - seen > 64) seen = head - 64;
        for (; seen != head; seen++) {
            BionicStwRecord r = g_bionic_stw_ring[seen % 64];
            if (r.suspend_us + r.mark_us + r.resume_us >= 20000)
                out("G %llu %u t%d suspend %u mark %u resume %u\n", (unsigned long long)r.start_ms, r.threads,
                    r.collector, r.suspend_us, r.mark_us, r.resume_us);
        }
        if (ns >= next_report) {
            report(ms);
            next_report = ns + REPORT_NS;
        }
        if (ns >= next_flush) {
            out_flush();
            next_flush = ns + 100000000ull;
        }
    }
}

void bionic_prof_start(const char* flag_path, bool force) {
    if (!force && access(flag_path, F_OK) != 0) return;
    mutexInit(&g_frame_lock);
    static const int prios[] = {0x1C, 0x20, 0x24, 0x28, 0x2B};
    for (unsigned i = 0; i < sizeof prios / sizeof prios[0]; i++) {
        if (R_SUCCEEDED(threadCreate(&g_prof_thread, prof_main, NULL, NULL, 0x10000, prios[i], 2)) ||
            R_SUCCEEDED(threadCreate(&g_prof_thread, prof_main, NULL, NULL, 0x10000, prios[i], -2))) {
            __atomic_store_n(&g_bionic_prof, true, __ATOMIC_RELEASE);
            threadStart(&g_prof_thread);
            const char* m = "prof: on\n";
            write(1, m, strlen(m));
            return;
        }
    }
}
