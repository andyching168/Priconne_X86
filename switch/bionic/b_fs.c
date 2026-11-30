// SPDX-License-Identifier: MIT
// Files: the guest's paths under BionicConfig.root, Linux's open flags and fcntl commands, bionic's struct stat /
// dirent / statfs, and the /proc and /sys files an Android process reads about itself, made up here.
#include "bionic_internal.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ---- paths ----

static char g_cwd[512] = "/";
static Mutex g_cwd_lock;

// an absolute guest path with "." and ".." resolved
static bool guest_abs(const char* in, char* out, size_t size) {
    char tmp[1024];
    if (in[0] == '/') {
        snprintf(tmp, sizeof tmp, "%s", in);
    } else {
        mutexLock(&g_cwd_lock);
        snprintf(tmp, sizeof tmp, "%s/%s", g_cwd, in);
        mutexUnlock(&g_cwd_lock);
    }
    size_t o = 0;
    out[o++] = '/';
    for (char* p = tmp; *p;) {
        while (*p == '/') p++;
        char* seg = p;
        while (*p && *p != '/') p++;
        size_t len = (size_t)(p - seg);
        if (!len || (len == 1 && seg[0] == '.')) continue;
        if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            if (o > 1) {
                o--;
                while (o > 1 && out[o - 1] != '/') o--;
            }
            continue;
        }
        if (o > 1 && out[o - 1] != '/') out[o++] = '/';
        if (o + len + 1 >= size) return false;
        memcpy(out + o, seg, len);
        o += len;
    }
    if (o > 1 && out[o - 1] == '/') o--;
    out[o] = 0;
    return true;
}

// ---- sharded asset-bundle folder ----
// The game keeps every downloaded asset bundle in one folder, files/a/ (71k files once fully downloaded). FAT32 allows
// 65536 directory entries per folder and a long name takes several, so only ~16k of those names fit. Each file
// files/a/<name> really lives at files/a/<xx>/<name>, xx = a hash of the name; the guest still sees one flat folder.
// switch/tools/shard_assets.py moves files into the same layout on a PC.
enum { SHARD_COUNT = 256 };
#define SHARD_DIR "/files/a"

static unsigned shard_of(const char* name) {
    uint32_t h = 2166136261u; // FNV-1a 32
    for (const unsigned char* p = (const unsigned char*)name; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h % SHARD_COUNT;
}

static bool is_shard_name(const char* s) {
    return strlen(s) == 2 && strspn(s, "0123456789abcdef") == 2;
}

// a host path that is the sharded folder itself ("sdmc:/.../files/a")
static bool is_shard_root(const char* host) {
    size_t l = strlen(host), sl = sizeof SHARD_DIR - 1;
    return l >= sl && !strcmp(host + l - sl, SHARD_DIR);
}

static void shard_mkdirs(const char* root_dir) {
    static bool done;
    if (__atomic_load_n(&done, __ATOMIC_ACQUIRE)) return;
    char p[512];
    mkdir(root_dir, 0777);
    for (unsigned i = 0; i < SHARD_COUNT; i++) {
        snprintf(p, sizeof p, "%s/%02x", root_dir, i);
        mkdir(p, 0777);
    }
    __atomic_store_n(&done, true, __ATOMIC_RELEASE);
}

// rewrite ".../files/a/<name>" to ".../files/a/<xx>/<name>"
static bool shard_rewrite(char* out, size_t size) {
    char* p = strstr(out, SHARD_DIR "/");
    if (!p) return true;
    char* name = p + sizeof SHARD_DIR;
    // only asset files (every one has an extension): the folder's own subfolders, like the game's download temp
    // folder a/t, stay where they are
    if (!*name || strchr(name, '/') || is_shard_name(name) || !strchr(name, '.')) return true;
    char root_dir[512], tail[256];
    snprintf(root_dir, sizeof root_dir, "%.*s", (int)(name - 1 - out), out);
    if (snprintf(tail, sizeof tail, "%s", name) >= (int)sizeof tail) return false;
    shard_mkdirs(root_dir);
    int n = snprintf(out, size, "%s/%02x/%s", root_dir, shard_of(tail), tail);
    return n > 0 && (size_t)n < size;
}

static bool host_path_flat(const char* guest, char* out, size_t size) {
    if (!strncmp(guest, "sdmc:", 5)) { // a host path the layer handed out itself
        snprintf(out, size, "%s", guest);
        return true;
    }
    if (!strncmp(guest, "/switch/", 8)) { // direct SD path without a scheme prefix (so Unity never treats "sdmc:" as a URL scheme)
        snprintf(out, size, "sdmc:%s", guest);
        return true;
    }
    char abs[1024];
    if (!guest_abs(guest, abs, sizeof abs)) return false;
    int n = snprintf(out, size, "%s%s", g_bionic.root, abs[1] ? abs : "");
    return n > 0 && (size_t)n < size;
}

__thread int t_bionic_prof_dir;

static int prof_dir_of(const char* host) {
    const char* f = strstr(host, "/files/");
    if (!f) return BPROF_DIR_OTHER;
    f += 7;
    if (!strncmp(f, "manifest/", 9)) return BPROF_DIR_MANIFEST;
    if (f[0] && f[1] == '/') {
        switch (f[0]) {
        case 'a': return BPROF_DIR_A;
        case 'v': return BPROF_DIR_V;
        case 's': return BPROF_DIR_S;
        case 'b': return BPROF_DIR_B;
        case 'm': return BPROF_DIR_M;
        }
    }
    return BPROF_DIR_OTHER;
}

bool bionic_host_path(const char* guest, char* out, size_t size) {
    bool ok = host_path_flat(guest, out, size) && shard_rewrite(out, size);
    if (g_bionic_prof) t_bionic_prof_dir = ok ? prof_dir_of(out) : BPROF_DIR_OTHER;
    return ok;
}

static void mkdirs(const char* host_dir) {
    char p[512];
    snprintf(p, sizeof p, "%s", host_dir);
    for (char* s = strchr(p + 6, '/'); s; s = strchr(s + 1, '/')) {
        *s = 0;
        mkdir(p, 0777);
        *s = '/';
    }
    mkdir(p, 0777);
}

// ---- made-up /proc and /sys files ----

typedef struct {
    uint64_t    base;
    uint64_t    span;
    const char* name;
} MapsEntry;

typedef struct {
    MapsEntry entries[64];
    size_t    count;
} MapsList;

static int maps_collect(SoModule* m, void* ctx) {
    MapsList* list = (MapsList*)ctx;
    if (list->count >= 64) return 1;
    const SoInfo* i = so_info(m);
    list->entries[list->count].base = i->base;
    list->entries[list->count].span = i->span;
    list->entries[list->count].name = so_name(m);
    list->count++;
    return 0;
}

static int maps_cmp(const void* a, const void* b) {
    uint64_t ba = ((const MapsEntry*)a)->base;
    uint64_t bb = ((const MapsEntry*)b)->base;
    return (ba < bb) ? -1 : (ba > bb) ? 1 : 0;
}

// the contents of a made-up file, or NULL for a path that is a real one
static char* synth_file(const char* abs, size_t* out_len) {
    static const char cpu_one[] = "processor\t: %d\nBogoMIPS\t: 38.40\nFeatures\t: fp asimd evtstrm aes pmull sha1 sha2 "
                                  "crc32\nCPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x1\nCPU part\t: "
                                  "0xd07\nCPU revision\t: 1\n\n";
    char* buf = calloc(1, 16384);
    size_t len = 0;
    if (!strcmp(abs, "/proc/self/cmdline") || !strcmp(abs, "/proc/4242/cmdline")) {
        len = (size_t)snprintf(buf, 16384, "%s", g_bionic.package) + 1;
    } else if (!strcmp(abs, "/proc/self/status") || !strcmp(abs, "/proc/4242/status")) {
        len = (size_t)snprintf(buf, 16384,
                               "Name:\t%.15s\nState:\tR (running)\nTgid:\t4242\nPid:\t4242\nPPid:\t1\nTracerPid:\t0\n"
                               "Uid:\t10123\t10123\t10123\t10123\nGid:\t10123\t10123\t10123\t10123\nThreads:\t8\n"
                               "VmRSS:\t524288 kB\n",
                               g_bionic.package);
    } else if (!strcmp(abs, "/proc/self/comm")) {
        len = (size_t)snprintf(buf, 16384, "%.15s\n", g_bionic.package);
    } else if (!strcmp(abs, "/proc/self/maps") || !strcmp(abs, "/proc/4242/maps")) {
        // Linux /proc/self/maps is always sorted by ascending start address (required by libunwindstack).
        MapsList list = {0};
        so_foreach(maps_collect, &list);
        qsort(list.entries, list.count, sizeof(MapsEntry), maps_cmp);
        for (size_t idx = 0; idx < list.count && len < 16000; idx++) {
            len += snprintf(buf + len, 16384 - len, "%010llx-%010llx r-xp 00000000 fd:00 0  /data/app/%s/lib/arm64/%s\n",
                            (unsigned long long)list.entries[idx].base,
                            (unsigned long long)(list.entries[idx].base + list.entries[idx].span),
                            g_bionic.package, list.entries[idx].name);
        }
    } else if (!strcmp(abs, "/proc/self/stat")) {
        len = (size_t)snprintf(buf, 16384, "4242 (%.15s) R 1 4242 0 0 -1 0 0 0 0 0 0 0 0 0 20 0 8 0 0 0 0\n",
                               g_bionic.package);
    } else if (!strcmp(abs, "/proc/cpuinfo")) {
        for (int i = 0; i < 3; i++) len += snprintf(buf + len, 16384 - len, cpu_one, i);
        len += snprintf(buf + len, 16384 - len, "Hardware\t: Nintendo Switch (Tegra X1)\n");
    } else if (!strcmp(abs, "/proc/meminfo")) {
        u64 total = 0, used = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        len = (size_t)snprintf(buf, 16384, "MemTotal:       %llu kB\nMemFree:        %llu kB\nMemAvailable:   %llu kB\n",
                               (unsigned long long)(total >> 10), (unsigned long long)((total - used) >> 10),
                               (unsigned long long)((total - used) >> 10));
    } else if (!strcmp(abs, "/sys/devices/system/cpu/possible") || !strcmp(abs, "/sys/devices/system/cpu/present") ||
               !strcmp(abs, "/sys/devices/system/cpu/online")) {
        len = (size_t)snprintf(buf, 16384, "0-2\n");
    } else if (!strncmp(abs, "/sys/devices/system/cpu/cpu", 27) && strstr(abs, "/cpufreq/")) {
        len = (size_t)snprintf(buf, 16384, "%s\n", strstr(abs, "min_freq") ? "1020000" : "1785000");
    } else if (!strcmp(abs, "/proc/sys/kernel/random/boot_id")) {
        len = (size_t)snprintf(buf, 16384, "6f8a43c1-7b1e-4c3e-9a21-2f5d8e9b0a17\n");
    } else {
        free(buf);
        return NULL;
    }
    *out_len = len;
    return buf;
}

static bool is_random_dev(const char* abs) { return !strcmp(abs, "/dev/urandom") || !strcmp(abs, "/dev/random"); }

// a host file with the made-up contents, opened: newlib's fds and FILEs need a real file behind them
static bool synth_host_file(const char* abs, char* host, size_t size) {
    size_t len = 0;
    char* data = NULL;
    if (is_random_dev(abs)) {
        len = 1 << 16;
        data = malloc(len);
        randomGet(data, len);
    } else if (!strcmp(abs, "/dev/null")) {
        data = calloc(1, 1);
    } else {
        data = synth_file(abs, &len);
    }
    if (!data) return false;
    char name[128];
    snprintf(name, sizeof name, "%s", abs + 1);
    for (char* p = name; *p; p++)
        if (*p == '/') *p = '_';
    char dir[512];
    snprintf(dir, sizeof dir, "%s/.bionic_synth", g_bionic.root);
    mkdirs(dir);
    snprintf(host, size, "%s/%s.%d", dir, name, bthread_self()->tid);
    FILE* f = fopen(host, "wb");
    if (f) {
        fwrite(data, 1, len, f);
        fclose(f);
    }
    free(data);
    return f != NULL;
}

// the host path to open for a guest path: a made-up file's, or the path under the root
static bool open_path(const char* guest, char* host, size_t size) {
    char abs[1024];
    if (strncmp(guest, "sdmc:", 5) && guest_abs(guest, abs, sizeof abs) &&
        (!strncmp(abs, "/proc/", 6) || !strncmp(abs, "/sys/", 5) || !strncmp(abs, "/dev/", 5)) &&
        synth_host_file(abs, host, size))
        return true;
    return bionic_host_path(guest, host, size);
}

FILE* bfopen_host(const char* guest, const char* mode) {
    char host[512];
    if (!open_path(guest, host, sizeof host)) {
        errno = ENOENT;
        return NULL;
    }
    return fopen(host, mode);
}

// ---- open flags (AArch64 Linux) ----

enum {
    LO_WRONLY = 01, LO_RDWR = 02, LO_CREAT = 0100, LO_EXCL = 0200, LO_NOCTTY = 0400, LO_TRUNC = 01000,
    LO_APPEND = 02000, LO_NONBLOCK = 04000, LO_DIRECTORY = 040000, LO_CLOEXEC = 02000000,
};

static int flags_to_host(int f) {
    int h = (f & LO_RDWR) ? O_RDWR : (f & LO_WRONLY) ? O_WRONLY : O_RDONLY;
    if (f & LO_CREAT) h |= O_CREAT;
    if (f & LO_EXCL) h |= O_EXCL;
    if (f & LO_TRUNC) h |= O_TRUNC;
    if (f & LO_APPEND) h |= O_APPEND;
    if (f & LO_NONBLOCK) h |= O_NONBLOCK;
    return h;
}

static int flags_to_linux(int h) {
    int acc = h & O_ACCMODE;
    int f = acc == O_RDWR ? LO_RDWR : acc == O_WRONLY ? LO_WRONLY : 0;
    if (h & O_APPEND) f |= LO_APPEND;
    if (h & O_NONBLOCK) f |= LO_NONBLOCK;
    return f;
}

// Horizon sdmc: returns st_ino == 0 for every file, which breaks SQLite's (st_dev, st_ino) inode table
// when multiple databases (manifest.db + master.mdb) are open simultaneously. Synthesize a stable
// FNV-1a 64-bit inode from the host path and remember it per open fd for fstat().
static uint64_t g_fd_ino[1024];

static uint64_t path_ino(const char* s) {
    uint64_t h = 14695981039346656037ull;
    for (const unsigned char* p = (const unsigned char*)s; p && *p; p++) {
        h ^= *p;
        h *= 1099511628211ull;
    }
    return h ? h : 1ull;
}

// ---- RAM-backed SQLite (.db / .mdb / -journal) cache ----
// Horizon's sdmc: has no OS page cache, so SQLite's 4 KiB random pread/pwrite calls hit SD IPC
// every time (taking 20+ minutes to index manifest.db). Cache .db/.mdb files in RAM and flush
// sequentially on close / periodic fsync / exit.
#define DB_CACHE_MAX 16
typedef struct {
    bool     used;
    char     host[512];
    uint8_t* data;
    size_t   size;
    size_t   cap;
    int      open_refs;
    bool     dirty;
    uint64_t last_flush_ns;
} DbCacheFile;

typedef struct {
    DbCacheFile* f;
    off_t        pos;
    bool         writable;
} DbFd;

static Mutex       g_db_lock;
static DbCacheFile g_db_files[DB_CACHE_MAX];
static DbFd        g_db_fds[1024];

static bool ends_with(const char* s, const char* suf) {
    size_t sl = strlen(s), sufl = strlen(suf);
    return sl >= sufl && strcmp(s + sl - sufl, suf) == 0;
}

static bool is_journal_path(const char* host) {
    return ends_with(host, "-journal") || ends_with(host, "-wal") || ends_with(host, "-shm");
}

static bool is_cached_db_path(const char* host) {
    if (!host || strncmp(host, "sdmc:", 5) != 0) return false;
    return ends_with(host, ".db") || ends_with(host, ".mdb") ||
           ends_with(host, ".sqlite") || ends_with(host, ".sqlite3") ||
           ends_with(host, ".db-journal") || ends_with(host, ".mdb-journal") ||
           ends_with(host, ".db-wal") || ends_with(host, ".mdb-wal") ||
           ends_with(host, ".db-shm") || ends_with(host, ".mdb-shm");
}

static const char* base_tail(const char* p) {
    if (!p) return "";
    size_t l = strlen(p);
    return l > 80 ? p + l - 80 : p;
}

static bool db_ensure_cap(DbCacheFile* f, size_t need) {
    if (need <= f->cap) return true;
    size_t ncap = f->cap ? f->cap * 2 : 65536;
    while (ncap < need) ncap *= 2;
    uint8_t* nd = (uint8_t*)realloc(f->data, ncap);
    if (!nd) return false;
    f->data = nd;
    f->cap = ncap;
    return true;
}

static void db_flush_locked(DbCacheFile* f) {
    if (!f || !f->used || !f->dirty) return;
    // Skip flushing temporary -journal files if empty
    FILE* fp = fopen(f->host, "wb");
    if (fp) {
        if (f->size > 0 && f->data) fwrite(f->data, 1, f->size, fp);
        fclose(fp);
        f->dirty = false;
        f->last_flush_ns = armTicksToNs(armGetSystemTick());
    }
}

static DbCacheFile* db_find_locked(const char* host) {
    for (int i = 0; i < DB_CACHE_MAX; i++) {
        if (g_db_files[i].used && strcmp(g_db_files[i].host, host) == 0) return &g_db_files[i];
    }
    return NULL;
}

static DbCacheFile* db_get_or_load_locked(const char* host, int real_fd, bool trunc) {
    DbCacheFile* f = db_find_locked(host);
    if (f) {
        if (trunc) {
            f->size = 0;
            f->dirty = true;
        }
        return f;
    }
    int slot = -1;
    for (int i = 0; i < DB_CACHE_MAX; i++) {
        if (!g_db_files[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        // Evict an unused (open_refs == 0) entry
        for (int i = 0; i < DB_CACHE_MAX; i++) {
            if (g_db_files[i].open_refs == 0) {
                db_flush_locked(&g_db_files[i]);
                free(g_db_files[i].data);
                memset(&g_db_files[i], 0, sizeof g_db_files[i]);
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) return NULL;
    f = &g_db_files[slot];
    memset(f, 0, sizeof *f);
    f->used = true;
    snprintf(f->host, sizeof f->host, "%s", host);

    if (!trunc) {
        struct stat st;
        if (fstat(real_fd, &st) == 0 && st.st_size > 0) {
            size_t sz = (size_t)st.st_size;
            if (db_ensure_cap(f, sz)) {
                lseek(real_fd, 0, SEEK_SET);
                size_t got = 0;
                while (got < sz) {
                    ssize_t r = read(real_fd, f->data + got, sz - got);
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                f->size = got;
                lseek(real_fd, 0, SEEK_SET);
            }
        }
    } else {
        f->dirty = true;
    }
    if (!is_journal_path(host)) {
        printf("bionic-db: cached %s (%zu bytes)\n", base_tail(host), f->size);
        fflush(stdout);
    }
    return f;
}

void bionic_db_on_rename(const char* old_host, const char* new_host) {
    mutexLock(&g_db_lock);
    DbCacheFile* fn = db_find_locked(new_host);
    if (fn && fn->open_refs == 0) {
        free(fn->data);
        memset(fn, 0, sizeof *fn);
    }
    DbCacheFile* fo = db_find_locked(old_host);
    if (fo) {
        db_flush_locked(fo);
        if (fo->open_refs == 0) {
            free(fo->data);
            memset(fo, 0, sizeof *fo);
        } else {
            snprintf(fo->host, sizeof fo->host, "%s", new_host);
        }
    }
    mutexUnlock(&g_db_lock);
}

bool bionic_db_read_at(int fd, void* dst, size_t len, off_t off, size_t* out_read) {
    if (fd < 0 || fd >= 1024) return false;
    mutexLock(&g_db_lock);
    DbCacheFile* f = g_db_fds[fd].f;
    if (!f) {
        mutexUnlock(&g_db_lock);
        return false;
    }
    size_t got = 0;
    if (off >= 0 && (size_t)off < f->size) {
        got = f->size - (size_t)off;
        if (got > len) got = len;
        memcpy(dst, f->data + off, got);
    }
    if (out_read) *out_read = got;
    mutexUnlock(&g_db_lock);
    return true;
}

void bionic_db_flush_all(void) {
    mutexLock(&g_db_lock);
    for (int i = 0; i < DB_CACHE_MAX; i++) {
        if (g_db_files[i].used && g_db_files[i].dirty) {
            db_flush_locked(&g_db_files[i]);
        }
    }
    mutexUnlock(&g_db_lock);
}

static int b_open(const char* path, int flags, int mode) {
    uint64_t pt0 = BPROF_T0();
    char host[512];
    if (!open_path(path, host, sizeof host)) return berr(L_ENOENT);
    if (flags & LO_DIRECTORY) {
        struct stat st;
        if (stat(host, &st) != 0) return berr_host(errno);
        if (!S_ISDIR(st.st_mode)) return berr(L_ENOTDIR);
    }
    int fd = open(host, flags_to_host(flags), mode);
    if (fd >= 0 && fd < 1024) {
        g_fd_ino[fd] = path_ino(host);
        if (is_cached_db_path(host)) {
            mutexLock(&g_db_lock);
            DbCacheFile* f = db_get_or_load_locked(host, fd, (flags & LO_TRUNC) != 0);
            if (f) {
                f->open_refs++;
                g_db_fds[fd].f = f;
                g_db_fds[fd].pos = (flags & LO_APPEND) ? (off_t)f->size : 0;
                g_db_fds[fd].writable = (flags & (LO_WRONLY | LO_RDWR)) != 0;
            }
            mutexUnlock(&g_db_lock);
        }
    }
    BPROF_FS(BPROF_OPEN, pt0, 0);
    BPROF_DIR(0, pt0);
    return fd >= 0 ? fd : berr_host(errno);
}
static int b___open_2(const char* path, int flags) { return b_open(path, flags, 0); }
static int b_openat(int dirfd, const char* path, int flags, int mode) {
    (void)dirfd; // AT_FDCWD or an absolute path: the only uses the layer sees
    return b_open(path, flags, mode);
}
static int b_creat(const char* path, int mode) { return b_open(path, LO_WRONLY | LO_CREAT | LO_TRUNC, mode); }

static int b_close(int fd) {
    if (fd >= 0 && fd < 1024) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        bool was_writable = g_db_fds[fd].writable;
        if (f) {
            g_db_fds[fd].f = NULL;
            g_db_fds[fd].pos = 0;
            g_db_fds[fd].writable = false;
            if (f->open_refs > 0) f->open_refs--;
            if (was_writable && f->dirty && f->open_refs == 0 && !is_journal_path(f->host)) {
                db_flush_locked(f);
            }
        }
        mutexUnlock(&g_db_lock);
    }
    if (bionic_net_is_socket(fd)) bionic_net_note_close(fd);
    return close(fd) == 0 ? 0 : berr_host(errno);
}
uint64_t g_bionic_fs_writes = 0;
uint64_t g_bionic_fs_reads = 0;

static ssize_t db_pread_locked(DbCacheFile* f, void* buf, size_t n, off_t off) {
    if (off < 0) return -1;
    if ((size_t)off >= f->size || n == 0) return 0;
    size_t avail = f->size - (size_t)off;
    size_t got = n < avail ? n : avail;
    memcpy(buf, f->data + off, got);
    return (ssize_t)got;
}

static ssize_t db_pwrite_locked(DbCacheFile* f, const void* buf, size_t n, off_t off) {
    if (off < 0) return -1;
    if (n == 0) return 0;
    size_t end = (size_t)off + n;
    if (!db_ensure_cap(f, end)) return -1;
    if ((size_t)off > f->size) memset(f->data + f->size, 0, (size_t)off - f->size);
    memcpy(f->data + off, buf, n);
    if (end > f->size) f->size = end;
    f->dirty = true;
    return (ssize_t)n;
}

static ssize_t b_read(int fd, void* buf, size_t n) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            ssize_t r = db_pread_locked(f, buf, n, g_db_fds[fd].pos);
            if (r > 0) {
                g_db_fds[fd].pos += r;
                __atomic_fetch_add(&g_bionic_fs_reads, (uint64_t)r, __ATOMIC_RELAXED);
            }
            mutexUnlock(&g_db_lock);
            return r >= 0 ? r : berr(L_EINVAL);
        }
        mutexUnlock(&g_db_lock);
    }
    if (bionic_net_is_socket(fd)) {
        uint64_t t0 = armGetSystemTick();
        bionic_net_call_begin();
        ssize_t r = read(fd, buf, n);
        int e = errno;
        bionic_net_call_end();
        bionic_net_note_rx(fd, r, armTicksToNs(armGetSystemTick() - t0));
        return r >= 0 ? r : berr_host(e);
    }
    uint64_t pt0 = BPROF_T0();
    ssize_t r = read(fd, buf, n);
    BPROF_FS(BPROF_READ, pt0, r);
    if (r > 0) __atomic_fetch_add(&g_bionic_fs_reads, (uint64_t)r, __ATOMIC_RELAXED);
    return r >= 0 ? r : berr_host(errno);
}
static ssize_t b_write(int fd, const void* buf, size_t n) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            ssize_t r = db_pwrite_locked(f, buf, n, g_db_fds[fd].pos);
            if (r > 0) {
                g_db_fds[fd].pos += r;
                __atomic_fetch_add(&g_bionic_fs_writes, (uint64_t)r, __ATOMIC_RELAXED);
            }
            mutexUnlock(&g_db_lock);
            return r >= 0 ? r : berr(L_ENOMEM);
        }
        mutexUnlock(&g_db_lock);
    }
    uint64_t pt0 = BPROF_T0();
    ssize_t r = write(fd, buf, n);
    if (!bionic_net_is_socket(fd)) BPROF_FS(BPROF_WRITE, pt0, r);
    if (bionic_net_is_socket(fd)) bionic_net_note_tx(fd, r);
    else {
        g_bionic_wstats.write_calls++;
        if (r > 0) {
            g_bionic_wstats.write_bytes += (uint64_t)r;
            __atomic_fetch_add(&g_bionic_fs_writes, (uint64_t)r, __ATOMIC_RELAXED);
        }
    }
    return r >= 0 ? r : berr_host(errno);
}
static long b_lseek(int fd, long off, int whence) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            off_t base = (whence == SEEK_CUR) ? g_db_fds[fd].pos : (whence == SEEK_END) ? (off_t)f->size : 0;
            off_t np = base + (off_t)off;
            if (np < 0) {
                mutexUnlock(&g_db_lock);
                return berr(L_EINVAL);
            }
            g_db_fds[fd].pos = np;
            mutexUnlock(&g_db_lock);
            return (long)np;
        }
        mutexUnlock(&g_db_lock);
    }
    off_t r = lseek(fd, off, whence);
    return r >= 0 ? r : berr_host(errno);
}
static ssize_t b_pread(int fd, void* buf, size_t n, long off) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            ssize_t r = db_pread_locked(f, buf, n, (off_t)off);
            if (r > 0) __atomic_fetch_add(&g_bionic_fs_reads, (uint64_t)r, __ATOMIC_RELAXED);
            mutexUnlock(&g_db_lock);
            return r >= 0 ? r : berr(L_EINVAL);
        }
        mutexUnlock(&g_db_lock);
    }
    uint64_t pt0 = BPROF_T0();
    off_t cur = lseek(fd, 0, SEEK_CUR);
    if (cur < 0 || lseek(fd, off, SEEK_SET) < 0) return berr_host(errno);
    ssize_t r = read(fd, buf, n);
    int e = errno;
    lseek(fd, cur, SEEK_SET);
    BPROF_FS(BPROF_READ, pt0, r);
    if (r > 0) __atomic_fetch_add(&g_bionic_fs_reads, (uint64_t)r, __ATOMIC_RELAXED);
    return r >= 0 ? r : berr_host(e);
}
static ssize_t b_pwrite(int fd, const void* buf, size_t n, long off) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            ssize_t r = db_pwrite_locked(f, buf, n, (off_t)off);
            if (r > 0) __atomic_fetch_add(&g_bionic_fs_writes, (uint64_t)r, __ATOMIC_RELAXED);
            mutexUnlock(&g_db_lock);
            return r >= 0 ? r : berr(L_ENOMEM);
        }
        mutexUnlock(&g_db_lock);
    }
    g_bionic_wstats.pwrite_calls++;
    off_t cur = lseek(fd, 0, SEEK_CUR);
    if (cur < 0 || lseek(fd, off, SEEK_SET) < 0) return berr_host(errno);
    ssize_t r = write(fd, buf, n);
    int e = errno;
    lseek(fd, cur, SEEK_SET);
    if (r > 0) __atomic_fetch_add(&g_bionic_fs_writes, (uint64_t)r, __ATOMIC_RELAXED);
    return r >= 0 ? r : berr_host(e);
}
struct biovec {
    void* base;
    size_t len;
};
static ssize_t b_writev(int fd, const struct biovec* iov, int n) {
    ssize_t total = 0;
    for (int i = 0; i < n; i++) {
        ssize_t r = write(fd, iov[i].base, iov[i].len);
        if (r < 0) return total ? total : berr_host(errno);
        total += r;
        if ((size_t)r < iov[i].len) break;
    }
    return total;
}
static ssize_t b_readv(int fd, const struct biovec* iov, int n) {
    ssize_t total = 0;
    for (int i = 0; i < n; i++) {
        ssize_t r = read(fd, iov[i].base, iov[i].len);
        if (r < 0) return total ? total : berr_host(errno);
        total += r;
        if ((size_t)r < iov[i].len) break;
    }
    return total;
}
static ssize_t b_sendfile(int out, int in, long* off, size_t count) {
    char buf[16384];
    size_t done = 0;
    off_t cur = 0;
    if (off) {
        cur = lseek(in, 0, SEEK_CUR);
        lseek(in, *off, SEEK_SET);
    }
    while (done < count) {
        size_t want = count - done < sizeof buf ? count - done : sizeof buf;
        ssize_t r = read(in, buf, want);
        if (r < 0) return done ? (ssize_t)done : berr_host(errno);
        if (!r) break;
        ssize_t w = write(out, buf, (size_t)r);
        if (w < 0) return done ? (ssize_t)done : berr_host(errno);
        done += (size_t)w;
        if (w < r) break;
    }
    if (off) {
        *off += (long)done;
        lseek(in, cur, SEEK_SET);
    }
    return (ssize_t)done;
}
static int b_fsync(int fd) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f && f->dirty && !ends_with(f->host, "-journal")) {
            uint64_t now = armTicksToNs(armGetSystemTick());
            if (now - f->last_flush_ns > 5000000000ull) { // flush at most once per 5s during bulk SQLite builds
                db_flush_locked(f);
            }
        }
        mutexUnlock(&g_db_lock);
    }
    return 0;
}
static int b_fdatasync(int fd) { return b_fsync(fd); }
static int b_ftruncate(int fd, long len) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        if (len < 0) return berr(L_EINVAL);
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            if ((size_t)len > f->size) {
                if (!db_ensure_cap(f, (size_t)len)) {
                    mutexUnlock(&g_db_lock);
                    return berr(L_ENOMEM);
                }
                memset(f->data + f->size, 0, (size_t)len - f->size);
            }
            f->size = (size_t)len;
            f->dirty = true;
            mutexUnlock(&g_db_lock);
            return 0;
        }
        mutexUnlock(&g_db_lock);
    }
    return ftruncate(fd, len) == 0 ? 0 : berr_host(errno);
}
static int b_dup(int fd) {
    int r = dup(fd);
    if (r >= 0 && r < 1024 && fd >= 0 && fd < 1024) {
        g_fd_ino[r] = g_fd_ino[fd];
        mutexLock(&g_db_lock);
        if (g_db_fds[fd].f) {
            g_db_fds[r] = g_db_fds[fd];
            g_db_fds[r].f->open_refs++;
        }
        mutexUnlock(&g_db_lock);
    }
    return r >= 0 ? r : berr_host(errno);
}
static int b_dup2(int fd, int to) {
    // Keep nxlink stdout/stderr intact so guest logcat redirectors (e.g. libunienc_c) don't swallow host logs
    if (to == 1 || to == 2) return to;
    int r = dup2(fd, to);
    if (r >= 0 && r < 1024 && fd >= 0 && fd < 1024) {
        g_fd_ino[r] = g_fd_ino[fd];
        mutexLock(&g_db_lock);
        if (g_db_fds[r].f) {
            if (g_db_fds[r].f->open_refs > 0) g_db_fds[r].f->open_refs--;
            g_db_fds[r].f = NULL;
        }
        if (g_db_fds[fd].f) {
            g_db_fds[r] = g_db_fds[fd];
            g_db_fds[r].f->open_refs++;
        }
        mutexUnlock(&g_db_lock);
    }
    return r >= 0 ? r : berr_host(errno);
}
static int b_isatty(int fd) { (void)fd; return 0; }
static int b_flock(int fd, int op) { (void)fd; (void)op; return 0; }
static int b_umask(int m) { (void)m; return 022; }
static int b_ioctl(int fd, unsigned long req, void* arg) {
    // Linux FIONBIO (0x5421): toggle O_NONBLOCK on socket/fd
    if (req == 0x5421ul && arg) {
        int nb = *(int*)arg;
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl < 0) return berr_host(errno);
        if (nb) fl |= O_NONBLOCK;
        else    fl &= ~O_NONBLOCK;
        return fcntl(fd, F_SETFL, fl) == 0 ? 0 : berr_host(errno);
    }
    return berr(L_ENOTTY);
}

enum { LF_DUPFD = 0, LF_GETFD = 1, LF_SETFD = 2, LF_GETFL = 3, LF_SETFL = 4, LF_GETLK = 5, LF_SETLK = 6,
       LF_SETLKW = 7, LF_DUPFD_CLOEXEC = 1030 };
static int b_fcntl(int fd, int cmd, long arg) {
    switch (cmd) {
    case LF_GETFD: return 0;
    case LF_SETFD: return 0;
    case LF_GETFL: {
        int h = fcntl(fd, F_GETFL);
        return h >= 0 ? flags_to_linux(h) : LO_RDWR;
    }
    case LF_SETFL: {
        int h = fcntl(fd, F_SETFL, flags_to_host((int)arg | LO_RDWR) & ~O_ACCMODE);
        (void)h;
        return 0;
    }
    case LF_GETLK:
        if (arg) *(int16_t*)(uintptr_t)arg = 2; // Linux F_UNLCK = 2 (required by SQLite)
        return 0;
    case LF_SETLK:
    case LF_SETLKW: return 0;
    case LF_DUPFD:
    case LF_DUPFD_CLOEXEC: return b_dup(fd);
    }
    return berr(L_EINVAL);
}

// ---- stat ----

typedef struct {
    uint64_t st_dev, st_ino;
    uint32_t st_mode, st_nlink, st_uid, st_gid;
    uint64_t st_rdev, pad1;
    int64_t st_size;
    int32_t st_blksize, pad2;
    int64_t st_blocks;
    struct timespec st_atim, st_mtim, st_ctim;
    uint32_t unused4, unused5;
} BStat;
_Static_assert(sizeof(BStat) == 128, "bionic's AArch64 struct stat is 128 bytes");

static void to_bstat(const struct stat* h, BStat* b) {
    memset(b, 0, sizeof *b);
    b->st_dev = h->st_dev;
    b->st_ino = h->st_ino;
    b->st_mode = h->st_mode;
    b->st_nlink = h->st_nlink ? h->st_nlink : 1;
    b->st_uid = 10123;
    b->st_gid = 10123;
    b->st_size = h->st_size;
    b->st_blksize = 4096;
    b->st_blocks = (h->st_size + 511) / 512;
    b->st_atim.tv_sec = h->st_atime;
    b->st_mtim.tv_sec = h->st_mtime;
    b->st_ctim.tv_sec = h->st_ctime;
}

static void fill_db_bstat(const DbCacheFile* f, BStat* out) {
    memset(out, 0, sizeof *out);
    out->st_dev = 1;
    out->st_ino = path_ino(f->host);
    out->st_mode = S_IFREG | 0644;
    out->st_nlink = 1;
    out->st_uid = 10123;
    out->st_gid = 10123;
    out->st_size = (int64_t)f->size;
    out->st_blksize = 4096;
    out->st_blocks = (out->st_size + 511) / 512;
}

static int b_stat_inner(const char* path, BStat* out);
static int b_stat(const char* path, BStat* out) {
    uint64_t pt0 = BPROF_T0();
    int r = b_stat_inner(path, out);
    BPROF_FS(BPROF_STAT, pt0, 0);
    BPROF_DIR(1, pt0);
    return r;
}
static int b_stat_inner(const char* path, BStat* out) {
    char host[512];
    struct stat st;
    if (!open_path(path, host, sizeof host)) return berr(L_ENOENT);
    if (is_cached_db_path(host)) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = db_find_locked(host);
        if (f) {
            fill_db_bstat(f, out);
            mutexUnlock(&g_db_lock);
            return 0;
        }
        mutexUnlock(&g_db_lock);
    }
    if (stat(host, &st) != 0) {
        // the root of the fake filesystem and its standard folders exist even before anything was written there
        char abs[1024];
        if (guest_abs(path, abs, sizeof abs) && (!strcmp(abs, "/") || !strcmp(abs, "/data") || !strcmp(abs, "/sdcard"))) {
            memset(out, 0, sizeof *out);
            out->st_mode = S_IFDIR | 0771;
            out->st_nlink = 2;
            return 0;
        }
        return berr_host(errno);
    }
    to_bstat(&st, out);
    if (!out->st_ino) out->st_ino = path_ino(host);
    return 0;
}
static int b_lstat(const char* path, BStat* out) { return b_stat(path, out); }
static int b_fstat(int fd, BStat* out) {
    if (fd >= 0 && fd < 1024 && g_db_fds[fd].f) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = g_db_fds[fd].f;
        if (f) {
            fill_db_bstat(f, out);
            mutexUnlock(&g_db_lock);
            return 0;
        }
        mutexUnlock(&g_db_lock);
    }
    struct stat st;
    if (fstat(fd, &st) != 0) return berr_host(errno);
    to_bstat(&st, out);
    if (!out->st_ino) out->st_ino = (fd >= 0 && fd < 1024 && g_fd_ino[fd]) ? g_fd_ino[fd] : (uint64_t)(fd + 1);
    return 0;
}
static int b_fstatat(int dirfd, const char* path, BStat* out, int flags) {
    (void)dirfd; (void)flags;
    return b_stat(path, out);
}

static int b_access(const char* path, int mode) {
    BStat st;
    (void)mode;
    return b_stat(path, &st);
}
static int b_faccessat(int dirfd, const char* path, int mode, int flags) {
    (void)dirfd; (void)flags;
    return b_access(path, mode);
}

#define PATH_OP(name, call)                                                  \
    static int b_##name(const char* path) {                                  \
        char host[512];                                                      \
        if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT); \
        return (call) == 0 ? 0 : berr_host(errno);                           \
    }
static int b_unlink(const char* path) {
    char host[512];
    if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT);
    if (is_cached_db_path(host)) {
        mutexLock(&g_db_lock);
        DbCacheFile* f = db_find_locked(host);
        if (f) {
            f->dirty = false;
            if (f->open_refs == 0) {
                free(f->data);
                memset(f, 0, sizeof *f);
            }
        }
        mutexUnlock(&g_db_lock);
    }
    return unlink(host) == 0 ? 0 : berr_host(errno);
}

// Linux refuses a directory that isn't empty; FAT through libnx may not, or says so with another error
static int b_rmdir(const char* path) {
    char host[512];
    if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT);
    DIR* d = opendir(host);
    if (!d) return berr_host(errno);
    struct dirent* e;
    bool empty = true;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            empty = false;
            break;
        }
    closedir(d);
    if (!empty) return berr(L_ENOTEMPTY);
    return rmdir(host) == 0 ? 0 : berr_host(errno);
}

static int b_mkdir(const char* path, int mode) {
    char host[512];
    if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT);
    if (mkdir(host, mode) == 0) return 0;
    if (errno == ENOENT) { // the root's own folders may not exist yet: make the parents, as Android has them
        char parent[512];
        snprintf(parent, sizeof parent, "%s", host);
        char* slash = strrchr(parent, '/');
        if (slash && slash > parent + 6) {
            *slash = 0;
            mkdirs(parent);
            if (mkdir(host, mode) == 0) return 0;
        }
    }
    return berr_host(errno);
}
static int b_chmod(const char* p, int m) { (void)m; BStat st; return b_stat(p, &st); }
static int b_fchmod(int fd, int m) { (void)fd; (void)m; return 0; }
static int b_fchown(int fd, int u, int g) { (void)fd; (void)u; (void)g; return 0; }
static int b_chown(const char* p, int u, int g) { (void)p; (void)u; (void)g; return 0; }
static int b_utime(const char* p, const void* t) { (void)t; BStat st; return b_stat(p, &st); }
static int b_utimes(const char* p, const void* t) { (void)t; BStat st; return b_stat(p, &st); }
static int b_futimens(int fd, const void* t) { (void)fd; (void)t; return 0; }
static int b_utimensat(int d, const char* p, const void* t, int f) { (void)d; (void)t; (void)f; BStat st; return b_stat(p, &st); }
static int b_truncate(const char* path, long len) {
    char host[512];
    if (!bionic_host_path(path, host, sizeof host)) return berr(L_ENOENT);
    int fd = open(host, O_WRONLY);
    if (fd < 0) return berr_host(errno);
    int r = ftruncate(fd, len);
    int e = errno;
    close(fd);
    return r == 0 ? 0 : berr_host(e);
}
static int b_symlink(const char* a, const char* b) { (void)a; (void)b; return berr(L_EPERM); }
static int b_link(const char* a, const char* b) { (void)a; (void)b; return berr(L_EPERM); }

static ssize_t b_readlink(const char* path, char* buf, size_t size) {
    char abs[1024];
    if (!guest_abs(path, abs, sizeof abs)) return berr(L_ENOENT);
    const char* target = NULL;
    if (!strcmp(abs, "/proc/self/exe") || !strcmp(abs, "/proc/4242/exe")) target = "/system/bin/app_process64";
    if (!target) return berr(L_EINVAL);
    size_t n = strlen(target);
    if (n > size) n = size;
    memcpy(buf, target, n);
    return (ssize_t)n;
}

static char* b_realpath(const char* path, char* resolved) {
    char abs[1024];
    BStat st;
    if (!guest_abs(path, abs, sizeof abs)) {
        berr(L_ENAMETOOLONG);
        return NULL;
    }
    if (b_stat(abs, &st) != 0) return NULL;
    if (!resolved) return strdup(abs);
    snprintf(resolved, 4096, "%s", abs);
    return resolved;
}

static char* b_getcwd(char* buf, size_t size) {
    mutexLock(&g_cwd_lock);
    size_t n = strlen(g_cwd);
    char* r = NULL;
    if (!buf) {
        r = strdup(g_cwd);
    } else if (n < size) {
        memcpy(buf, g_cwd, n + 1);
        r = buf;
    } else {
        berr(L_ERANGE);
    }
    mutexUnlock(&g_cwd_lock);
    return r;
}
static int b_chdir(const char* path) {
    char abs[1024];
    BStat st;
    if (!guest_abs(path, abs, sizeof abs) || b_stat(abs, &st) != 0) return -1;
    mutexLock(&g_cwd_lock);
    snprintf(g_cwd, sizeof g_cwd, "%s", abs);
    mutexUnlock(&g_cwd_lock);
    return 0;
}

// ---- directories (bionic's struct dirent) ----

typedef struct {
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[256];
} BDirent;

typedef struct {
    DIR* d;
    BDirent ent;
    char host[512];
    char cur[520]; // the folder d reads: host, or one of its shards
    long pos;
    int shard;     // the sharded folder: -1 while reading host itself, then 0..SHARD_COUNT-1; -2 for any other folder
} BDir;

enum { DT_DIR_ = 4, DT_REG_ = 8 };

static BDir* b_opendir_inner(const char* path);
static BDir* b_opendir(const char* path) {
    uint64_t pt0 = BPROF_T0();
    BDir* bd = b_opendir_inner(path);
    BPROF_FS(BPROF_OPENDIR, pt0, 0);
    return bd;
}
static BDir* b_opendir_inner(const char* path) {
    BDir* bd = calloc(1, sizeof *bd);
    if (!bd || !bionic_host_path(path, bd->host, sizeof bd->host)) {
        free(bd);
        berr(L_ENOENT);
        return NULL;
    }
    bd->d = opendir(bd->host);
    if (!bd->d) {
        berr_host(errno);
        free(bd);
        return NULL;
    }
    snprintf(bd->cur, sizeof bd->cur, "%s", bd->host);
    bd->shard = is_shard_root(bd->host) ? -1 : -2;
    return bd;
}
static BDir* b_fdopendir(int fd) { (void)fd; berr(L_ENOSYS); return NULL; }
// the next host entry; for the sharded folder, its own files and then every shard's, never the shard folders
static struct dirent* dir_next(BDir* bd) {
    for (;;) {
        struct dirent* e = bd->d ? readdir(bd->d) : NULL;
        if (e) {
            if (bd->shard == -1 && is_shard_name(e->d_name)) continue;
            if (bd->shard >= 0 && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))) continue;
            return e;
        }
        if (bd->shard < -1 || bd->shard >= SHARD_COUNT - 1) return NULL;
        if (bd->d) closedir(bd->d);
        bd->shard++;
        snprintf(bd->cur, sizeof bd->cur, "%s/%02x", bd->host, bd->shard);
        bd->d = opendir(bd->cur); // a missing shard reads as empty
    }
}
static BDirent* b_readdir_inner(BDir* bd);
static BDirent* b_readdir(BDir* bd) {
    uint64_t pt0 = BPROF_T0();
    BDirent* e = b_readdir_inner(bd);
    BPROF_FS(BPROF_READDIR, pt0, 0);
    return e;
}
static BDirent* b_readdir_inner(BDir* bd) {
    struct dirent* e = dir_next(bd);
    if (!e) return NULL;
    memset(&bd->ent, 0, sizeof bd->ent);
    snprintf(bd->ent.d_name, sizeof bd->ent.d_name, "%s", e->d_name);
    bd->ent.d_ino = (uint64_t)++bd->pos;
    bd->ent.d_off = bd->pos;
    bd->ent.d_reclen = sizeof bd->ent;
    if (e->d_type == DT_DIR || e->d_type == DT_REG) { // the FS layer knows the type: skip a stat per entry
        bd->ent.d_type = e->d_type == DT_DIR ? DT_DIR_ : DT_REG_;
    } else {
        char full[1024];
        struct stat st;
        snprintf(full, sizeof full, "%s/%s", bd->cur, e->d_name);
        bd->ent.d_type = stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? DT_DIR_ : DT_REG_;
    }
    return &bd->ent;
}
static int b_readdir_r(BDir* bd, BDirent* out, BDirent** result) {
    BDirent* e = b_readdir(bd);
    if (e) memcpy(out, e, sizeof *out);
    *result = e ? out : NULL;
    return 0;
}
static int b_closedir(BDir* bd) {
    if (!bd) return berr(L_EBADF);
    if (bd->d) closedir(bd->d);
    free(bd);
    return 0;
}
static void b_rewinddir(BDir* bd) {
    if (bd->shard >= 0) {
        if (bd->d) closedir(bd->d);
        bd->d = opendir(bd->host);
        bd->shard = -1;
        snprintf(bd->cur, sizeof bd->cur, "%s", bd->host);
    } else if (bd->d) {
        rewinddir(bd->d);
    }
    bd->pos = 0;
}
static int b_dirfd(BDir* bd) { (void)bd; return berr(L_ENOTSUP); }

// ---- statfs / statvfs ----

typedef struct {
    uint64_t f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree;
    int32_t f_fsid[2];
    uint64_t f_namelen, f_frsize, f_flags, f_spare[4];
} BStatfs;
_Static_assert(sizeof(BStatfs) == 120, "bionic's AArch64 struct statfs is 120 bytes");

typedef struct {
    unsigned long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag,
        f_namemax;
    uint32_t reserved[6];
} BStatvfs;

static void sd_space(uint64_t* total, uint64_t* free_bytes) {
    s64 t = 0, f = 0;
    FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
    if (fs) {
        fsFsGetTotalSpace(fs, "/", &t);
        fsFsGetFreeSpace(fs, "/", &f);
    }
    *total = t > 0 ? (uint64_t)t : 32ull << 30;
    *free_bytes = f > 0 ? (uint64_t)f : 8ull << 30;
}

static int b_statfs(const char* path, BStatfs* out) {
    (void)path;
    uint64_t total, free_bytes;
    sd_space(&total, &free_bytes);
    memset(out, 0, sizeof *out);
    out->f_type = 0xEF53; // ext4, as /data is
    out->f_bsize = out->f_frsize = 4096;
    out->f_blocks = total / 4096;
    out->f_bfree = out->f_bavail = free_bytes / 4096;
    out->f_files = 1000000;
    out->f_ffree = 900000;
    out->f_namelen = 255;
    return 0;
}
static int b_fstatfs(int fd, BStatfs* out) { (void)fd; return b_statfs("/", out); }
static int b_statvfs(const char* path, BStatvfs* out) {
    (void)path;
    uint64_t total, free_bytes;
    sd_space(&total, &free_bytes);
    memset(out, 0, sizeof *out);
    out->f_bsize = out->f_frsize = 4096;
    out->f_blocks = total / 4096;
    out->f_bfree = out->f_bavail = free_bytes / 4096;
    out->f_files = 1000000;
    out->f_ffree = out->f_favail = 900000;
    out->f_namemax = 255;
    return 0;
}
static int b_fstatvfs(int fd, BStatvfs* out) { (void)fd; return b_statvfs("/", out); }

#define F(name) {#name, (void*)b_##name}
const SoSymbol b_fs_symbols[] = {
    F(open), F(__open_2), F(openat), F(creat), F(close), F(read), F(write), F(lseek), F(pread), F(pwrite),
    F(writev), F(readv), F(sendfile), F(fsync), F(fdatasync), F(ftruncate), F(dup), F(dup2), F(isatty), F(flock), F(umask),
    F(ioctl), F(fcntl), F(stat), F(lstat), F(fstat), F(fstatat), F(access), F(faccessat), F(rmdir), F(unlink),
    F(mkdir), F(chmod), F(fchmod), F(fchown), F(chown), F(utime), F(utimes), F(futimens), F(utimensat), F(truncate),
    F(symlink), F(link), F(readlink), F(realpath), F(getcwd), F(chdir), F(opendir), F(fdopendir), F(readdir),
    F(readdir_r), F(closedir), F(rewinddir), F(dirfd), F(statfs), F(fstatfs), F(statvfs), F(fstatvfs),
    {"open64", (void*)b_open}, {"lseek64", (void*)b_lseek}, {"pread64", (void*)b_pread},
    {"pwrite64", (void*)b_pwrite}, {"stat64", (void*)b_stat}, {"fstat64", (void*)b_fstat},
    {"lstat64", (void*)b_lstat}, {"ftruncate64", (void*)b_ftruncate}, {"statfs64", (void*)b_statfs},
    {"fstatfs64", (void*)b_fstatfs}, {"readdir64", (void*)b_readdir},
    {NULL, NULL},
};
