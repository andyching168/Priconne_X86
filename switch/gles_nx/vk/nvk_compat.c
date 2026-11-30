// SPDX-License-Identifier: GPL-3.0-or-later
// The POSIX pieces nxvk's static Mesa calls that newlib / libnx leave out (from switch/nvk_smoke, MIT, same authors).
// Mesa only uses them for its config file (regex), its disk cache (flock, dirfd, fstatat, getpwuid_r), setuid
// checks (get*id), thread creation (pthread_sigmask) and memory / CPU queries (sysconf).
// Linked beside switch/bionic: that layer defines its libc as static b_-prefixed functions registered by name, so
// these global symbols do not clash with it.
#include <switch.h>

#include <errno.h>
#include <signal.h>
#include <malloc.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

int posix_memalign(void** out, size_t align, size_t size) {
    if (align < sizeof(void*) || (align & (align - 1))) return EINVAL;
    void* p = memalign(align, size ? size : 1);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}

long sysconf(int name) {
    switch (name) {
#ifdef _SC_PAGESIZE
    case _SC_PAGESIZE: return 0x1000;
#endif
#ifdef _SC_NPROCESSORS_ONLN
    case _SC_NPROCESSORS_ONLN: return 3; // an application gets cores 0-2
#endif
#ifdef _SC_NPROCESSORS_CONF
    case _SC_NPROCESSORS_CONF: return 3;
#endif
#ifdef _SC_PHYS_PAGES
    case _SC_PHYS_PAGES: {
        u64 total = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)(total / 0x1000);
    }
#endif
#ifdef _SC_AVPHYS_PAGES
    case _SC_AVPHYS_PAGES: {
        u64 total = 0, used = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)((total > used ? total - used : 0) / 0x1000);
    }
#endif
    default: errno = EINVAL; return -1;
    }
}

// one user: Mesa compares the real and effective ids to refuse env overrides in setuid programs
uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }

// no passwd database: Mesa falls back to $HOME / XDG paths, or no disk cache
int getpwuid_r(uid_t uid, void* pwd, char* buf, size_t len, void** result) {
    (void)uid, (void)pwd, (void)buf, (void)len;
    *result = NULL;
    return ENOENT;
}

// a single process: file locks always succeed
int flock(int fd, int op) {
    (void)fd, (void)op;
    return 0;
}

int dirfd(void* dir) {
    (void)dir;
    errno = ENOTSUP;
    return -1;
}

int fstatat(int dirfd, const char* path, struct stat* st, int flags) {
    (void)dirfd, (void)path, (void)st, (void)flags;
    errno = ENOTSUP;
    return -1;
}

// no signals on Horizon
int pthread_sigmask(int how, const sigset_t* set, sigset_t* old) {
    (void)how, (void)set, (void)old;
    return 0;
}

// no regex: Mesa's drirc application matching treats a failed regcomp as "no match"
int regcomp(void* re, const char* pattern, int flags) {
    (void)re, (void)pattern, (void)flags;
    return 1;
}
int regexec(const void* re, const char* s, size_t n, void* match, int flags) {
    (void)re, (void)s, (void)n, (void)match, (void)flags;
    return 1; // REG_NOMATCH
}
void regfree(void* re) { (void)re; }
