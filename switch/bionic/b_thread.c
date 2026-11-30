// SPDX-License-Identifier: MIT
// bionic's pthreads, semaphores, futex and sched on Horizon.
//
// The guest's pthread objects keep bionic's sizes (mutex 40 bytes, cond 48, rwlock 56, sem_t 16, attr 56) and hold
// libnx's objects in place: libnx's Mutex, CondVar, RwLock and Semaphore are all valid when zero, as bionic's static
// initializers are. pthread_t is a BThread*.
#include "bionic_internal.h"
#include "bionic_tls.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TIMED_OUT(rc) (R_VALUE(rc) == KERNELRESULT(TimedOut))

static __thread BThread* t_self;
static BThread* g_threads;      // every record
static Mutex g_threads_lock;
// b_prof.c walks the list under the lock, but only when it is free: it never waits on a thread it may have paused
BThread* bthread_list_trylock(void) { return mutexTryLock(&g_threads_lock) ? g_threads : (BThread*)1; }
void bthread_list_unlock(void) { mutexUnlock(&g_threads_lock); }
static int g_next_tid = 4243;    // the main thread is the process (bionic: its tid is the pid)
static int g_next_core;
// the guest's threads: the priority the kernel rotates every 10 ms on cores 0-2 (bionic_internal.h)
enum { GUEST_THREAD_PRIORITY = BIONIC_GUEST_PRIORITY };

static uint64_t self_tag(void) { return (uint64_t)threadGetCurHandle(); }

static void register_thread(BThread* t) {
    mutexLock(&g_threads_lock);
    t->next = g_threads;
    g_threads = t;
    mutexUnlock(&g_threads_lock);
}

static void unregister_thread(BThread* t) {
    mutexLock(&g_threads_lock);
    for (BThread** p = &g_threads; *p; p = &(*p)->next)
        if (*p == t) {
            *p = t->next;
            break;
        }
    mutexUnlock(&g_threads_lock);
}

// a thread the layer did not start (the main thread, libnx's own): gets a record on its first guest call
BThread* bthread_self(void) {
    BThread* t = t_self;
    if (t) return t;
    t = calloc(1, sizeof *t);
    t->magic = BTHREAD_MAGIC;
    t->nx_handle = threadGetCurHandle();
    mutexInit(&t->sig_lock);
    condvarInit(&t->sig_cv);
    static bool main_taken;
    t->tid = __atomic_exchange_n(&main_taken, true, __ATOMIC_ACQ_REL) ? __atomic_fetch_add(&g_next_tid, 1, __ATOMIC_RELAXED)
                                                                      : 4242;
    Thread* nx = threadGetSelf();
    if (nx) {
        t->stack_base = nx->stack_mirror ? nx->stack_mirror : nx->stack_mem;
        t->stack_size = nx->stack_sz;
    }
    t_self = t;
    t->tls = bionic_tls_install();
    if (t->tls) t->tls[BIONIC_TLS_SLOT_THREAD_ID] = (uint64_t)(uintptr_t)t;
    register_thread(t);
    return t;
}

void bionic_thread_attach(void) { bthread_self(); }

// ---- clocks, shared with b_time.c through these two ----

uint64_t bclock_monotonic_ns(void) { return armTicksToNs(armGetSystemTick()); }

uint64_t bclock_realtime_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// nanoseconds from now until an absolute Linux-clock time, 0 when past
static int64_t ns_until(int linux_clock, const struct timespec* abs) {
    uint64_t now = linux_clock == 1 || linux_clock == 4 || linux_clock == 6 || linux_clock == 7 ? bclock_monotonic_ns()
                                                                                                : bclock_realtime_ns();
    int64_t target = (int64_t)abs->tv_sec * 1000000000ll + abs->tv_nsec;
    int64_t d = target - (int64_t)now;
    return d > 0 ? d : 0;
}

// ---- mutexes ----

typedef struct {
    uint32_t state; // bionic's word: the type in bits 14-15, as its static initializers set it
    uint32_t count;
    uint64_t owner;
    Mutex lock;
} BMutex;
_Static_assert(sizeof(BMutex) <= 40, "pthread_mutex_t is 40 bytes");

enum { MUTEX_NORMAL = 0, MUTEX_RECURSIVE = 1, MUTEX_ERRORCHECK = 2 };
static unsigned mutex_type(const BMutex* m) { return (m->state >> 14) & 3; }

static int b_pthread_mutexattr_init(int* a) { *a = 0; return 0; }
static int b_pthread_mutexattr_destroy(int* a) { (void)a; return 0; }
static int b_pthread_mutexattr_settype(int* a, int type) {
    if (type < 0 || type > 2) return L_EINVAL;
    *a = (*a & ~3) | type;
    return 0;
}
static int b_pthread_mutexattr_gettype(const int* a, int* type) { *type = *a & 3; return 0; }
static int b_pthread_mutexattr_setpshared(int* a, int v) { (void)a; (void)v; return 0; }

static int b_pthread_mutex_init(void* p, const int* attr) {
    BMutex* m = p;
    memset(p, 0, 40);
    m->state = (uint32_t)((attr ? (*attr & 3) : 0) << 14);
    return 0;
}
static int b_pthread_mutex_destroy(void* p) { (void)p; return 0; }

static int b_pthread_mutex_lock(void* p) {
    BMutex* m = p;
    uint64_t me = self_tag();
    unsigned type = mutex_type(m);
    if (type != MUTEX_NORMAL && m->owner == me) {
        if (type == MUTEX_ERRORCHECK) return L_EDEADLK;
        m->count++;
        return 0;
    }
    mutexLock(&m->lock);
    m->owner = me;
    m->count = 1;
    return 0;
}

static int b_pthread_mutex_trylock(void* p) {
    BMutex* m = p;
    uint64_t me = self_tag();
    if (mutex_type(m) == MUTEX_RECURSIVE && m->owner == me) {
        m->count++;
        return 0;
    }
    if (!mutexTryLock(&m->lock)) return L_EBUSY;
    m->owner = me;
    m->count = 1;
    return 0;
}

static int b_pthread_mutex_unlock(void* p) {
    BMutex* m = p;
    if (mutex_type(m) != MUTEX_NORMAL) {
        if (m->owner != self_tag()) return L_EPERM;
        if (--m->count) return 0;
    }
    m->owner = 0;
    m->count = 0;
    mutexUnlock(&m->lock);
    return 0;
}

static int b_pthread_mutex_timedlock(void* p, const struct timespec* abs) {
    for (;;) {
        if (b_pthread_mutex_trylock(p) == 0) return 0;
        if (!ns_until(0, abs)) return L_ETIMEDOUT;
        svcSleepThread(100000);
    }
}

// ---- condition variables ----

typedef struct {
    CondVar cv;
    uint32_t clock; // Linux's clock id for timedwait: CLOCK_REALTIME unless the attr said otherwise
} BCond;
_Static_assert(sizeof(BCond) <= 48, "pthread_cond_t is 48 bytes");

// bionic's condattr is a long: we keep the clock in bits 1-4 and pshared in bit 0
static int b_pthread_condattr_init(long* a) { *a = 0; return 0; }
static int b_pthread_condattr_destroy(long* a) { (void)a; return 0; }
static int b_pthread_condattr_setclock(long* a, int clock) {
    *a = (*a & 1) | ((long)(clock & 0xF) << 1);
    return 0;
}
static int b_pthread_condattr_getclock(const long* a, int* clock) { *clock = (int)((*a >> 1) & 0xF); return 0; }
static int b_pthread_condattr_setpshared(long* a, int v) { *a = (*a & ~1l) | (v & 1); return 0; }

static int b_pthread_cond_init(void* p, const long* attr) {
    memset(p, 0, 48);
    ((BCond*)p)->clock = attr ? (uint32_t)((*attr >> 1) & 0xF) : 0;
    return 0;
}
static int b_pthread_cond_destroy(void* p) { (void)p; return 0; }
static int b_pthread_cond_signal(void* p) { condvarWakeOne(&((BCond*)p)->cv); return 0; }
static int b_pthread_cond_broadcast(void* p) { condvarWakeAll(&((BCond*)p)->cv); return 0; }

static int cond_wait_ns(BCond* c, BMutex* m, int64_t ns) {
    uint64_t owner = m->owner;
    uint32_t count = m->count;
    m->owner = 0;
    m->count = 0;
    Result rc = ns < 0 ? condvarWait(&c->cv, &m->lock) : condvarWaitTimeout(&c->cv, &m->lock, (u64)ns);
    m->owner = owner;
    m->count = count;
    return TIMED_OUT(rc) ? L_ETIMEDOUT : 0;
}

static int b_pthread_cond_wait(void* c, void* m) { return cond_wait_ns(c, m, -1); }
static int b_pthread_cond_timedwait(void* c, void* m, const struct timespec* abs) {
    int64_t ns = ns_until((int)((BCond*)c)->clock, abs);
    if (!ns) return L_ETIMEDOUT;
    return cond_wait_ns(c, m, ns);
}
// bionic's Android-only variants
static int b_pthread_cond_timedwait_monotonic_np(void* c, void* m, const struct timespec* abs) {
    int64_t ns = ns_until(1, abs);
    return ns ? cond_wait_ns(c, m, ns) : L_ETIMEDOUT;
}
static int b_pthread_cond_timedwait_relative_np(void* c, void* m, const struct timespec* rel) {
    return cond_wait_ns(c, m, (int64_t)rel->tv_sec * 1000000000ll + rel->tv_nsec);
}
static int b_pthread_cond_clockwait(void* c, void* m, int clock, const struct timespec* abs) {
    int64_t ns = ns_until(clock, abs);
    return ns ? cond_wait_ns(c, m, ns) : L_ETIMEDOUT;
}

// ---- rwlocks ----

_Static_assert(sizeof(RwLock) <= 56, "pthread_rwlock_t is 56 bytes");
static int b_pthread_rwlock_init(void* p, const void* attr) { (void)attr; memset(p, 0, 56); return 0; }
static int b_pthread_rwlock_destroy(void* p) { (void)p; return 0; }
static int b_pthread_rwlock_rdlock(void* p) { rwlockReadLock(p); return 0; }
static int b_pthread_rwlock_wrlock(void* p) { rwlockWriteLock(p); return 0; }
static int b_pthread_rwlock_tryrdlock(void* p) { return rwlockTryReadLock(p) ? 0 : L_EBUSY; }
static int b_pthread_rwlock_trywrlock(void* p) { return rwlockTryWriteLock(p) ? 0 : L_EBUSY; }
static int b_pthread_rwlock_unlock(void* p) {
    if (rwlockIsWriteLockHeldByCurrentThread(p))
        rwlockWriteUnlock(p);
    else
        rwlockReadUnlock(p);
    return 0;
}
static int b_pthread_rwlock_timedrdlock(void* p, const struct timespec* abs) {
    while (!rwlockTryReadLock(p)) {
        if (!ns_until(0, abs)) return L_ETIMEDOUT;
        svcSleepThread(100000);
    }
    return 0;
}
static int b_pthread_rwlock_timedwrlock(void* p, const struct timespec* abs) {
    while (!rwlockTryWriteLock(p)) {
        if (!ns_until(0, abs)) return L_ETIMEDOUT;
        svcSleepThread(100000);
    }
    return 0;
}
static int b_pthread_rwlockattr_init(long* a) { *a = 0; return 0; }
static int b_pthread_rwlockattr_destroy(long* a) { (void)a; return 0; }

// ---- once ----

static int b_pthread_once(int* once, void (*fn)(void)) {
    // 0: not run, 1: running, 2: done
    int s = __atomic_load_n(once, __ATOMIC_ACQUIRE);
    if (s == 2) return 0;
    int expect = 0;
    if (__atomic_compare_exchange_n(once, &expect, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        fn();
        __atomic_store_n(once, 2, __ATOMIC_RELEASE);
        svcSignalToAddress(once, SignalType_Signal, 0, -1);
        return 0;
    }
    while (__atomic_load_n(once, __ATOMIC_ACQUIRE) != 2) svcWaitForAddress(once, ArbitrationType_WaitIfEqual, 1, 1000000);
    return 0;
}

// ---- thread-specific data ----

static struct {
    bool used;
    void (*dtor)(void*);
} g_keys[BIONIC_MAX_KEYS];
static Mutex g_keys_lock;

static int b_pthread_key_create(int* key, void (*dtor)(void*)) {
    mutexLock(&g_keys_lock);
    for (int i = 0; i < BIONIC_MAX_KEYS; i++)
        if (!g_keys[i].used) {
            g_keys[i].used = true;
            g_keys[i].dtor = dtor;
            mutexUnlock(&g_keys_lock);
            // a reused key reads NULL on every thread
            mutexLock(&g_threads_lock);
            for (BThread* t = g_threads; t; t = t->next) t->key_values[i] = NULL;
            mutexUnlock(&g_threads_lock);
            *key = i;
            return 0;
        }
    mutexUnlock(&g_keys_lock);
    return L_EAGAIN;
}
static int b_pthread_key_delete(int key) {
    if (key < 0 || key >= BIONIC_MAX_KEYS || !g_keys[key].used) return L_EINVAL;
    g_keys[key].used = false;
    return 0;
}
static void* b_pthread_getspecific(int key) {
    return key >= 0 && key < BIONIC_MAX_KEYS ? bthread_self()->key_values[key] : NULL;
}
static int b_pthread_setspecific(int key, const void* v) {
    if (key < 0 || key >= BIONIC_MAX_KEYS || !g_keys[key].used) return L_EINVAL;
    bthread_self()->key_values[key] = (void*)v;
    return 0;
}

static void run_key_destructors(BThread* t) {
    for (int round = 0; round < 4; round++) {
        bool any = false;
        for (int i = 0; i < BIONIC_MAX_KEYS; i++) {
            void* v = t->key_values[i];
            if (v && g_keys[i].used && g_keys[i].dtor) {
                t->key_values[i] = NULL;
                g_keys[i].dtor(v);
                any = true;
            }
        }
        if (!any) break;
    }
}

// ---- attributes (bionic's pthread_attr_t) ----

typedef struct {
    uint32_t flags;
    void* stack_base;
    size_t stack_size;
    size_t guard_size;
    int32_t sched_policy;
    int32_t sched_priority;
} BAttr;
_Static_assert(sizeof(BAttr) <= 56, "pthread_attr_t is 56 bytes");
enum { ATTR_DETACHED = 1, DEFAULT_STACK = 1024 * 1024 };

static int b_pthread_attr_init(BAttr* a) {
    memset(a, 0, 56);
    a->stack_size = DEFAULT_STACK;
    a->guard_size = 0x1000;
    return 0;
}
static int b_pthread_attr_destroy(BAttr* a) { (void)a; return 0; }
static int b_pthread_attr_setdetachstate(BAttr* a, int s) {
    a->flags = s ? (a->flags | ATTR_DETACHED) : (a->flags & ~ATTR_DETACHED);
    return 0;
}
static int b_pthread_attr_getdetachstate(const BAttr* a, int* s) { *s = (a->flags & ATTR_DETACHED) ? 1 : 0; return 0; }
static int b_pthread_attr_setstacksize(BAttr* a, size_t s) { a->stack_size = s; return 0; }
static int b_pthread_attr_getstacksize(const BAttr* a, size_t* s) { *s = a->stack_size; return 0; }
static int b_pthread_attr_setstack(BAttr* a, void* base, size_t size) { a->stack_base = base; a->stack_size = size; return 0; }
static int b_pthread_attr_getstack(const BAttr* a, void** base, size_t* size) {
    *base = a->stack_base;
    *size = a->stack_size;
    return 0;
}
static int b_pthread_attr_setguardsize(BAttr* a, size_t s) { a->guard_size = s; return 0; }
static int b_pthread_attr_getguardsize(const BAttr* a, size_t* s) { *s = a->guard_size; return 0; }
static int b_pthread_attr_setschedpolicy(BAttr* a, int p) { a->sched_policy = p; return 0; }
static int b_pthread_attr_getschedpolicy(const BAttr* a, int* p) { *p = a->sched_policy; return 0; }
static int b_pthread_attr_setschedparam(BAttr* a, const int* prio) { a->sched_priority = *prio; return 0; }
static int b_pthread_attr_getschedparam(const BAttr* a, int* prio) { *prio = a->sched_priority; return 0; }
static int b_pthread_attr_setscope(BAttr* a, int s) { (void)a; (void)s; return 0; }
static int b_pthread_attr_setinheritsched(BAttr* a, int s) { (void)a; (void)s; return 0; }

// ---- threads ----

static BThread* g_zombies; // detached threads that ended: their libnx threads are closed by the next create
static Mutex g_zombies_lock;

static void reap_zombies(void) {
    mutexLock(&g_zombies_lock);
    BThread* z = g_zombies;
    g_zombies = NULL;
    mutexUnlock(&g_zombies_lock);
    while (z) {
        BThread* next = z->next;
        threadWaitForExit(&z->nx);
        threadClose(&z->nx);
        free(z);
        z = next;
    }
}

// a detached thread that ended: closed (after its libnx thread has really returned) by the next create
static void zombie(BThread* t) {
    mutexLock(&g_zombies_lock);
    t->next = g_zombies;
    g_zombies = t;
    mutexUnlock(&g_zombies_lock);
}

static void thread_entry(void* arg) {
    BThread* t = arg;
    t_self = t;
    t->tls = bionic_tls_install();
    if (t->tls) t->tls[BIONIC_TLS_SLOT_THREAD_ID] = (uint64_t)(uintptr_t)t;
    if (!setjmp(t->exit_jmp)) t->retval = t->start(t->arg);
    run_key_destructors(t);
    unregister_thread(t);
    if (__atomic_fetch_or(&t->state, BT_EXITED, __ATOMIC_ACQ_REL) & BT_DETACHED) zombie(t);
}

static int b_pthread_create(BThread** out, const BAttr* attr, void* (*start)(void*), void* arg) {
    reap_zombies();
    BThread* t = calloc(1, sizeof *t);
    if (!t) return L_EAGAIN;
    t->magic = BTHREAD_MAGIC;
    t->tid = __atomic_fetch_add(&g_next_tid, 1, __ATOMIC_RELAXED);
    t->start = start;
    t->arg = arg;
    t->state = attr && (attr->flags & ATTR_DETACHED) ? BT_DETACHED : 0;
    size_t stack = attr && attr->stack_size ? attr->stack_size : DEFAULT_STACK;
    stack = (stack + 0xFFF) & ~(size_t)0xFFF;
    if (stack < 0x10000) stack = 0x10000;
    // Priority 59 is the one Horizon time-slices on the application's cores (every 10 ms, kern_k_dpc_manager.cpp);
    // threads of any other priority run until they wait or yield. Unity's threads were made at 0x2C, and a thread
    // that spun (waiting on a flag another thread of its core would set) held its core for good: the game froze on a
    // black screen until a debugger's attach shuffled the queues. Each thread starts on the next of the three
    // application cores and may move to an idle one
    int core = __atomic_fetch_add(&g_next_core, 1, __ATOMIC_RELAXED) % 3;
    Result rc = threadCreate(&t->nx, thread_entry, t, NULL, stack, GUEST_THREAD_PRIORITY, core);
    if (R_SUCCEEDED(rc)) svcSetThreadCoreMask(t->nx.handle, core, 0x7);
    if (R_FAILED(rc)) {
        BLOG("bionic: pthread_create: threadCreate(%zu bytes) = 0x%x\n", stack, rc);
        free(t);
        return L_EAGAIN;
    }
    t->own_nx = true;
    t->nx_handle = t->nx.handle;
    mutexInit(&t->sig_lock);
    condvarInit(&t->sig_cv);
    t->stack_base = t->nx.stack_mirror;
    t->stack_size = t->nx.stack_sz;
    register_thread(t);
    rc = threadStart(&t->nx);
    if (R_FAILED(rc)) {
        unregister_thread(t);
        threadClose(&t->nx);
        free(t);
        return L_EAGAIN;
    }
    *out = t;
    return 0;
}

static int b_pthread_join(BThread* t, void** ret) {
    if (!t || t->magic != BTHREAD_MAGIC || !t->own_nx) return L_ESRCH;
    if (t == t_self) return L_EDEADLK;
    threadWaitForExit(&t->nx);
    threadClose(&t->nx);
    if (ret) *ret = t->retval;
    t->magic = 0;
    free(t);
    return 0;
}

static int b_pthread_detach(BThread* t) {
    if (!t || t->magic != BTHREAD_MAGIC) return L_ESRCH;
    // it ended before it was detached: no zombie entry was made, so make it here
    if ((__atomic_fetch_or(&t->state, BT_DETACHED, __ATOMIC_ACQ_REL) & BT_EXITED) && t->own_nx) zombie(t);
    return 0;
}

static void b_pthread_exit(void* retval) {
    BThread* t = bthread_self();
    t->retval = retval;
    if (t->own_nx) longjmp(t->exit_jmp, 1);
    BLOG("bionic: pthread_exit on a thread the layer did not start (tid %d): ignored\n", t->tid);
    for (;;) svcSleepThread(1000000000ll);
}

static BThread* b_pthread_self(void) { return bthread_self(); }
static int b_pthread_equal(BThread* a, BThread* b) { return a == b; }

static int b_pthread_getattr_np(BThread* t, BAttr* a) {
    b_pthread_attr_init(a);
    a->stack_base = t->stack_base;
    a->stack_size = t->stack_size;
    if (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & BT_DETACHED) a->flags |= ATTR_DETACHED;
    return 0;
}

static int b_pthread_getschedparam(BThread* t, int* policy, int* prio) {
    (void)t;
    *policy = 0;
    *prio = 0;
    return 0;
}
static int b_pthread_setschedparam(BThread* t, int policy, const int* prio) {
    (void)t; (void)policy; (void)prio;
    return 0;
}
static int b_pthread_setschedprio(BThread* t, int prio) { (void)t; (void)prio; return 0; }

// ---- signals: Horizon stop-the-world delivery for Boehm GC (SIGPWR / SIGXCPU) ----

static void invoke_sig_handler(void* fn, int sig) {
    uint8_t siginfo[128];
    uint8_t ucontext[4560];
    memset(siginfo, 0, sizeof siginfo);
    memset(ucontext, 0, sizeof ucontext);
    typedef void (*SigActionFn)(int, void*, void*);
    ((SigActionFn)fn)(sig, siginfo, ucontext);
}

static void call_on_target_stack(void* fn, int sig, void* info, void* uctx, uintptr_t new_sp) {
    register int       r0 asm("x0") = sig;
    register void*     r1 asm("x1") = info;
    register void*     r2 asm("x2") = uctx;
    register void*     r9 asm("x9") = fn;
    register uintptr_t r10 asm("x10") = new_sp;
    asm volatile(
        "mov x19, sp\n"
        "mov sp, %[nsp]\n"
        "blr %[fn]\n"
        "mov sp, x19\n"
        : "+r"(r0), "+r"(r1), "+r"(r2)
        : [fn] "r"(r9), [nsp] "r"(r10)
        : "x3", "x4", "x5", "x6", "x7", "x8", "x11", "x12", "x13", "x14", "x15",
          "x16", "x17", "x18", "x19", "x30", "memory", "cc",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31"
    );
}

int bthread_sigsuspend(void) {
    BThread* t = bthread_self();
    mutexLock(&t->sig_lock);
    while (t->sig_wake_sig == 0) {
        condvarWait(&t->sig_cv, &t->sig_lock);
    }
    int wake_sig = t->sig_wake_sig;
    mutexUnlock(&t->sig_lock);

    void* fn = bsignal_handler(wake_sig, NULL);
    if (fn && fn != (void*)1) {
        invoke_sig_handler(fn, wake_sig);
    }
    return berr(L_EINTR);
}

#define SIG_POOL_MAX   32
#define SIG_STACK_SIZE (64 * 1024)

typedef struct SigHelperJob {
    Thread               thread;
    CondVar              cv;    // the worker waits here for state 2
    BThread*             target;
    int                  sig;
    void*                fn;
    ThreadContext        ctx;
    int                  state; // 0 = free, 1 = taken (being filled in), 2 = go: the worker runs it, then sets 0
} SigHelperJob;

static SigHelperJob g_sig_pool[SIG_POOL_MAX];
static _Alignas(0x1000) uint8_t g_sig_stacks[SIG_POOL_MAX][SIG_STACK_SIZE];
static Mutex g_sig_pool_lock;

// The helpers are persistent threads, started once before the first pause. libnx's threadCreate/threadClose take
// virtmemLock and libnx's thread-list mutex; a guest thread paused by Boehm GC while it holds one of those (inside
// bionic's mmap, or while creating a thread) would deadlock the GC thread forever if it created or closed a helper while
// any thread is paused. So nothing here creates, closes or joins a thread once the world starts stopping.
static void sig_helper_entry(void* raw);
static bool g_sig_pool_ready;

static void sig_worker_main(void* raw) {
    SigHelperJob* j = (SigHelperJob*)raw;
    for (;;) {
        mutexLock(&g_sig_pool_lock);
        while (j->state != 2) condvarWait(&j->cv, &g_sig_pool_lock);
        mutexUnlock(&g_sig_pool_lock);
        sig_helper_entry(j);
        mutexLock(&g_sig_pool_lock);
        j->state = 0;
        mutexUnlock(&g_sig_pool_lock);
    }
}

// start every helper; called by pthread_kill only while it has not paused anything yet
static void start_sig_pool(void) {
    if (__atomic_load_n(&g_sig_pool_ready, __ATOMIC_ACQUIRE)) return;
    mutexLock(&g_sig_pool_lock);
    if (!g_sig_pool_ready) {
        for (int i = 0; i < SIG_POOL_MAX; i++) {
            SigHelperJob* j = &g_sig_pool[i];
            condvarInit(&j->cv);
            j->state = 3; // 3 = no worker
            if (R_SUCCEEDED(threadCreate(&j->thread, sig_worker_main, j, g_sig_stacks[i], SIG_STACK_SIZE, 0x2B, -2))) {
                j->state = 0;
                if (R_FAILED(threadStart(&j->thread))) {
                    threadClose(&j->thread);
                    j->state = 3;
                }
            }
        }
        __atomic_store_n(&g_sig_pool_ready, true, __ATOMIC_RELEASE);
    }
    mutexUnlock(&g_sig_pool_lock);
}

// world-stop time for b_prof.c: from the first thread paused to the last one resumed
static int g_paused_now;
static uint64_t g_stw_start, g_stw_last_pause, g_stw_first_wake;
static int g_stw_npaused, g_stw_collector;
BionicStwRecord g_bionic_stw_ring[64];
uint32_t g_bionic_stw_ring_head;
static void stw_paused(void) {
    uint64_t now = armGetSystemTick();
    if (__atomic_fetch_add(&g_paused_now, 1, __ATOMIC_ACQ_REL) == 0) {
        g_stw_start = now;
        g_stw_first_wake = 0;
        g_stw_npaused = 0;
        g_stw_collector = bthread_self()->tid;
    }
    g_stw_last_pause = now;
    g_stw_npaused++;
}
// whether Boehm GC (or Unity's liveness pass) has guest threads stopped right now (m4's CPU boost watches it)
bool bionic_world_stopped(void) { return __atomic_load_n(&g_paused_now, __ATOMIC_ACQUIRE) > 0; }

static void stw_waking(void) {
    if (!g_stw_first_wake) g_stw_first_wake = armGetSystemTick();
}
static void stw_resumed(void) {
    if (__atomic_sub_fetch(&g_paused_now, 1, __ATOMIC_ACQ_REL) == 0 && g_bionic_prof) {
        uint64_t end = armGetSystemTick();
        uint64_t wake = g_stw_first_wake ? g_stw_first_wake : end;
        BionicStwRecord r = {
            .start_ms = armTicksToNs(g_stw_start) / 1000000ull,
            .suspend_us = (uint32_t)(armTicksToNs(g_stw_last_pause - g_stw_start) / 1000),
            .mark_us = (uint32_t)(armTicksToNs(wake - g_stw_last_pause) / 1000),
            .resume_us = (uint32_t)(armTicksToNs(end - wake) / 1000),
            .threads = (uint16_t)g_stw_npaused,
            .collector = g_stw_collector,
        };
        g_bionic_stw_ring[__atomic_fetch_add(&g_bionic_stw_ring_head, 1, __ATOMIC_ACQ_REL) % 64] = r;
        __atomic_add_fetch(&g_bionic_prof_stw_count, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_bionic_prof_stw_ns, armTicksToNs(armGetSystemTick() - g_stw_start), __ATOMIC_RELAXED);
    }
}

static SigHelperJob* alloc_sig_job(void) {
    mutexLock(&g_sig_pool_lock);
    for (int i = 0; i < SIG_POOL_MAX; i++) {
        if (g_sig_pool[i].state == 0) {
            g_sig_pool[i].state = 1;
            mutexUnlock(&g_sig_pool_lock);
            return &g_sig_pool[i];
        }
    }
    mutexUnlock(&g_sig_pool_lock);
    return NULL;
}

static void sig_helper_entry(void* raw) {
    SigHelperJob* j = (SigHelperJob*)raw;
    BThread* t = j->target;

    // Impersonate target thread's bionic identity & TLS while target is paused by the kernel
    BThread* saved_self = t_self;
    uint64_t saved_tp = tpidr_el0_read();
    t_self = t;
    if (t->tls) tpidr_el0_write((uint64_t)(uintptr_t)t->tls);

    uint8_t siginfo[128];
    uint8_t ucontext[4560];
    memset(siginfo, 0, sizeof siginfo);
    memset(ucontext, 0, sizeof ucontext);

    // Run handler on target's paused stack (with its saved GPRs pushed below ctx.sp so Boehm GC scans them)
    uintptr_t lo = (uintptr_t)t->stack_base;
    uintptr_t hi = lo + t->stack_size;
    uintptr_t sp = (uintptr_t)j->ctx.sp;
    if (lo && sp > lo + 8192 && sp <= hi) {
        uintptr_t regs_addr = (sp - sizeof(j->ctx.cpu_gprs)) & ~(uintptr_t)15;
        memcpy((void*)regs_addr, j->ctx.cpu_gprs, sizeof(j->ctx.cpu_gprs));
        uintptr_t new_sp = (regs_addr - 64) & ~(uintptr_t)15;
        call_on_target_stack(j->fn, j->sig, siginfo, ucontext, new_sp);
    } else {
        typedef void (*SigActionFn)(int, void*, void*);
        ((SigActionFn)j->fn)(j->sig, siginfo, ucontext);
    }

    // Restore helper thread identity
    t_self = saved_self;
    tpidr_el0_write(saved_tp);

    mutexLock(&t->sig_lock);
    bool was_woken = (t->sig_wake_sig != 0);
    t->sig_helper_done = true;
    if (!was_woken) {
        // One-shot signal (handler didn't call sigsuspend): resume target directly
        t->sig_paused = false;
        svcSetThreadActivity(t->nx_handle, ThreadActivity_Runnable);
        stw_resumed();
    }
    condvarWakeAll(&t->sig_cv);
    mutexUnlock(&t->sig_lock);

}

static int b_pthread_kill(BThread* t, int sig) {
    if (!t || t->magic != BTHREAD_MAGIC) return L_ESRCH;
    if (sig == 0) return (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & BT_EXITED) ? L_ESRCH : 0;
    if (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & BT_EXITED) return L_ESRCH;

    void* fn = bsignal_handler(sig, NULL);
    if (!fn || fn == (void*)1) return 0;

    if (t == bthread_self()) {
        invoke_sig_handler(fn, sig);
        return 0;
    }

    mutexLock(&t->sig_lock);
    if (t->sig_paused) {
        // Target is already paused in sigsuspend (e.g. Boehm GC sending SIGXCPU to resume):
        stw_waking();
        t->sig_wake_sig = sig;
        condvarWakeAll(&t->sig_cv);
        while (!t->sig_helper_done) {
            condvarWait(&t->sig_cv, &t->sig_lock);
        }
        t->sig_paused = false;
        t->sig_wake_sig = 0;
        t->sig_helper_done = false;
        svcSetThreadActivity(t->nx_handle, ThreadActivity_Runnable);
        stw_resumed();
        mutexUnlock(&t->sig_lock);
        return 0;
    }

    // Target is running (e.g. Boehm GC sending SIGPWR to suspend). Take a helper from the pool: no malloc, no thread
    // creation, nothing that takes a lock a paused thread may hold. The pool starts on the first suspend, when nothing is
    // paused yet (sig_lock is dropped meanwhile, since starting threads takes libnx's locks).
    if (!__atomic_load_n(&g_sig_pool_ready, __ATOMIC_ACQUIRE)) {
        mutexUnlock(&t->sig_lock);
        start_sig_pool();
        mutexLock(&t->sig_lock);
        if (t->sig_paused) { // cannot happen (one GC thread sends these), but never pause twice
            mutexUnlock(&t->sig_lock);
            return 0;
        }
    }
    SigHelperJob* job = alloc_sig_job();
    if (!job) {
        mutexUnlock(&t->sig_lock);
        return L_EAGAIN;
    }
    Result rc = svcSetThreadActivity(t->nx_handle, ThreadActivity_Paused);
    if (R_SUCCEEDED(rc)) stw_paused();
    if (R_FAILED(rc)) {
        mutexLock(&g_sig_pool_lock);
        job->state = 0;
        mutexUnlock(&g_sig_pool_lock);
        mutexUnlock(&t->sig_lock);
        return 0;
    }
    job->target = t;
    job->sig = sig;
    job->fn = fn;
    svcGetThreadContext3(&job->ctx, t->nx_handle);

    t->sig_paused = true;
    t->sig_wake_sig = 0;
    t->sig_helper_done = false;
    mutexUnlock(&t->sig_lock);

    mutexLock(&g_sig_pool_lock);
    job->state = 2;
    condvarWakeAll(&job->cv);
    mutexUnlock(&g_sig_pool_lock);
    return 0;
}

static int b_pthread_sigmask(int how, const void* set, void* old) {
    (void)how; (void)set;
    if (old) memset(old, 0, 8);
    return 0;
}

static int b_pthread_setname_np(BThread* t, const char* name) {
    if (t && t->magic == BTHREAD_MAGIC) snprintf(t->name, sizeof t->name, "%s", name);
    return 0;
}
static int b_pthread_getname_np(BThread* t, char* buf, size_t len) {
    snprintf(buf, len, "%s", t && t->magic == BTHREAD_MAGIC ? t->name : "");
    return 0;
}
static int b_pthread_gettid_np(BThread* t) { return t && t->magic == BTHREAD_MAGIC ? t->tid : -1; }

static int b_gettid(void) { return bthread_self()->tid; }

// ---- semaphores (bionic's sem_t is 16 bytes, as libnx's Semaphore) ----

_Static_assert(sizeof(Semaphore) <= 16, "sem_t is 16 bytes");
static int b_sem_init(Semaphore* s, int pshared, unsigned value) {
    (void)pshared;
    semaphoreInit(s, value);
    return 0;
}
static int b_sem_destroy(Semaphore* s) { (void)s; return 0; }
static int b_sem_post(Semaphore* s) { semaphoreSignal(s); return 0; }
static int b_sem_wait(Semaphore* s) { semaphoreWait(s); return 0; }
static int b_sem_trywait(Semaphore* s) { return semaphoreTryWait(s) ? 0 : berr(L_EAGAIN); }
static int b_sem_timedwait(Semaphore* s, const struct timespec* abs) {
    while (!semaphoreTryWait(s)) {
        if (!ns_until(0, abs)) return berr(L_ETIMEDOUT);
        svcSleepThread(200000);
    }
    return 0;
}
static int b_sem_getvalue(Semaphore* s, int* v) {
    *v = (int)__atomic_load_n(&s->count, __ATOMIC_RELAXED);
    return 0;
}

// ---- futex and syscall ----

enum { FUTEX_WAIT = 0, FUTEX_WAKE = 1, FUTEX_WAIT_BITSET = 9, FUTEX_WAKE_BITSET = 10, FUTEX_CMD_MASK = 0x7F,
       FUTEX_CLOCK_REALTIME = 256 };

static long futex(int* addr, int op, int val, const struct timespec* ts) {
    int cmd = op & FUTEX_CMD_MASK;
    if (cmd == FUTEX_WAKE || cmd == FUTEX_WAKE_BITSET) {
        svcSignalToAddress(addr, SignalType_Signal, 0, val > 0x7FFFFFFF ? -1 : val);
        return 0; // how many woke is not reported by the kernel; callers only test for errors
    }
    if (cmd == FUTEX_WAIT || cmd == FUTEX_WAIT_BITSET) {
        int64_t timeout = -1;
        if (ts) {
            if (cmd == FUTEX_WAIT)
                timeout = (int64_t)ts->tv_sec * 1000000000ll + ts->tv_nsec; // relative
            else
                timeout = ns_until((op & FUTEX_CLOCK_REALTIME) ? 0 : 1, ts); // absolute
        }
        Result rc = svcWaitForAddress(addr, ArbitrationType_WaitIfEqual, val, timeout);
        if (R_SUCCEEDED(rc)) return 0;
        if (TIMED_OUT(rc)) return berr(L_ETIMEDOUT);
        return berr(L_EAGAIN); // the value had changed
    }
    return berr(L_ENOSYS);
}

static long b_syscall(long nr, ...) {
    va_list a;
    va_start(a, nr);
    long x0 = va_arg(a, long), x1 = va_arg(a, long), x2 = va_arg(a, long), x3 = va_arg(a, long);
    va_end(a);
    switch (nr) {
    case 98: return futex((int*)x0, (int)x1, (int)x2, (const struct timespec*)x3); // futex
    case 178: return b_gettid();                                                     // gettid
    case 172: return 4242;                                                           // getpid
    case 124: svcSleepThread(0); return 0;                                           // sched_yield
    case 278: randomGet((void*)x0, (size_t)x1); return x1;                           // getrandom
    case 283: return 0;                                                              // membarrier
    }
    static int warned;
    if (warned++ < 16) BLOG("bionic: syscall(%ld) not supported\n", nr);
    return berr(L_ENOSYS);
}

// ---- sched ----

static int b_sched_yield(void) { svcSleepThread(0); return 0; }
static int b_sched_get_priority_min(int p) { (void)p; return 0; }
static int b_sched_get_priority_max(int p) { (void)p; return 0; }
static int b_sched_getcpu(void) { return svcGetCurrentProcessorNumber(); }
static int b_sched_setaffinity(int pid, size_t size, const void* set) { (void)pid; (void)size; (void)set; return 0; }
static int b_sched_getaffinity(int pid, size_t size, void* set) {
    (void)pid;
    memset(set, 0, size);
    if (size) ((unsigned char*)set)[0] = 0x7;
    return 0;
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_thread_symbols[] = {
    F(pthread_mutexattr_init), F(pthread_mutexattr_destroy), F(pthread_mutexattr_settype),
    F(pthread_mutexattr_gettype), F(pthread_mutexattr_setpshared), F(pthread_mutex_init), F(pthread_mutex_destroy),
    F(pthread_mutex_lock), F(pthread_mutex_trylock), F(pthread_mutex_unlock), F(pthread_mutex_timedlock),
    F(pthread_condattr_init), F(pthread_condattr_destroy), F(pthread_condattr_setclock), F(pthread_condattr_getclock),
    F(pthread_condattr_setpshared), F(pthread_cond_init), F(pthread_cond_destroy), F(pthread_cond_signal),
    F(pthread_cond_broadcast), F(pthread_cond_wait), F(pthread_cond_timedwait), F(pthread_cond_timedwait_monotonic_np),
    F(pthread_cond_timedwait_relative_np), F(pthread_cond_clockwait), F(pthread_rwlock_init),
    F(pthread_rwlock_destroy), F(pthread_rwlock_rdlock), F(pthread_rwlock_wrlock), F(pthread_rwlock_tryrdlock),
    F(pthread_rwlock_trywrlock), F(pthread_rwlock_unlock), F(pthread_rwlock_timedrdlock),
    F(pthread_rwlock_timedwrlock), F(pthread_rwlockattr_init), F(pthread_rwlockattr_destroy), F(pthread_once),
    F(pthread_key_create), F(pthread_key_delete), F(pthread_getspecific), F(pthread_setspecific),
    F(pthread_attr_init), F(pthread_attr_destroy), F(pthread_attr_setdetachstate), F(pthread_attr_getdetachstate),
    F(pthread_attr_setstacksize), F(pthread_attr_getstacksize), F(pthread_attr_setstack), F(pthread_attr_getstack),
    F(pthread_attr_setguardsize), F(pthread_attr_getguardsize), F(pthread_attr_setschedpolicy),
    F(pthread_attr_getschedpolicy), F(pthread_attr_setschedparam), F(pthread_attr_getschedparam),
    F(pthread_attr_setscope), F(pthread_attr_setinheritsched), F(pthread_create), F(pthread_join), F(pthread_detach),
    F(pthread_exit), F(pthread_self), F(pthread_equal), F(pthread_getattr_np), F(pthread_getschedparam),
    F(pthread_setschedparam), F(pthread_setschedprio), F(pthread_kill), F(pthread_sigmask), F(pthread_setname_np),
    F(pthread_getname_np), F(pthread_gettid_np), F(gettid), F(sem_init), F(sem_destroy), F(sem_post), F(sem_wait),
    F(sem_trywait), F(sem_timedwait), F(sem_getvalue), F(syscall), F(sched_yield), F(sched_get_priority_min),
    F(sched_get_priority_max), F(sched_getcpu), F(sched_setaffinity), F(sched_getaffinity),
    {NULL, NULL},
};
