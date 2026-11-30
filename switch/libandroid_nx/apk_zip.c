// SPDX-License-Identifier: MIT
// Fast read-only ZIP/APK reader for Switch (Central Directory index + binary search + zlib inflate).

#include "apk_zip.h"

#include <switch.h>
#include <zlib.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char*    name;
    uint64_t local_hdr_off;
    uint64_t comp_size;
    uint64_t uncomp_size;
    uint16_t method;
} ZipEntry;

static Mutex     g_zip_lock;
static bool      g_zip_lock_inited = false;
static FILE*     g_zip_fp = NULL;
static char*     g_zip_path = NULL;
static ZipEntry* g_entries = NULL;
static size_t    g_entry_count = 0;

static uint16_t rd16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int cmp_entry(const void* a, const void* b) {
    const ZipEntry* ea = (const ZipEntry*)a;
    const ZipEntry* eb = (const ZipEntry*)b;
    return strcmp(ea->name, eb->name);
}

static const ZipEntry* find_entry_locked(const char* name) {
    if (!g_entries || g_entry_count == 0 || !name) return NULL;
    size_t lo = 0, hi = g_entry_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(g_entries[mid].name, name);
        if (c == 0) return &g_entries[mid];
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

static bool compute_data_offset_locked(const ZipEntry* e, int64_t* out_off) {
    uint8_t lfh[30];
    if (fseeko(g_zip_fp, (off_t)e->local_hdr_off, SEEK_SET) != 0) return false;
    if (fread(lfh, 1, 30, g_zip_fp) != 30) return false;
    if (rd32(lfh) != 0x04034b50u) return false;
    uint16_t name_len = rd16(lfh + 26);
    uint16_t extra_len = rd16(lfh + 28);
    *out_off = (int64_t)(e->local_hdr_off + 30 + name_len + extra_len);
    return true;
}

bool apk_zip_init(const char* apk_path) {
    if (!g_zip_lock_inited) {
        mutexInit(&g_zip_lock);
        g_zip_lock_inited = true;
    }
    apk_zip_shutdown();
    if (!apk_path || !*apk_path) return false;

    FILE* f = fopen(apk_path, "rb");
    if (!f) return false;

    if (fseeko(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    off_t fsize = ftello(f);
    if (fsize < 22) {
        fclose(f);
        return false;
    }

    // Search last 65557 bytes for End of Central Directory signature 0x06054b50
    size_t tail_len = (fsize > 65557) ? 65557 : (size_t)fsize;
    uint8_t* tail = (uint8_t*)malloc(tail_len);
    if (!tail) {
        fclose(f);
        return false;
    }
    if (fseeko(f, fsize - (off_t)tail_len, SEEK_SET) != 0 || fread(tail, 1, tail_len, f) != tail_len) {
        free(tail);
        fclose(f);
        return false;
    }

    int eocd_pos = -1;
    for (int i = (int)tail_len - 22; i >= 0; i--) {
        if (rd32(tail + i) == 0x06054b50u) {
            uint16_t comment_len = rd16(tail + i + 20);
            if ((size_t)(i + 22 + comment_len) == tail_len) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos < 0) {
        free(tail);
        fclose(f);
        return false;
    }

    uint16_t num_entries = rd16(tail + eocd_pos + 10);
    uint32_t cd_size = rd32(tail + eocd_pos + 12);
    uint32_t cd_offset = rd32(tail + eocd_pos + 16);
    free(tail);

    if ((off_t)cd_offset + (off_t)cd_size > fsize || num_entries == 0) {
        fclose(f);
        return false;
    }

    uint8_t* cd = (uint8_t*)malloc(cd_size);
    if (!cd) {
        fclose(f);
        return false;
    }
    if (fseeko(f, (off_t)cd_offset, SEEK_SET) != 0 || fread(cd, 1, cd_size, f) != cd_size) {
        free(cd);
        fclose(f);
        return false;
    }

    ZipEntry* entries = (ZipEntry*)calloc(num_entries, sizeof(ZipEntry));
    if (!entries) {
        free(cd);
        fclose(f);
        return false;
    }

    size_t count = 0;
    size_t pos = 0;
    while (pos + 46 <= cd_size && count < num_entries) {
        if (rd32(cd + pos) != 0x02014b50u) break;
        uint16_t method = rd16(cd + pos + 10);
        uint32_t comp_size = rd32(cd + pos + 20);
        uint32_t uncomp_size = rd32(cd + pos + 24);
        uint16_t name_len = rd16(cd + pos + 28);
        uint16_t extra_len = rd16(cd + pos + 30);
        uint16_t comment_len = rd16(cd + pos + 32);
        uint32_t local_off = rd32(cd + pos + 42);
        if (pos + 46 + name_len > cd_size) break;

        char* name = (char*)malloc(name_len + 1);
        if (!name) break;
        memcpy(name, cd + pos + 46, name_len);
        name[name_len] = '\0';

        entries[count].name = name;
        entries[count].local_hdr_off = local_off;
        entries[count].comp_size = comp_size;
        entries[count].uncomp_size = uncomp_size;
        entries[count].method = method;
        count++;

        pos += 46 + name_len + extra_len + comment_len;
    }
    free(cd);

    qsort(entries, count, sizeof(ZipEntry), cmp_entry);

    mutexLock(&g_zip_lock);
    g_zip_fp = f;
    g_zip_path = strdup(apk_path);
    g_entries = entries;
    g_entry_count = count;
    mutexUnlock(&g_zip_lock);
    return true;
}

void apk_zip_shutdown(void) {
    if (!g_zip_lock_inited) return;
    mutexLock(&g_zip_lock);
    if (g_zip_fp) {
        fclose(g_zip_fp);
        g_zip_fp = NULL;
    }
    free(g_zip_path);
    g_zip_path = NULL;
    if (g_entries) {
        for (size_t i = 0; i < g_entry_count; i++) free(g_entries[i].name);
        free(g_entries);
        g_entries = NULL;
    }
    g_entry_count = 0;
    mutexUnlock(&g_zip_lock);
}

const char* apk_zip_path(void) { return g_zip_path; }

size_t apk_zip_entry_count(void) { return g_entry_count; }

bool apk_zip_find(
    const char* name,
    int64_t* out_data_offset,
    uint64_t* out_comp_size,
    uint64_t* out_uncomp_size,
    uint16_t* out_method
) {
    if (!g_zip_lock_inited || !name) return false;
    mutexLock(&g_zip_lock);
    const ZipEntry* e = find_entry_locked(name);
    bool ok = false;
    if (e && g_zip_fp) {
        int64_t data_off = 0;
        if (compute_data_offset_locked(e, &data_off)) {
            if (out_data_offset) *out_data_offset = data_off;
            if (out_comp_size) *out_comp_size = e->comp_size;
            if (out_uncomp_size) *out_uncomp_size = e->uncomp_size;
            if (out_method) *out_method = e->method;
            ok = true;
        }
    }
    mutexUnlock(&g_zip_lock);
    return ok;
}

uint8_t* apk_zip_read(const char* name, size_t* out_size) {
    if (out_size) *out_size = 0;
    if (!g_zip_lock_inited || !name) return NULL;

    mutexLock(&g_zip_lock);
    const ZipEntry* e = find_entry_locked(name);
    if (!e || !g_zip_fp) {
        mutexUnlock(&g_zip_lock);
        return NULL;
    }
    int64_t data_off = 0;
    if (!compute_data_offset_locked(e, &data_off)) {
        mutexUnlock(&g_zip_lock);
        return NULL;
    }

    uint64_t comp_sz = e->comp_size;
    uint64_t uncomp_sz = e->uncomp_size;
    uint16_t method = e->method;

    uint8_t* raw = (uint8_t*)malloc(comp_sz ? (size_t)comp_sz : 1);
    if (!raw) {
        mutexUnlock(&g_zip_lock);
        return NULL;
    }
    bool read_ok = (comp_sz == 0) ||
                   (fseeko(g_zip_fp, (off_t)data_off, SEEK_SET) == 0 &&
                    fread(raw, 1, (size_t)comp_sz, g_zip_fp) == (size_t)comp_sz);
    mutexUnlock(&g_zip_lock);

    if (!read_ok) {
        free(raw);
        return NULL;
    }

    if (method == 0) {
        // STORED
        if (out_size) *out_size = (size_t)uncomp_sz;
        return raw;
    }

    if (method == 8) {
        // DEFLATED
        uint8_t* out = (uint8_t*)malloc(uncomp_sz ? (size_t)uncomp_sz : 1);
        if (!out) {
            free(raw);
            return NULL;
        }
        z_stream zs;
        memset(&zs, 0, sizeof zs);
        zs.next_in = raw;
        zs.avail_in = (uInt)comp_sz;
        zs.next_out = out;
        zs.avail_out = (uInt)uncomp_sz;
        int rc = inflateInit2(&zs, -MAX_WBITS);
        if (rc == Z_OK) {
            rc = inflate(&zs, Z_FINISH);
            inflateEnd(&zs);
        }
        free(raw);
        if (rc != Z_STREAM_END && rc != Z_OK) {
            free(out);
            return NULL;
        }
        if (out_size) *out_size = (size_t)zs.total_out;
        return out;
    }

    free(raw);
    return NULL;
}
