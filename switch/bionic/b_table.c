// SPDX-License-Identifier: MIT
// The layer's symbol table: the shims of each file first, then newlib's functions whose ABI is bionic's (strings,
// ctype, wide characters, libm, setjmp, zlib, ...), then stubs that fail cleanly for what is not there yet
// (networking, pipes, timers, processes). so_loader takes the first entry of a name.
#include "bionic_internal.h"

#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <zlib.h>

BionicConfig g_bionic;

extern const SoSymbol b_errno_symbols[];

// ---- newlib, as it is ----

#define P(name) {#name, (void*)(name)}
const SoSymbol b_pass_symbols[] = {
    // string.h / strings.h
    P(strlen), P(strnlen), P(strcmp), P(strncmp), P(strcpy), P(strncpy), P(strcat), P(strncat), P(strchr),
    P(strrchr), P(strstr), P(strcasestr), P(strdup), P(strndup), P(strspn), P(strcspn), P(strpbrk), P(strtok),
    P(strtok_r), P(strsep), P(strcasecmp), P(strncasecmp), P(strlcpy), P(strlcat), P(strcoll), P(strxfrm),
    P(stpcpy), P(stpncpy), P(memcpy), P(memmove), P(memset), P(memcmp), P(memchr), P(memccpy), P(bzero), P(bcmp),
    // stdlib.h
    P(malloc), P(free), P(calloc), P(realloc), P(qsort), P(bsearch), P(abs), P(labs), P(llabs), P(div), P(ldiv),
    P(lldiv), P(atoi), P(atol), P(atoll), P(atof), P(strtol), P(strtoll), P(strtoul), P(strtoull), P(strtod),
    P(strtof), P(strtold), P(getenv), P(setenv), P(unsetenv), P(putenv), P(lrand48), P(srand48), P(drand48),
    P(erand48), P(nrand48), P(mrand48), P(jrand48),
    // stdio.h without FILE*
    P(snprintf), P(vsnprintf), P(sprintf), P(vsprintf), P(asprintf), P(vasprintf), P(sscanf), P(vsscanf),
    P(swprintf), P(vswprintf),
    // ctype.h / wctype.h
    P(isalnum), P(isalpha), P(isblank), P(iscntrl), P(isdigit), P(isgraph), P(islower), P(isprint), P(ispunct),
    P(isspace), P(isupper), P(isxdigit), P(tolower), P(toupper), P(isascii), P(iswalnum), P(iswalpha), P(iswblank),
    P(iswcntrl), P(iswdigit), P(iswgraph), P(iswlower), P(iswprint), P(iswpunct), P(iswspace), P(iswupper),
    P(iswxdigit), P(towlower), P(towupper), P(wctype), P(iswctype),
    // wchar.h: bionic's wchar_t is 32 bits and its mbstate_t 8 bytes, as newlib's
    P(btowc), P(wctob), P(mbrlen), P(mbrtowc), P(mbsrtowcs), P(mbsnrtowcs), P(mbtowc), P(mbstowcs), P(wcrtomb),
    P(wcsrtombs), P(wcsnrtombs), P(wctomb), P(wcstombs), P(mbsinit), P(wcslen), P(wcscmp), P(wcsncmp), P(wcscpy),
    P(wcsncpy), P(wcscat), P(wcschr), P(wcsrchr), P(wcsstr), P(wcscoll), P(wcsxfrm), P(wcstod), P(wcstof),
    P(wcstold), P(wcstol), P(wcstoll), P(wcstoul), P(wcstoull), P(wmemchr), P(wmemcmp), P(wmemcpy), P(wmemmove),
    P(wmemset), P(wcsftime),
    // localeconv: struct lconv's members are C's, in C's order
    P(localeconv),
    // math.h
    P(acos), P(acosf), P(acosh), P(asin), P(asinf), P(asinh), P(atan), P(atanf), P(atan2), P(atan2f), P(atanh),
    P(cbrt), P(cbrtf), P(ceil), P(ceilf), P(cos), P(cosf), P(cosh), P(exp), P(expf), P(exp2), P(exp2f), P(expm1),
    P(fabs), P(fabsf), P(floor), P(floorf), P(fmod), P(fmodf), P(frexp), P(hypot), P(hypotf), P(ldexp), P(ldexpf),
    P(log), P(logf), P(log10), P(log10f), P(log2), P(log2f), P(log1p), P(logb), P(modf), P(modff), P(nearbyint),
    P(nearbyintf), P(nextafter), P(pow), P(powf), P(round), P(roundf), P(lround), P(llround), P(rint), P(rintf),
    P(lrint), P(scalbn), P(sin), P(sinf), P(sincos), P(sincosf), P(sinh), P(sqrt), P(sqrtf), P(tan), P(tanf),
    P(tanh), P(tanhf), P(trunc), P(truncf), P(fmin), P(fminf), P(fmax), P(fmaxf), P(copysign), P(copysignf),
    P(remainder), P(fma), P(fmaf),
    // setjmp.h: newlib's AArch64 jmp_buf (22 words) fits in bionic's (32)
    P(setjmp), P(longjmp), {"_setjmp", (void*)setjmp}, {"_longjmp", (void*)longjmp},
    {"sigsetjmp", (void*)setjmp}, {"siglongjmp", (void*)longjmp},
    // time.h without struct tm
    P(difftime),
    // zlib (libz.so): z_stream's LP64 layout is the same
    P(zlibVersion), P(inflate), P(inflateInit_), P(inflateInit2_), P(inflateEnd), P(inflateReset), P(deflate),
    P(deflateInit_), P(deflateInit2_), P(deflateEnd), P(deflateBound), P(crc32), P(adler32), P(compress),
    P(compress2), P(compressBound), P(uncompress),
    {NULL, NULL},
};

// ---- not there yet: a clean failure, never a 0 that reads as success ----

static long stub_enosys(void) { return berr(L_ENOSYS); }
static long stub_eafnosupport(void) { return berr(L_EAFNOSUPPORT); }
static void stub_nothing(void) {}
static int stub_eai_fail(void) { return 4; } // EAI_FAIL, bionic's number
static const char* stub_gai_strerror(int e) { (void)e; return "networking is not available yet"; }
static int stub_poll(void* fds, unsigned long n, int timeout) {
    (void)fds; (void)n;
    if (timeout > 0) svcSleepThread((int64_t)(timeout > 10 ? 10 : timeout) * 1000000ll);
    return 0;
}
static int stub_fork(void) { return berr(L_EAGAIN); }
static int stub_waitpid(void) { return berr(10); } // ECHILD
static int stub_system(const char* cmd) { (void)cmd; return -1; }

#define S(name, fn) {#name, (void*)(fn)}
const SoSymbol b_stub_symbols[] = {
    // networking: M5
    S(socket, stub_eafnosupport), S(socketpair, stub_enosys), S(connect, stub_enosys), S(bind, stub_enosys),
    S(listen, stub_enosys), S(accept, stub_enosys), S(accept4, stub_enosys), S(send, stub_enosys),
    S(sendto, stub_enosys), S(sendmsg, stub_enosys), S(recv, stub_enosys), S(recvfrom, stub_enosys),
    S(recvmsg, stub_enosys), S(setsockopt, stub_enosys), S(getsockopt, stub_enosys), S(getsockname, stub_enosys),
    S(getpeername, stub_enosys), S(shutdown, stub_enosys), S(getaddrinfo, stub_eai_fail),
    S(getnameinfo, stub_eai_fail), S(freeaddrinfo, stub_nothing), S(gai_strerror, stub_gai_strerror),
    S(gethostbyname, stub_nothing), S(getifaddrs, stub_enosys), S(freeifaddrs, stub_nothing),
    S(if_nametoindex, stub_nothing), S(select, stub_poll), S(poll, stub_poll), S(epoll_create, stub_enosys),
    S(epoll_create1, stub_enosys), S(epoll_ctl, stub_enosys), S(epoll_wait, stub_enosys),
    // pipes, timers, processes
    S(pipe, stub_enosys), S(pipe2, stub_enosys), S(eventfd, stub_enosys), S(timer_create, stub_enosys),
    S(timer_settime, stub_enosys), S(timer_delete, stub_enosys), S(fork, stub_fork), S(vfork, stub_fork),
    S(execl, stub_enosys), S(execv, stub_enosys), S(execvp, stub_enosys), S(execve, stub_enosys),
    S(waitpid, stub_waitpid), S(wait, stub_waitpid), S(system, stub_system), S(popen, stub_nothing),
    {NULL, NULL},
};

// ---- the joined table ----

static SoSymbol* g_all;
static size_t g_nall;

const SoSymbol* bionic_symbols(size_t* count) {
    if (!g_all) {
        const SoSymbol* tables[] = {b_errno_symbols, b_thread_symbols, b_stdio_symbols, b_fs_symbols,
                                    b_time_symbols,  b_mem_symbols,    b_dl_symbols,    b_misc_symbols,
                                    b_pass_symbols,  b_stub_symbols};
        size_t n = 0;
        for (size_t t = 0; t < sizeof tables / sizeof *tables; t++)
            for (const SoSymbol* s = tables[t]; s->name; s++) n++;
        g_all = malloc(n * sizeof *g_all);
        for (size_t t = 0; t < sizeof tables / sizeof *tables; t++)
            for (const SoSymbol* s = tables[t]; s->name; s++) g_all[g_nall++] = *s;
    }
    *count = g_nall;
    return g_all;
}

void btime_init(void);
void bmisc_init(void);

void bionic_init(const BionicConfig* config) {
    g_bionic = *config;
    if (!g_bionic.package) g_bionic.package = "com.example.app";
    if (!g_bionic.root) g_bionic.root = "sdmc:/switch/bionic_root";
    if (!g_bionic.lib_dir) g_bionic.lib_dir = "sdmc:/switch/bionic_root/lib";
    // bionic's multibyte functions are UTF-8 whatever the locale's name
    setlocale(LC_CTYPE, "C.UTF-8");
    bthread_self(); // the calling thread is the main one: tid == pid
    btime_init();
    bmisc_init();
}
