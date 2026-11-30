// SPDX-License-Identifier: MIT
// stdio: the FILE* a guest holds is newlib's own (fopen gives it one), except for the standard streams, which it
// reaches through bionic's data symbols __sF (an array of three 152-byte FILEs) and stdin/stdout/stderr (pointers
// into it). Every FILE* the guest passes goes through bfile(), which turns those into newlib's.
#include "bionic_internal.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

enum { BIONIC_FILE_SIZE = 152 };

static unsigned char g_sF[3][BIONIC_FILE_SIZE] __attribute__((aligned(16)));
static FILE* g_stdin_ptr = (FILE*)g_sF[0];
static FILE* g_stdout_ptr = (FILE*)g_sF[1];
static FILE* g_stderr_ptr = (FILE*)g_sF[2];

FILE* bfile(FILE* f) {
    uintptr_t p = (uintptr_t)f, base = (uintptr_t)g_sF;
    if (p >= base && p < base + sizeof g_sF) {
        switch ((p - base) / BIONIC_FILE_SIZE) {
        case 0: return stdin;
        case 1: return stdout;
        default: return stderr;
        }
    }
    return f;
}

// the guest's mode string is the same; only the path needs the root
FILE* bfopen_host(const char* guest_path, const char* mode); // b_fs.c (handles /proc and the root)

BionicWriteStats g_bionic_wstats;

// A FILE opened for writing gets a 512 KiB buffer, as sphaira's downloads to file-based emuMMC have (ftpd: 256 KiB).
// libnx's sdmc reports no st_blksize, so newlib's own buffer is tiny and each fwrite became one fsFileWrite to the SD;
// while the game downloads, those many small writes slowed the console's whole network to ~0.6 MB/s
enum { WRITE_FILE_BUFFER = 512 * 1024 };
static void buffer_for_writes(FILE* f, const char* mode) {
    if (!f || !mode || !(strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'))) return;
    if (f == stdin || f == stdout || f == stderr) return;
    setvbuf(f, NULL, _IOFBF, WRITE_FILE_BUFFER); // newlib allocates it, and frees it at fclose
    g_bionic_wstats.fopen_w++;
}

static FILE* b_fopen(const char* path, const char* mode) {
    FILE* f = bfopen_host(path, mode);
    if (!f) berr_host(errno);
    buffer_for_writes(f, mode);
    return f;
}
static FILE* b_fdopen(int fd, const char* mode) {
    FILE* f = fdopen(fd, mode);
    if (!f) berr_host(errno);
    buffer_for_writes(f, mode);
    return f;
}
static FILE* b_freopen(const char* path, const char* mode, FILE* f) {
    char host[512];
    if (path && !bionic_host_path(path, host, sizeof host)) {
        berr(L_ENOENT);
        return NULL;
    }
    FILE* r = freopen(path ? host : NULL, mode, bfile(f));
    if (!r) berr_host(errno);
    return r;
}

#define CHECKED(expr, bad)              \
    do {                                \
        errno = 0;                      \
        __typeof__(expr) r_ = (expr);   \
        if (r_ == (bad)) berr_host(errno ? errno : EIO); \
        return r_;                      \
    } while (0)

static int b_fclose(FILE* f) {
    FILE* h = bfile(f);
    if (h == stdin || h == stdout || h == stderr) return 0;
    CHECKED(fclose(h), EOF);
}
static int b_fflush(FILE* f) {
    g_bionic_wstats.fflush_calls++;
    return fflush(f ? bfile(f) : NULL);
}
static size_t b_fread(void* p, size_t s, size_t n, FILE* f) { return fread(p, s, n, bfile(f)); }
static size_t b_fwrite(const void* p, size_t s, size_t n, FILE* f) {
    g_bionic_wstats.fwrite_calls++;
    g_bionic_wstats.fwrite_bytes += s * n;
    return fwrite(p, s, n, bfile(f));
}
static char* b_fgets(char* s, int n, FILE* f) { return fgets(s, n, bfile(f)); }
static int b_fgetc(FILE* f) { return fgetc(bfile(f)); }
static int b_getc(FILE* f) { return getc(bfile(f)); }
static int b_ungetc(int c, FILE* f) { return ungetc(c, bfile(f)); }
static int b_fputc(int c, FILE* f) { return fputc(c, bfile(f)); }
static int b_putc(int c, FILE* f) { return putc(c, bfile(f)); }
static int b_fputs(const char* s, FILE* f) { return fputs(s, bfile(f)); }
static int b_feof(FILE* f) { return feof(bfile(f)); }
static int b_ferror(FILE* f) { return ferror(bfile(f)); }
static void b_clearerr(FILE* f) { clearerr(bfile(f)); }
static int b_fileno(FILE* f) { return fileno(bfile(f)); }
static int b_fseek(FILE* f, long off, int whence) { CHECKED(fseek(bfile(f), off, whence), -1); }
static int b_fseeko(FILE* f, long off, int whence) { CHECKED(fseeko(bfile(f), off, whence), -1); }
static long b_ftell(FILE* f) { CHECKED(ftell(bfile(f)), -1L); }
static long b_ftello(FILE* f) { CHECKED(ftello(bfile(f)), -1L); }
static void b_rewind(FILE* f) { rewind(bfile(f)); }
static void b_setbuf(FILE* f, char* buf) { setbuf(bfile(f), buf); }
static int b_setvbuf(FILE* f, char* buf, int mode, size_t size) { return setvbuf(bfile(f), buf, mode, size); }
static ssize_t b_getline(char** line, size_t* n, FILE* f) { return __getline(line, n, bfile(f)); }
static ssize_t b_getdelim(char** line, size_t* n, int d, FILE* f) { return __getdelim(line, n, d, bfile(f)); }

static int b_vfprintf(FILE* f, const char* fmt, va_list a) { return vfprintf(bfile(f), fmt, a); }
static int b_fprintf(FILE* f, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = vfprintf(bfile(f), fmt, a);
    va_end(a);
    return r;
}
static int b_vprintf(const char* fmt, va_list a) { return vprintf(fmt, a); }
static int b_printf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = vprintf(fmt, a);
    va_end(a);
    return r;
}
static int b_puts(const char* s) { return puts(s); }
static int b_putchar(int c) { return putchar(c); }
static int b_vfscanf(FILE* f, const char* fmt, va_list a) { return vfscanf(bfile(f), fmt, a); }
static int b_fscanf(FILE* f, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int r = vfscanf(bfile(f), fmt, a);
    va_end(a);
    return r;
}

static int b_remove(const char* path) {
    char host[512];
    if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT);
    return remove(host) == 0 ? 0 : berr_host(errno);
}
static int b_rename(const char* a, const char* b) {
    char ha[512], hb[512];
    if (!bionic_host_path(a, ha, sizeof ha) || !bionic_host_path(b, hb, sizeof hb)) return berr(L_ENOENT);
    bionic_db_on_rename(ha, hb);
    remove(hb); // POSIX rename replaces the target; FAT's doesn't
    return rename(ha, hb) == 0 ? 0 : berr_host(errno);
}

static FILE* b_tmpfile(void) {
    char host[512];
    static int n;
    char guest[64];
    snprintf(guest, sizeof guest, "/data/local/tmp/tmpfile.%d", __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED));
    if (!bionic_host_path(guest, host, sizeof host)) return NULL;
    return fopen(host, "w+b");
}

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_stdio_symbols[] = {
    {"__sF", (void*)g_sF},
    {"stdin", (void*)&g_stdin_ptr},
    {"stdout", (void*)&g_stdout_ptr},
    {"stderr", (void*)&g_stderr_ptr},
    F(fopen), F(fdopen), F(freopen), F(fclose), F(fflush), F(fread), F(fwrite), F(fgets), F(fgetc), F(getc),
    F(ungetc), F(fputc), F(putc), F(fputs), F(feof), F(ferror), F(clearerr), F(fileno), F(fseek), F(fseeko),
    F(ftell), F(ftello), F(rewind), F(setbuf), F(setvbuf), F(getline), F(getdelim), F(vfprintf), F(fprintf),
    F(vprintf), F(printf), F(puts), F(putchar), F(vfscanf), F(fscanf), F(remove), F(rename), F(tmpfile),
    {"fopen64", (void*)b_fopen},
    {"fseeko64", (void*)b_fseeko},
    {"ftello64", (void*)b_ftello},
    {NULL, NULL},
};
