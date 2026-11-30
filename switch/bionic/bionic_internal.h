// SPDX-License-Identifier: MIT
// Shared by the layer's files: the configuration, the per-thread record, the guest's errno and logging.
#pragma once

#include <switch.h>

#include <errno.h>
#include <setjmp.h>
#include <stdint.h>

#include "bionic.h"

extern BionicConfig g_bionic;

#define BLOG(...)                                       \
    do {                                                \
        if (g_bionic.log) g_bionic.log(__VA_ARGS__);    \
    } while (0)

// Linux's errno numbers the shims return (bionic's are Linux's)
enum {
    L_EPERM = 1, L_ENOENT = 2, L_ESRCH = 3, L_EINTR = 4, L_EIO = 5, L_EBADF = 9, L_EAGAIN = 11, L_ENOMEM = 12,
    L_EACCES = 13, L_EFAULT = 14, L_EBUSY = 16, L_EEXIST = 17, L_ENOTDIR = 20, L_EISDIR = 21, L_EINVAL = 22,
    L_EMFILE = 24, L_ENOTTY = 25, L_ENOSPC = 28, L_ESPIPE = 29, L_ERANGE = 34, L_EDEADLK = 35, L_ENAMETOOLONG = 36,
    L_ENOSYS = 38, L_ENOTEMPTY = 39, L_ENOTSUP = 95, L_EOPNOTSUPP = 95, L_EAFNOSUPPORT = 97, L_ETIMEDOUT = 110,
};

enum { BIONIC_MAX_KEYS = 256 };

// one per host thread that runs guest code
typedef struct BThread {
    uint32_t magic;
    int tid;
    int guest_errno;
    Thread nx;                   // libnx's thread, for the ones pthread_create made
    Handle nx_handle;            // Horizon thread handle (for svcSetThreadActivity / svcGetThreadContext3)
    bool own_nx;                 // nx is ours to wait for and close
    uint32_t state;              // BT_EXITED | BT_DETACHED, atomically: whoever sets the second one reaps
    Mutex sig_lock;
    CondVar sig_cv;
    bool sig_paused;
    int sig_wake_sig;
    bool sig_helper_done;
    void* (*start)(void*);
    void* arg;
    void* retval;
    jmp_buf exit_jmp;            // pthread_exit returns here
    uint64_t* tls;               // bionic's TLS block (TPIDR_EL0)
    void* stack_base;
    size_t stack_size;
    void* key_values[BIONIC_MAX_KEYS];
    char name[16];
    struct BThread* next;        // every record, for pthread_kill / gettid lookups
} BThread;

#define BTHREAD_MAGIC 0x42544852u
enum { BT_EXITED = 1, BT_DETACHED = 2 };

BThread* bthread_self(void);
void* bsignal_handler(int sig, uint32_t* out_flags);
int bthread_sigsuspend(void);

// sets the calling thread's guest errno from a host one; returns -1 for the usual "return -1" shims
static inline int berr_host(int host_errno) {
    *bionic_errno_slot() = bionic_errno_to_linux(host_errno);
    return -1;
}
static inline int berr(int linux_errno) {
    *bionic_errno_slot() = linux_errno;
    return -1;
}

// the per-file symbol tables, ended by a NULL name; b_table.c joins them
// b_fs.c -> b_stdio.c / b_mem.c / main.c: RAM-backed SQLite .db/.mdb cache hooks
void bionic_db_on_rename(const char* old_host, const char* new_host);
bool bionic_db_read_at(int fd, void* dst, size_t len, off_t off, size_t* out_read);
void bionic_db_flush_all(void);
// Thread priorities. Horizon time-slices one priority only, 59 on cores 0-2 (every 10 ms); threads of any other
// priority run until they wait. Unity's threads, the main one included, run at 59, so one that spins hands its core
// on within 10 ms (one at a higher priority that spun held it for good: a black screen until a debugger reshuffled
// the queues). A thread that does network I/O is raised to BIONIC_IO_PRIORITY the first time it reads a socket or
// polls: it waits nearly all the time, and at 59 each wake-up queued for the others' slices, ~10 ms for every read
enum { BIONIC_GUEST_PRIORITY = 59, BIONIC_IO_PRIORITY = 0x2C };
// b_net.c: network diagnostics. read()/write()/close() on a socket go through b_fs.c, which reports them here
bool bionic_net_is_socket(int fd);
void bionic_net_note_rx(int fd, ssize_t n, uint64_t ns);
void bionic_net_note_tx(int fd, ssize_t n);
void bionic_net_note_close(int fd);
// file-write diagnostics (b_stdio.c, b_fs.c), reported with the network's (bionic_net_diag_report)
typedef struct {
    _Atomic uint64_t fwrite_calls, fwrite_bytes, fflush_calls, write_calls, write_bytes, pwrite_calls, fopen_w;
} BionicWriteStats;
extern BionicWriteStats g_bionic_wstats;
void bionic_net_call_begin(void); // around a bsd call: how many are in flight at once
void bionic_net_call_end(void);

extern const SoSymbol b_thread_symbols[];
extern const SoSymbol b_stdio_symbols[];
extern const SoSymbol b_fs_symbols[];
extern const SoSymbol b_time_symbols[];
extern const SoSymbol b_mem_symbols[];
extern const SoSymbol b_dl_symbols[];
extern const SoSymbol b_misc_symbols[];
extern const SoSymbol b_net_symbols[];
extern const SoSymbol b_pass_symbols[];
extern const SoSymbol b_stub_symbols[];

// the FILE* the guest holds for its standard streams (b_stdio.c), turned into the host's
#include <stdio.h>
FILE* bfile(FILE* guest);

// ---- profiling (b_prof.c): off unless the flag file exists at startup ----
typedef struct {
    uint64_t calls, ns, bytes;
} BionicProfCounter;
enum { BPROF_OPEN, BPROF_STAT, BPROF_READ, BPROF_OPENDIR, BPROF_READDIR, BPROF_WRITE, BPROF_FS_KINDS };
extern bool g_bionic_prof;
extern BionicProfCounter g_bionic_prof_fs[BPROF_FS_KINDS];
extern uint64_t g_bionic_prof_stw_count, g_bionic_prof_stw_ns;
// one Boehm GC world stop, split in phases (b_thread.c writes, b_prof.c prints)
typedef struct {
    uint64_t start_ms;
    uint32_t suspend_us, mark_us, resume_us; // first pause..last pause, ..first wake, ..last resume
    uint16_t threads;
    int collector;
} BionicStwRecord;
extern BionicStwRecord g_bionic_stw_ring[64];
extern uint32_t g_bionic_stw_ring_head;
// open/stat time by the folder under files/ they name (bionic_host_path classifies; b_open/b_stat add)
enum { BPROF_DIR_A, BPROF_DIR_V, BPROF_DIR_S, BPROF_DIR_B, BPROF_DIR_M, BPROF_DIR_MANIFEST, BPROF_DIR_OTHER, BPROF_DIRS };
extern BionicProfCounter g_bionic_prof_dir[2][BPROF_DIRS]; // [0] open, [1] stat
extern __thread int t_bionic_prof_dir;
#define BPROF_DIR(which, t0)                                                                                 \
    do {                                                                                                     \
        if (g_bionic_prof) {                                                                                 \
            BionicProfCounter* c_ = &g_bionic_prof_dir[which][t_bionic_prof_dir];                           \
            __atomic_add_fetch(&c_->calls, 1, __ATOMIC_RELAXED);                                             \
            __atomic_add_fetch(&c_->ns, armTicksToNs(armGetSystemTick() - (t0)), __ATOMIC_RELAXED);         \
        }                                                                                                    \
    } while (0)
BThread* bthread_list_trylock(void); // (BThread*)1 when the lock is busy; else the head, locked
void bthread_list_unlock(void);
// time a host filesystem call: t0 = BPROF_T0(); ...; BPROF_FS(BPROF_READ, t0, bytes);
#define BPROF_T0() (g_bionic_prof ? armGetSystemTick() : 0)
#define BPROF_FS(kind, t0, nbytes)                                                                         \
    do {                                                                                                   \
        if (g_bionic_prof) {                                                                               \
            __atomic_add_fetch(&g_bionic_prof_fs[kind].calls, 1, __ATOMIC_RELAXED);                        \
            __atomic_add_fetch(&g_bionic_prof_fs[kind].ns, armTicksToNs(armGetSystemTick() - (t0)),      \
                               __ATOMIC_RELAXED);                                                          \
            if ((int64_t)(nbytes) > 0)                                                                     \
                __atomic_add_fetch(&g_bionic_prof_fs[kind].bytes, (uint64_t)(nbytes), __ATOMIC_RELAXED);   \
        }                                                                                                  \
    } while (0)
