// SPDX-License-Identifier: MIT
// Fast read-only ZIP/APK reader for Nintendo Switch (parses Central Directory once, binary search + zlib inflate).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Open an APK/ZIP file and index its Central Directory. Returns true on success.
bool apk_zip_init(const char* apk_path);

// Close and free the index.
void apk_zip_shutdown(void);

// Return the APK path passed to apk_zip_init (or NULL if not initialized).
const char* apk_zip_path(void);

// Number of indexed entries.
size_t apk_zip_entry_count(void);

// Look up an entry by exact ZIP path (e.g. "assets/bin/Data/globalgamemanagers").
// Returns true if found and fills out_data_offset (file offset of raw payload), out_comp_size, out_uncomp_size, out_method.
bool apk_zip_find(
    const char* name,
    int64_t* out_data_offset,
    uint64_t* out_comp_size,
    uint64_t* out_uncomp_size,
    uint16_t* out_method
);

// Read and decompress (if needed) an entry into a newly malloc'd buffer. Caller frees with free().
// Returns NULL if not found or on error.
uint8_t* apk_zip_read(const char* name, size_t* out_size);
