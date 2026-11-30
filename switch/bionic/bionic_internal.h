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
