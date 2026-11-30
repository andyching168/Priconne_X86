// SPDX-License-Identifier: MIT
// The rest of bionic a Unity game reaches: auxv, sysconf (Linux's numbering), system properties, ids, signals (never
// delivered), liblog, atexit, locales (C.UTF-8 only), FORTIFY's _chk entry points, bionic's random() sequence,
// process_vm_readv, and a few small functions newlib lacks.
#include "bionic_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>


// ---- auxv and sysconf ----

enum { AT_PAGESZ = 6, AT_HWCAP = 16, AT_CLKTCK = 17, AT_SECURE = 23, AT_RANDOM = 25, AT_HWCAP2 = 26 };
// Cortex-A57: fp asimd evtstrm aes pmull sha1 sha2 crc32. No ATOMICS (LSE) and no CPUID (the ID registers trap
// at EL0 on Horizon), so outline atomics take LL/SC and nobody reads ID_AA64*_EL1.
#define A57_HWCAP ((1ul << 0) | (1ul << 1) | (1ul << 2) | (1ul << 3) | (1ul << 4) | (1ul << 5) | (1ul << 6) | (1ul << 7))

static unsigned char g_at_random[16];

static unsigned long b_getauxval(unsigned long type) {
    switch (type) {
    case AT_HWCAP: return A57_HWCAP;
    case AT_HWCAP2: return 0;
    case AT_PAGESZ: return 4096;
    case AT_CLKTCK: return 100;
    case AT_SECURE: return 0;
    case AT_RANDOM: return (unsigned long)(uintptr_t)g_at_random;
    }
    berr(L_ENOENT);
    return 0;
}

static long b_sysconf(int name) {
    u64 total = 0, used = 0;
    switch (name) {
    case 0x0000: return 2097152;   // _SC_ARG_MAX
    case 0x0005: return 1024;      // _SC_CHILD_MAX
    case 0x0006: return 100;       // _SC_CLK_TCK
    case 0x000b: return 32768;     // _SC_OPEN_MAX
    case 0x0027:                   // _SC_PAGESIZE
    case 0x0028: return 4096;      // _SC_PAGE_SIZE
    case 0x0060:                   // _SC_NPROCESSORS_CONF
    case 0x0061: return 3;         // _SC_NPROCESSORS_ONLN: the application's cores
    case 0x0062:                   // _SC_PHYS_PAGES
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)(total / 4096);
    case 0x0063:                   // _SC_AVPHYS_PAGES
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)((total - used) / 4096);
    case 0x0064: return 1;         // _SC_MONOTONIC_CLOCK
    }
    static int warned;
    if (warned++ < 16) BLOG("bionic: sysconf(0x%x) unknown\n", name);
    return berr(L_EINVAL);
}
static int b_getpagesize(void) { return 4096; }

// ---- system properties ----

typedef struct {
    char name[96];
    char value[92];
} BProp;

static const char* const k_default_props[] = {
    "ro.build.version.sdk=30", "ro.build.version.release=11", "ro.product.model=Nintendo Switch",
    "ro.product.manufacturer=Nintendo", "ro.product.brand=nintendo", "ro.product.device=nx",
    "ro.product.name=nx", "ro.hardware=nx", "ro.product.cpu.abi=arm64-v8a", "ro.product.cpu.abilist=arm64-v8a",
    "ro.build.fingerprint=nintendo/nx/nx:11/RQ3A/1:user/release-keys", "ro.build.type=user",
    "ro.debuggable=0", "ro.secure=1", "ro.kernel.qemu=0", "ro.opengles.version=196610", "ro.build.tags=release-keys",
    "ro.sf.lcd_density=240", "persist.sys.locale=zh-TW", "ro.product.locale=zh-TW", "ro.board.platform=tegra210",
    NULL,
};

static BProp* g_props;
static size_t g_nprops;

static void props_add(const char* line) {
    const char* eq = strchr(line, '=');
    if (!eq) return;
    size_t nl = (size_t)(eq - line);
    for (size_t i = 0; i < g_nprops; i++)
        if (strlen(g_props[i].name) == nl && !strncmp(g_props[i].name, line, nl)) {
            snprintf(g_props[i].value, sizeof g_props[i].value, "%s", eq + 1);
            return;
        }
    g_props = realloc(g_props, (g_nprops + 1) * sizeof *g_props);
    snprintf(g_props[g_nprops].name, sizeof g_props[g_nprops].name, "%.*s", (int)nl, line);
    snprintf(g_props[g_nprops].value, sizeof g_props[g_nprops].value, "%s", eq + 1);
    g_nprops++;
}

static const BProp* prop_find(const char* name) {
    for (size_t i = 0; i < g_nprops; i++)
        if (!strcmp(g_props[i].name, name)) return &g_props[i];
    return NULL;
}

static int b___system_property_get(const char* name, char* value) {
    const BProp* p = prop_find(name);
    if (!p) {
        value[0] = 0;
        return 0;
    }
    snprintf(value, 92, "%s", p->value);
    return (int)strlen(value);
}
static const BProp* b___system_property_find(const char* name) { return prop_find(name); }
static int b___system_property_read(const BProp* p, char* name, char* value) {
    if (name) snprintf(name, 32, "%s", p->name);
    snprintf(value, 92, "%s", p->value);
    return (int)strlen(p->value);
}
static void b___system_property_read_callback(const BProp* p, void (*cb)(void*, const char*, const char*, uint32_t),
                                              void* cookie) {
    cb(cookie, p->name, p->value, 0);
}
static int b_android_get_device_api_level(void) {
    const BProp* p = prop_find("ro.build.version.sdk");
    return p ? atoi(p->value) : 30;
}

// ---- ids, process ----

static int b_getpid(void) { return 4242; }
static int b_getppid(void) { return 1; }
static unsigned b_getuid(void) { return 10123; }
static int b_getpriority(int w, int who) { (void)w; (void)who; return 0; }
static int b_setpriority(int w, int who, int p) { (void)w; (void)who; (void)p; return 0; }
static int b_gethostname(char* buf, size_t n) { snprintf(buf, n, "localhost"); return 0; }

typedef struct {
    char* pw_name;
    char* pw_passwd;
    unsigned pw_uid, pw_gid;
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
} BPasswd;
static BPasswd g_passwd = {"u0_a123", "", 10123, 10123, "", "/data", "/system/bin/sh"};
static BPasswd* b_getpwuid(unsigned uid) { (void)uid; return &g_passwd; }
static BPasswd* b_getpwnam(const char* n) { (void)n; return &g_passwd; }
static int b_getpwuid_r(unsigned uid, BPasswd* out, char* buf, size_t len, BPasswd** res) {
    (void)uid; (void)buf; (void)len;
    *out = g_passwd;
    *res = out;
    return 0;
}

typedef struct {
    char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65];
} BUtsname;
static int b_uname(BUtsname* u) {
    memset(u, 0, sizeof *u);
    strcpy(u->sysname, "Linux");
    strcpy(u->nodename, "localhost");
    strcpy(u->release, "4.9.140-tegra");
    strcpy(u->version, "#1 SMP PREEMPT");
    strcpy(u->machine, "aarch64");
    strcpy(u->domainname, "(none)");
    return 0;
}

static void b_exit(int code) {
    BLOG("bionic: guest called exit(%d)\n", code);
    exit(code);
}
static void b__exit(int code) {
    BLOG("bionic: guest called _exit(%d)\n", code);
    _Exit(code);
}
static void b_abort(void) {
    BLOG("bionic: guest called abort()\n");
    abort();
}
static void b___assert2(const char* file, int line, const char* fn, const char* expr) {
    BLOG("bionic: assertion \"%s\" failed: %s:%d (%s)\n", expr, file, line, fn);
    abort();
}
static void b___assert(const char* file, int line, const char* expr) { b___assert2(file, line, "?", expr); }
static void b_android_set_abort_message(const char* msg) { BLOG("bionic: abort message: %s\n", msg); }
static void b___stack_chk_fail(void) {
    BLOG("bionic: __stack_chk_fail: a guest function's stack canary was overwritten\n");
    abort();
}

// ---- signals: bionic LP64 sigaction table + Horizon stop-the-world delivery (b_thread.c) ----

typedef unsigned long BSigset;
typedef struct {
    uint32_t sa_flags;
    uint32_t _pad;
    void*    sa_handler;
    uint64_t sa_mask;
    void*    sa_restorer;
} BSigaction;
_Static_assert(sizeof(BSigaction) == 32, "bionic AArch64 struct sigaction is 32 bytes");

static BSigaction g_sigactions[65];
static Mutex g_sig_lock;

void* bsignal_handler(int sig, uint32_t* out_flags) {
    if (sig < 1 || sig > 64) return NULL;
    mutexLock(&g_sig_lock);
    void* fn = g_sigactions[sig].sa_handler;
    if (out_flags) *out_flags = g_sigactions[sig].sa_flags;
    mutexUnlock(&g_sig_lock);
    return fn;
}

static int b_sigemptyset(BSigset* s) { *s = 0; return 0; }
static int b_sigfillset(BSigset* s) { *s = ~0ul; return 0; }
static int b_sigaddset(BSigset* s, int sig) {
    if (sig < 1 || sig > 64) return berr(L_EINVAL);
    *s |= 1ul << (sig - 1);
    return 0;
}
static int b_sigdelset(BSigset* s, int sig) {
    if (sig < 1 || sig > 64) return berr(L_EINVAL);
    *s &= ~(1ul << (sig - 1));
    return 0;
}
static int b_sigismember(const BSigset* s, int sig) { return sig >= 1 && sig <= 64 && (*s >> (sig - 1)) & 1; }
static int b_sigaction(int sig, const BSigaction* act, BSigaction* old) {
    if (sig < 1 || sig > 64) return berr(L_EINVAL);
    mutexLock(&g_sig_lock);
    if (old) *old = g_sigactions[sig];
    if (act) g_sigactions[sig] = *act;
    mutexUnlock(&g_sig_lock);
    return 0;
}
static void* b_signal(int sig, void* handler) {
    if (sig < 1 || sig > 64) return (void*)-1;
    mutexLock(&g_sig_lock);
    void* prev = g_sigactions[sig].sa_handler;
    g_sigactions[sig].sa_handler = handler;
    g_sigactions[sig].sa_flags = 0;
    mutexUnlock(&g_sig_lock);
    return prev;
}
static int b_sigprocmask(int how, const BSigset* set, BSigset* old) {
    (void)how; (void)set;
    if (old) *old = 0;
    return 0;
}
static int b_sigaltstack(const void* ss, void* old) {
    (void)ss;
    if (old) memset(old, 0, 24);
    return 0;
}
static int b_sigsuspend(const BSigset* s) {
    (void)s;
    return bthread_sigsuspend();
}
static int b_raise(int sig) {
    if (sig == 6) b_abort();
    BLOG("bionic: raise(%d) ignored\n", sig);
    return 0;
}
static int b_kill(int pid, int sig) {
    if (sig == 0) return pid == 4242 || pid == 0 ? 0 : berr(L_ESRCH);
    if (sig == 6 || sig == 9) b_abort();
    BLOG("bionic: kill(%d, %d) ignored\n", pid, sig);
    return 0;
}
static int b_tgkill(int tgid, int tid, int sig) { (void)tgid; (void)tid; return b_kill(4242, sig); }
static unsigned b_alarm(unsigned s) { (void)s; return 0; }
static int b_prctl(int op, unsigned long a, unsigned long b, unsigned long c, unsigned long d) {
    (void)op; (void)a; (void)b; (void)c; (void)d;
    return 0;
}
static long b_ptrace(int req, int pid, void* addr, void* data) {
    (void)req; (void)pid; (void)addr; (void)data;
    return berr(L_EPERM);
}

// ---- liblog ----

static const char k_prio[] = "??VDIWEFS";
static int b___android_log_write(int prio, const char* tag, const char* text) {
    BLOG("[%c/%s] %s\n", prio >= 0 && prio < 9 ? k_prio[prio] : '?', tag ? tag : "", text ? text : "");
    return 1;
}
static int b___android_log_vprint(int prio, const char* tag, const char* fmt, va_list a) {
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, a);
    return b___android_log_write(prio, tag, buf);
}
static int b___android_log_print(int prio, const char* tag, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = b___android_log_vprint(prio, tag, fmt, a);
    va_end(a);
    return r;
}
static int b___android_log_buf_write(int buf, int prio, const char* tag, const char* text) {
    (void)buf;
    return b___android_log_write(prio, tag, text);
}
static void b___android_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
    char buf[512] = "";
    if (fmt) {
        va_list a;
        va_start(a, fmt);
        vsnprintf(buf, sizeof buf, fmt, a);
        va_end(a);
    }
    BLOG("[F/%s] assertion %s: %s\n", tag ? tag : "", cond ? cond : "", buf);
    abort();
}
static int b___android_log_is_loggable(int prio, const char* tag, int def) { (void)tag; (void)def; return prio >= 2; }
static void b_openlog(const char* id, int o, int f) { (void)id; (void)o; (void)f; }
static void b_closelog(void) {}
static void b_syslog(int prio, const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    BLOG("[syslog %d] %s\n", prio, buf);
}

// ---- atexit ----

typedef struct {
    void (*fn)(void*);
    void* arg;
    void* dso;
} AtExit;
static AtExit g_atexit[1024];
static int g_natexit;
static Mutex g_atexit_lock;

static int b___cxa_atexit(void (*fn)(void*), void* arg, void* dso) {
    mutexLock(&g_atexit_lock);
    int ok = g_natexit < 1024;
    if (ok) g_atexit[g_natexit++] = (AtExit){fn, arg, dso};
    mutexUnlock(&g_atexit_lock);
    return ok ? 0 : -1;
}
static void call_void(void* f) { ((void (*)(void))f)(); }
static int b_atexit(void (*fn)(void)) { return b___cxa_atexit(call_void, (void*)fn, NULL); }
static void b___cxa_finalize(void* dso) {
    for (int i = g_natexit - 1; i >= 0; i--) {
        if (!g_atexit[i].fn || (dso && g_atexit[i].dso != dso)) continue;
        void (*fn)(void*) = g_atexit[i].fn;
        g_atexit[i].fn = NULL;
        fn(g_atexit[i].arg);
    }
}
static int b___register_atfork(void* a, void* b, void* c, void* d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static int b___cxa_thread_atexit_impl(void (*fn)(void*), void* arg, void* dso) {
    (void)fn; (void)arg; (void)dso; // thread_local destructors: never run, as the threads that matter never end
    return 0;
}

// ---- locales: C.UTF-8, whatever the guest asks for ----

#define BLC_GLOBAL_LOCALE ((void*)-1L)
static int g_mb_cur_max = 1;
static char* b_setlocale(int cat, const char* name) {
    (void)cat;
    if (name && (strstr(name, "UTF-8") || strstr(name, "utf8") || !*name)) g_mb_cur_max = 4;
    return g_mb_cur_max == 4 ? "C.UTF-8" : "C";
}
static void* b_newlocale(int mask, const char* name, void* base) { (void)mask; (void)name; (void)base; return (void*)1; }
static void* b_duplocale(void* l) { (void)l; return (void*)1; }
static void b_freelocale(void* l) { (void)l; }
static __thread void* t_locale = BLC_GLOBAL_LOCALE;
static void* b_uselocale(void* l) {
    void* old = t_locale;
    if (l) t_locale = l;
    return old;
}
static size_t b___ctype_get_mb_cur_max(void) { return (size_t)g_mb_cur_max; }

#define L1(ret, name, base, T)                                   \
    static ret b_##name(T a, void* l) { (void)l; return base(a); }
L1(int, iswalpha_l, iswalpha, wint_t) L1(int, iswblank_l, iswblank, wint_t) L1(int, iswcntrl_l, iswcntrl, wint_t)
L1(int, iswdigit_l, iswdigit, wint_t) L1(int, iswlower_l, iswlower, wint_t) L1(int, iswprint_l, iswprint, wint_t)
L1(int, iswpunct_l, iswpunct, wint_t) L1(int, iswspace_l, iswspace, wint_t) L1(int, iswupper_l, iswupper, wint_t)
L1(int, iswxdigit_l, iswxdigit, wint_t) L1(wint_t, towlower_l, towlower, wint_t) L1(wint_t, towupper_l, towupper, wint_t)
L1(int, isalpha_l, isalpha, int) L1(int, isdigit_l, isdigit, int) L1(int, isspace_l, isspace, int)
L1(int, isupper_l, isupper, int) L1(int, islower_l, islower, int) L1(int, tolower_l, tolower, int)
L1(int, toupper_l, toupper, int)
static int b_strcoll_l(const char* a, const char* b, void* l) { (void)l; return strcoll(a, b); }
static size_t b_strxfrm_l(char* d, const char* s, size_t n, void* l) { (void)l; return strxfrm(d, s, n); }
static int b_wcscoll_l(const wchar_t* a, const wchar_t* b, void* l) { (void)l; return wcscoll(a, b); }
static size_t b_wcsxfrm_l(wchar_t* d, const wchar_t* s, size_t n, void* l) { (void)l; return wcsxfrm(d, s, n); }
static long double b_strtold_l(const char* s, char** e, void* l) { (void)l; return strtold(s, e); }
static long long b_strtoll_l(const char* s, char** e, int b, void* l) { (void)l; return strtoll(s, e, b); }
static unsigned long long b_strtoull_l(const char* s, char** e, int b, void* l) { (void)l; return strtoull(s, e, b); }

// ---- FORTIFY ----

static void* b___memcpy_chk(void* d, const void* s, size_t n, size_t dl) { (void)dl; return memcpy(d, s, n); }
static void* b___memmove_chk(void* d, const void* s, size_t n, size_t dl) { (void)dl; return memmove(d, s, n); }
static void* b___memset_chk(void* d, int c, size_t n, size_t dl) { (void)dl; return memset(d, c, n); }
static size_t b___strlen_chk(const char* s, size_t sl) { (void)sl; return strlen(s); }
static char* b___strcpy_chk(char* d, const char* s, size_t dl) { (void)dl; return strcpy(d, s); }
static char* b___strcat_chk(char* d, const char* s, size_t dl) { (void)dl; return strcat(d, s); }
static char* b___strncpy_chk(char* d, const char* s, size_t n, size_t dl) { (void)dl; return strncpy(d, s, n); }
static char* b___strncpy_chk2(char* d, const char* s, size_t n, size_t dl, size_t sl) { (void)dl; (void)sl; return strncpy(d, s, n); }
static char* b___strncat_chk(char* d, const char* s, size_t n, size_t dl) { (void)dl; return strncat(d, s, n); }
static char* b___strchr_chk(const char* s, int c, size_t sl) { (void)sl; return strchr(s, c); }
static char* b___strrchr_chk(const char* s, int c, size_t sl) { (void)sl; return strrchr(s, c); }
static size_t b___strlcpy_chk(char* d, const char* s, size_t n, size_t dl) { (void)dl; return strlcpy(d, s, n); }
static size_t b___strlcat_chk(char* d, const char* s, size_t n, size_t dl) { (void)dl; return strlcat(d, s, n); }
static void* b___memchr_chk(const void* s, int c, size_t n, size_t sl) { (void)sl; return memchr(s, c, n); }
static int b___vsnprintf_chk(char* b, size_t n, int f, size_t sl, const char* fmt, va_list a) {
    (void)f; (void)sl;
    return vsnprintf(b, n, fmt, a);
}
static int b___vsprintf_chk(char* b, int f, size_t sl, const char* fmt, va_list a) {
    (void)f; (void)sl;
    return vsprintf(b, fmt, a);
}
static int b___snprintf_chk(char* b, size_t n, int f, size_t sl, const char* fmt, ...) {
    (void)f; (void)sl;
    va_list a;
    va_start(a, fmt);
    int r = vsnprintf(b, n, fmt, a);
    va_end(a);
    return r;
}
static int b___sprintf_chk(char* b, int f, size_t sl, const char* fmt, ...) {
    (void)f; (void)sl;
    va_list a;
    va_start(a, fmt);
    int r = vsprintf(b, fmt, a);
    va_end(a);
    return r;
}
static void b___FD_SET_chk(int fd, unsigned long* set, size_t sz) { (void)sz; set[fd / 64] |= 1ul << (fd % 64); }
static void b___FD_CLR_chk(int fd, unsigned long* set, size_t sz) { (void)sz; set[fd / 64] &= ~(1ul << (fd % 64)); }
static int b___FD_ISSET_chk(int fd, const unsigned long* set, size_t sz) { (void)sz; return (set[fd / 64] >> (fd % 64)) & 1; }
static int b___umask_chk(int m) { (void)m; return 022; }

// ---- bionic's random(): NetBSD's additive feedback generator (TYPE_3: degree 31, separation 3) ----
// Games seed it with a constant and build keys from its output, so the sequence must be bionic's.

static int32_t g_rstate[31];
static int g_rf = 3, g_rr = 0;
static Mutex g_rlock;
static bool g_rseeded;

static int32_t good_rand(int32_t x) {
    if (x == 0) x = 123459876;
    int32_t hi = x / 127773, lo = x % 127773;
    x = 16807 * lo - 2836 * hi;
    if (x <= 0) x += 0x7fffffff;
    return x;
}
static long random_locked(void) {
    g_rstate[g_rf] += g_rstate[g_rr];
    long r = (long)(((uint32_t)g_rstate[g_rf] >> 1) & 0x7fffffff);
    if (++g_rf >= 31) {
        g_rf = 0;
        ++g_rr;
    } else if (++g_rr >= 31) {
        g_rr = 0;
    }
    return r;
}
static void srandom_locked(unsigned seed) {
    g_rstate[0] = (int32_t)seed;
    for (int i = 1; i < 31; i++) g_rstate[i] = good_rand(g_rstate[i - 1]);
    g_rf = 3;
    g_rr = 0;
    for (int i = 0; i < 310; i++) random_locked();
    g_rseeded = true;
}
static void b_srandom(unsigned seed) {
    mutexLock(&g_rlock);
    srandom_locked(seed);
    mutexUnlock(&g_rlock);
}
static long b_random(void) {
    mutexLock(&g_rlock);
    if (!g_rseeded) srandom_locked(1);
    long r = random_locked();
    mutexUnlock(&g_rlock);
    return r;
}
static int b_rand(void) { return (int)b_random(); }
static void b_srand(unsigned seed) { b_srandom(seed); }
static unsigned b_arc4random(void) {
    unsigned v;
    randomGet(&v, sizeof v);
    return v;
}
static void b_arc4random_buf(void* p, size_t n) { randomGet(p, n); }
static unsigned b_arc4random_uniform(unsigned upper) { return upper ? b_arc4random() % upper : 0; }
static ssize_t b_getrandom(void* p, size_t n, unsigned flags) {
    (void)flags;
    randomGet(p, n);
    return (ssize_t)n;
}

// ---- small things newlib lacks or does otherwise ----

static void* b_memrchr(const void* s, int c, size_t n) {
    const unsigned char* p = (const unsigned char*)s + n;
    while (n--)
        if (*--p == (unsigned char)c) return (void*)p;
    return NULL;
}
static void* b___memrchr_chk(const void* s, int c, size_t n, size_t sl) { (void)sl; return b_memrchr(s, c, n); }
// bionic's basename and dirname leave their argument alone
static char* b_basename(const char* p) {
    static __thread char buf[512];
    if (!p || !*p) return ".";
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    size_t s = n;
    while (s > 0 && p[s - 1] != '/') s--;
    snprintf(buf, sizeof buf, "%.*s", (int)(n - s), p + s);
    return buf;
}
static char* b_dirname(const char* p) {
    static __thread char buf[512];
    if (!p || !strchr(p, '/')) return ".";
    snprintf(buf, sizeof buf, "%s", p);
    char* s = strrchr(buf, '/');
    if (s == buf) s[1] = 0; else *s = 0;
    return buf;
}

// fnmatch: newlib declares it but its libc has none. bionic's flags: NOESCAPE 1, PATHNAME 2, PERIOD 4, CASEFOLD 16
enum { FNM_NOESCAPE_ = 1, FNM_PATHNAME_ = 2, FNM_PERIOD_ = 4, FNM_CASEFOLD_ = 16, FNM_NOMATCH_ = 1 };
static int fold(int c, int flags) { return (flags & FNM_CASEFOLD_) ? tolower(c) : c; }
static bool fnm(const char* p, const char* s, int flags, const char* start) {
    for (;; p++, s++) {
        bool leading_dot = *s == '.' && (flags & FNM_PERIOD_) &&
                           (s == start || ((flags & FNM_PATHNAME_) && s[-1] == '/'));
        switch (*p) {
        case 0: return *s == 0;
        case '?':
            if (!*s || ((flags & FNM_PATHNAME_) && *s == '/') || leading_dot) return false;
            break;
        case '*':
            if (leading_dot) return false;
            while (*p == '*') p++;
            if (!*p) return !(flags & FNM_PATHNAME_) || !strchr(s, '/');
            for (; *s; s++) {
                if (fnm(p, s, flags & ~FNM_PERIOD_, start)) return true;
                if ((flags & FNM_PATHNAME_) && *s == '/') return false;
            }
            return fnm(p, s, flags, start);
        case '[': {
            if (!*s || ((flags & FNM_PATHNAME_) && *s == '/') || leading_dot) return false;
            const char* q = p + 1;
            bool neg = *q == '!' || *q == '^', ok = false;
            if (neg) q++;
            int c = fold((unsigned char)*s, flags);
            for (bool first = true; *q && (first || *q != ']'); first = false, q++) {
                int lo = fold((unsigned char)*q, flags), hi = lo;
                if (q[1] == '-' && q[2] && q[2] != ']') {
                    hi = fold((unsigned char)q[2], flags);
                    q += 2;
                }
                if (c >= lo && c <= hi) ok = true;
            }
            if (*q != ']') { // no closing bracket: a literal '['
                if (*s != '[') return false;
                break;
            }
            if (ok == neg) return false;
            p = q;
            break;
        }
        case '\\':
            if (!(flags & FNM_NOESCAPE_) && p[1]) p++;
            /* fall through */
        default:
            if (fold((unsigned char)*p, flags) != fold((unsigned char)*s, flags)) return false;
        }
    }
}
static int b_fnmatch(const char* pattern, const char* s, int flags) {
    return fnm(pattern, s, flags, s) ? 0 : FNM_NOMATCH_;
}

typedef struct {
    void* base;
    size_t len;
} BIov;
static bool readable(uintptr_t a, size_t n) {
    while (n) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, a)) || mi.type == MemType_Unmapped || !(mi.perm & Perm_R)) return false;
        uintptr_t end = mi.addr + mi.size;
        size_t chunk = end - a < n ? end - a : n;
        a += chunk;
        n -= chunk;
    }
    return true;
}
// reading one's own memory, which a game uses to probe whether an address is readable
static ssize_t b_process_vm_readv(int pid, const BIov* local, unsigned long nl, const BIov* remote, unsigned long nr,
                                  unsigned long flags) {
    (void)pid; (void)flags;
    ssize_t total = 0;
    unsigned long li = 0;
    size_t loff = 0;
    for (unsigned long ri = 0; ri < nr && li < nl; ri++) {
        if (!readable((uintptr_t)remote[ri].base, remote[ri].len)) return total ? total : berr(L_EFAULT);
        size_t roff = 0;
        while (roff < remote[ri].len && li < nl) {
            size_t n = remote[ri].len - roff;
            if (n > local[li].len - loff) n = local[li].len - loff;
            memcpy((char*)local[li].base + loff, (char*)remote[ri].base + roff, n);
            roff += n;
            loff += n;
            total += (ssize_t)n;
            if (loff == local[li].len) {
                li++;
                loff = 0;
            }
        }
    }
    return total;
}
static ssize_t b_process_vm_writev(int pid, const BIov* local, unsigned long nl, const BIov* remote, unsigned long nr,
                                   unsigned long flags) {
    // the same copy, the other way
    return b_process_vm_readv(pid, remote, nr, local, nl, flags);
}

void bmisc_init(void) {
    randomGet(g_at_random, sizeof g_at_random);
    for (const char* const* p = k_default_props; *p; p++) props_add(*p);
    if (g_bionic.properties)
        for (const char* const* p = g_bionic.properties; *p; p++) props_add(*p);
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_misc_symbols[] = {
    F(getauxval), F(sysconf), F(getpagesize), F(__system_property_get), F(__system_property_find),
    F(__system_property_read), F(__system_property_read_callback), F(android_get_device_api_level), F(getpid),
    F(getppid), F(getuid), {"geteuid", (void*)b_getuid}, {"getgid", (void*)b_getuid}, {"getegid", (void*)b_getuid},
    F(getpriority), F(setpriority), F(gethostname), F(getpwuid), F(getpwnam), F(getpwuid_r), F(uname), F(exit),
    F(_exit), F(abort), F(__assert2), F(__assert), F(android_set_abort_message), F(__stack_chk_fail),
    F(sigemptyset), F(sigfillset), F(sigaddset), F(sigdelset), F(sigismember), F(sigaction), F(signal),
    {"bsd_signal", (void*)b_signal}, F(sigprocmask), F(sigaltstack), F(sigsuspend), F(raise), F(kill), F(tgkill),
    F(alarm), F(prctl), F(ptrace), F(__android_log_write), F(__android_log_vprint), F(__android_log_print),
    F(__android_log_buf_write), F(__android_log_assert), F(__android_log_is_loggable), F(openlog), F(closelog),
    F(syslog), F(__cxa_atexit), F(atexit), F(__cxa_finalize), F(__register_atfork), F(__cxa_thread_atexit_impl),
    F(setlocale), F(newlocale), F(duplocale), F(freelocale), F(uselocale), F(__ctype_get_mb_cur_max),
    F(iswalpha_l), F(iswblank_l), F(iswcntrl_l), F(iswdigit_l), F(iswlower_l), F(iswprint_l), F(iswpunct_l),
    F(iswspace_l), F(iswupper_l), F(iswxdigit_l), F(towlower_l), F(towupper_l), F(isalpha_l), F(isdigit_l),
    F(isspace_l), F(isupper_l), F(islower_l), F(tolower_l), F(toupper_l), F(strcoll_l), F(strxfrm_l),
    F(wcscoll_l), F(wcsxfrm_l), F(strtold_l), F(strtoll_l), F(strtoull_l), F(__memcpy_chk), F(__memmove_chk),
    F(__memset_chk), F(__strlen_chk), F(__strcpy_chk), F(__strcat_chk), F(__strncpy_chk), F(__strncpy_chk2),
    F(__strncat_chk), F(__strchr_chk), F(__strrchr_chk), F(__strlcpy_chk), F(__strlcat_chk), F(__memchr_chk),
    F(__memrchr_chk), F(__vsnprintf_chk), F(__vsprintf_chk), F(__snprintf_chk), F(__sprintf_chk), F(__FD_SET_chk),
    F(__FD_CLR_chk), F(__FD_ISSET_chk), F(__umask_chk), F(srandom), F(random), F(rand), F(srand), F(arc4random),
    F(arc4random_buf), F(arc4random_uniform), F(getrandom), F(memrchr), F(basename), F(dirname),
    F(process_vm_readv), F(process_vm_writev), F(fnmatch),
    {NULL, NULL},
};
