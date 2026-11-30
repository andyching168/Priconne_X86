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

// ======== M1b: the bionic layer (switch/bionic), through bionic's own ABI ========

typedef long time_t;
struct timespec {
    long tv_sec, tv_nsec;
};
typedef long pthread_t;
typedef struct {
    int v[10];
} pthread_mutex_t; // 40 bytes
typedef struct {
    int v[12];
} pthread_cond_t; // 48 bytes
typedef struct {
    long v[7];
} pthread_attr_t; // 56 bytes
typedef struct {
    unsigned count;
    int reserved[3];
} sem_t;
typedef struct FILE FILE;
struct stat {
    unsigned long st_dev, st_ino;
    unsigned st_mode, st_nlink, st_uid, st_gid;
    unsigned long st_rdev, pad1;
    long st_size;
    int st_blksize, pad2;
    long st_blocks;
    struct timespec st_atim, st_mtim, st_ctim;
    unsigned unused4, unused5;
};
struct dirent {
    unsigned long d_ino;
    long d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[256];
};
typedef struct DIR DIR;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
    const char* tm_zone;
};
typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;
typedef struct {
    unsigned type, flags;
    unsigned long offset, vaddr, paddr, filesz, memsz, align;
} Elf64_Phdr;
struct dl_phdr_info {
    unsigned long dlpi_addr;
    const char* dlpi_name;
    const Elf64_Phdr* dlpi_phdr;
    unsigned short dlpi_phnum;
};

int pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
int pthread_join(pthread_t, void**);
pthread_t pthread_self(void);
int pthread_mutex_init(pthread_mutex_t*, const void*);
int pthread_mutex_lock(pthread_mutex_t*);
int pthread_mutex_trylock(pthread_mutex_t*);
int pthread_mutex_unlock(pthread_mutex_t*);
int pthread_cond_init(pthread_cond_t*, const void*);
int pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
int pthread_key_create(int*, void (*)(void*));
int pthread_setspecific(int, const void*);
void* pthread_getspecific(int);
int pthread_once(int*, void (*)(void));
int sem_init(sem_t*, int, unsigned);
int sem_post(sem_t*);
int sem_wait(sem_t*);
int sem_getvalue(sem_t*, int*);
int gettid(void);
int clock_gettime(int, struct timespec*);
int usleep(unsigned);
time_t time(time_t*);
struct tm* localtime_r(const time_t*, struct tm*);
int open(const char*, int, ...);
int close(int);
long read(int, void*, size_t);
int mkdir(const char*, int);
int rmdir(const char*);
int unlink(const char*);
int stat(const char*, struct stat*);
DIR* opendir(const char*);
struct dirent* readdir(DIR*);
int closedir(DIR*);
FILE* fopen(const char*, const char*);
int fclose(FILE*);
int fputs(const char*, FILE*);
char* fgets(char*, int, FILE*);
size_t fread(void*, size_t, size_t, FILE*);
int fprintf(FILE*, const char*, ...);
int fflush(FILE*);
extern FILE* stderr;
extern FILE* stdout;
void* mmap(void*, size_t, int, int, int, long);
int munmap(void*, size_t);
int madvise(void*, size_t, int);
void* dlopen(const char*, int);
void* dlsym(void*, const char*);
int dladdr(const void*, Dl_info*);
int dl_iterate_phdr(int (*)(struct dl_phdr_info*, size_t, void*), void*);
unsigned long getauxval(unsigned long);
long sysconf(int);
int __system_property_get(const char*, char*);
void srand(unsigned);
int rand(void);
long syscall(long, ...);
__attribute__((returns_twice)) int setjmp(long*);
__attribute__((noreturn)) void longjmp(long*, int);
char* strerror(int);
int strcmp(const char*, const char*);
char* strstr(const char*, const char*);
int fnmatch(const char*, const char*, int);

#define CHECK(cond, step) \
    do {                  \
        if (!(cond)) {    \
            host_log("    step %d failed: %s", step, #cond); \
            return step;  \
        }                 \
    } while (0)

static long now_ms(int clock) {
    struct timespec ts;
    clock_gettime(clock, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// --- threads, mutexes, keys, once ---
static pthread_mutex_t g_mutex;
static long g_shared;
static int g_key, g_dtor_runs, g_once, g_once_runs;
static void key_dtor(void* v) { (void)v; __atomic_add_fetch(&g_dtor_runs, 1, __ATOMIC_RELAXED); }
static void once_fn(void) { g_once_runs++; }
static void* worker(void* arg) {
    pthread_once(&g_once, once_fn);
    pthread_setspecific(g_key, arg);
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&g_mutex);
        g_shared++;
        pthread_mutex_unlock(&g_mutex);
    }
    return pthread_getspecific(g_key) == arg ? (void*)1 : (void*)0;
}
EXPORT int guest_threads(void) {
    pthread_t t[4];
    pthread_mutex_init(&g_mutex, 0);
    CHECK(pthread_key_create(&g_key, key_dtor) == 0, 1);
    for (long i = 0; i < 4; i++) CHECK(pthread_create(&t[i], 0, worker, (void*)(i + 100)) == 0, 2);
    for (int i = 0; i < 4; i++) {
        void* r = 0;
        CHECK(pthread_join(t[i], &r) == 0, 3);
        CHECK(r == (void*)1, 4);
    }
    CHECK(g_shared == 80000, 5);
    CHECK(g_dtor_runs == 4, 6);
    CHECK(g_once_runs == 1, 7);
    return 0;
}

// --- a timed wait that times out: Linux's ETIMEDOUT (110), with the realtime clock ---
EXPORT int guest_cond_timeout(int* elapsed_ms) {
    pthread_mutex_t m;
    pthread_cond_t c;
    pthread_mutex_init(&m, 0);
    pthread_cond_init(&c, 0);
    struct timespec abs;
    clock_gettime(0, &abs);
    abs.tv_nsec += 50 * 1000000;
    if (abs.tv_nsec >= 1000000000) {
        abs.tv_sec++;
        abs.tv_nsec -= 1000000000;
    }
    long t0 = now_ms(1);
    pthread_mutex_lock(&m);
    int rc = pthread_cond_timedwait(&c, &m, &abs);
    pthread_mutex_unlock(&m);
    *elapsed_ms = (int)(now_ms(1) - t0);
    return rc;
}

// --- bionic's static recursive mutex initializer ---
static pthread_mutex_t g_rec = {{0x4000}};
static int g_try_result;
static void* try_rec(void* a) { (void)a; g_try_result = pthread_mutex_trylock(&g_rec); return 0; }
EXPORT int guest_recursive(void) {
    pthread_t t;
    CHECK(pthread_mutex_lock(&g_rec) == 0, 1);
    CHECK(pthread_mutex_lock(&g_rec) == 0, 2);
    pthread_create(&t, 0, try_rec, 0);
    pthread_join(t, 0);
    CHECK(g_try_result == 16, 3); // EBUSY: held by this thread, twice
    CHECK(pthread_mutex_unlock(&g_rec) == 0, 4);
    CHECK(pthread_mutex_unlock(&g_rec) == 0, 5);
    pthread_create(&t, 0, try_rec, 0);
    pthread_join(t, 0);
    CHECK(g_try_result == 0, 6);
    return 0;
}

// --- semaphores ---
static sem_t g_sem;
static void* poster(void* a) { (void)a; usleep(20000); sem_post(&g_sem); return 0; }
EXPORT int guest_sem(void) {
    pthread_t t;
    sem_init(&g_sem, 0, 0);
    pthread_create(&t, 0, poster, 0);
    CHECK(sem_wait(&g_sem) == 0, 1);
    int v = -1;
    sem_getvalue(&g_sem, &v);
    CHECK(v == 0, 2);
    pthread_join(t, 0);
    return 0;
}

// --- gettid / pthread_self ---
static int g_thread_tid;
static void* tid_thread(void* a) { (void)a; g_thread_tid = gettid(); return 0; }
EXPORT int guest_tids(void) {
    pthread_t t;
    CHECK(gettid() == 4242, 1);
    CHECK(pthread_self() != 0, 2);
    pthread_create(&t, 0, tid_thread, 0);
    pthread_join(t, 0);
    CHECK(g_thread_tid > 4242, 3);
    return 0;
}

// --- files under the root, and Linux's errno numbers ---
#define O_RDONLY 0
#define O_WRONLY 01
#define O_CREAT 0100
#define O_TRUNC 01000
static const char* const k_dir = "/data/data/tw.sonet.princessconnect";
EXPORT int guest_files(void) {
    mkdir("/data", 0771);
    mkdir("/data/data", 0771);
    mkdir(k_dir, 0771);
    CHECK(mkdir("/data/data/tw.sonet.princessconnect/files", 0771) == 0 || *__errno() == 17, 1);
    const char* path = "/data/data/tw.sonet.princessconnect/files/hello.txt";
    FILE* f = fopen(path, "w");
    CHECK(f != 0, 2);
    fputs("hello bionic", f);
    fclose(f);
    struct stat st;
    CHECK(stat(path, &st) == 0, 3);
    CHECK(st.st_size == 12 && (st.st_mode & 0170000) == 0100000, 4);
    DIR* d = opendir("/data/data/tw.sonet.princessconnect/files");
    CHECK(d != 0, 5);
    int found = 0;
    for (struct dirent* e; (e = readdir(d));)
        if (!strcmp(e->d_name, "hello.txt") && e->d_type == 8) found = 1;
    closedir(d);
    CHECK(found, 6);
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0, 7);
    char buf[32] = {0};
    CHECK(read(fd, buf, sizeof buf) == 12 && !strcmp(buf, "hello bionic"), 8);
    close(fd);
    // ENOTEMPTY: Linux's 39, newlib's 90
    CHECK(rmdir("/data/data/tw.sonet.princessconnect/files") == -1 && *__errno() == 39, 9);
    CHECK(unlink(path) == 0, 10);
    CHECK(stat(path, &st) == -1 && *__errno() == 2, 11);
    CHECK(open("/no/such/dir/x", O_RDONLY) == -1 && *__errno() == 2, 12);
    CHECK(rmdir("/data/data/tw.sonet.princessconnect/files") == 0, 13);
    return 0;
}

EXPORT int guest_streams(void) {
    fprintf(stderr, "stderr from guest code: %d %s\n", 42, "ok");
    fputs("stdout from guest code\n", stdout);
    fflush(stdout);
    return 0;
}

// --- clocks and struct tm ---
EXPORT int guest_time(int* slept_ms) {
    long t0 = now_ms(1);
    usleep(20000);
    *slept_ms = (int)(now_ms(1) - t0);
    time_t now = time(0);
    CHECK(now > 1700000000, 1);
    struct tm tm;
    CHECK(localtime_r(&now, &tm) == &tm, 2);
    CHECK(tm.tm_year >= 125 && tm.tm_mon >= 0 && tm.tm_mon < 12, 3);
    host_log("    localtime: %04d-%02d-%02d %02d:%02d gmtoff %ld zone %s", tm.tm_year + 1900, tm.tm_mon + 1,
             tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_gmtoff, tm.tm_zone ? tm.tm_zone : "(null)");
    return 0;
}

// --- mmap over the heap ---
EXPORT int guest_mmap(void) {
    unsigned char* p = mmap(0, 1 << 20, 3, 0x22, -1, 0); // PROT_READ|WRITE, MAP_PRIVATE|MAP_ANONYMOUS
    CHECK(p != (void*)-1, 1);
    CHECK(p[0] == 0 && p[(1 << 20) - 1] == 0, 2);
    p[0] = 7;
    p[4095] = 9;
    madvise(p, 4096, 4); // MADV_DONTNEED
    CHECK(p[0] == 0 && p[4095] == 0, 3);
    unsigned char* q = mmap(p + 65536, 4096, 3, 0x32, -1, 0); // | MAP_FIXED
    CHECK(q == p + 65536, 4);
    CHECK(munmap(p, 1 << 20) == 0, 5);
    return 0;
}

// --- libdl ---
static int phdr_cb(struct dl_phdr_info* info, size_t size, void* data) {
    (void)size;
    int* found = data;
    if (info->dlpi_name && strstr(info->dlpi_name, "libguest.so"))
        for (int i = 0; i < info->dlpi_phnum; i++)
            if (info->dlpi_phdr[i].type == 1 && (info->dlpi_phdr[i].flags & 2)) *found = 1;
    return 0;
}
EXPORT int guest_dl(void) {
    void* h = dlopen("/data/app/whatever/lib/arm64/libguest.so", 2);
    CHECK(h != 0, 1);
    CHECK(dlsym(h, "guest_add") == (void*)guest_add, 2);
    CHECK(dlsym((void*)0, "strlen") != 0, 3);
    CHECK(dlopen("libvulkan.so", 2) == 0, 4);
    CHECK(dlopen("libGLESv2.so", 2) != 0, 5);
    Dl_info info;
    CHECK(dladdr((char*)guest_add + 4, &info) && info.dli_sname && !strcmp(info.dli_sname, "guest_add"), 6);
    int found = 0;
    dl_iterate_phdr(phdr_cb, &found);
    CHECK(found, 7);
    return 0;
}

// --- auxv, sysconf, properties ---
EXPORT int guest_system(void) {
    unsigned long hw = getauxval(16);
    CHECK((hw & 2) && !(hw & (1 << 8)), 1); // ASIMD, no LSE atomics
    CHECK(sysconf(0x61) == 3, 2);           // _SC_NPROCESSORS_ONLN
    CHECK(sysconf(0x27) == 4096, 3);        // _SC_PAGESIZE
    char v[92];
    CHECK(__system_property_get("ro.build.version.sdk", v) == 2 && !strcmp(v, "30"), 4);
    CHECK(!strcmp(strerror(110), "Connection timed out"), 5);
    CHECK(fnmatch("*.so", "libunity.so", 0) == 0 && fnmatch("lib?.so", "libab.so", 0) == 1, 6);
    CHECK(fnmatch("[a-c]x", "bx", 0) == 0 && fnmatch("*", ".hidden", 4) == 1, 7);
    CHECK(fnmatch("a/*", "a/b/c", 2) == 1 && fnmatch("a/*/c", "a/b/c", 2) == 0, 8);
    return 0;
}

// --- bionic's rand sequence ---
EXPORT int guest_rand(void) {
    srand(1);
    int a = rand(), b = rand(), c = rand();
    host_log("    rand after srand(1): %d %d %d", a, b, c);
    CHECK(a == 1804289383 && b == 846930886 && c == 1681692777, 1);
    return 0;
}

// --- futex through syscall() ---
EXPORT int guest_futex(void) {
    int w = 0;
    struct timespec ts = {0, 10000000};
    CHECK(syscall(98, &w, 128, 1, &ts) == -1 && *__errno() == 11, 1); // the value differs: EAGAIN
    w = 1;
    long t0 = now_ms(1);
    CHECK(syscall(98, &w, 128, 1, &ts) == -1 && *__errno() == 110, 2); // times out: ETIMEDOUT
    CHECK(now_ms(1) - t0 >= 8, 3);
    return 0;
}

EXPORT int guest_setjmp(void) {
    long env[32];
    volatile int n = 0;
    int r = setjmp(env);
    if (r == 0) {
        n = 1;
        longjmp(env, 7);
    }
    return r == 7 && n == 1 ? 0 : 1;
}

// --- the made-up /proc files ---
EXPORT int guest_proc(void) {
    char buf[256] = {0};
    FILE* f = fopen("/proc/self/cmdline", "r");
    CHECK(f != 0, 1);
    fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    CHECK(!strcmp(buf, "tw.sonet.princessconnect"), 2);
    f = fopen("/proc/cpuinfo", "r");
    CHECK(f != 0, 3);
    int cpus = 0;
    while (fgets(buf, sizeof buf, f))
        if (strstr(buf, "processor")) cpus++;
    fclose(f);
    CHECK(cpus == 3, 4);
    return 0;
}
