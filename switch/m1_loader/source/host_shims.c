// SPDX-License-Identifier: MIT
// The test's own host symbols, next to the bionic layer's (switch/bionic).
#include <switch.h>

#include <stdarg.h>
#include <stdio.h>

#include "so_loader.h"

void m1_log(const char* fmt, ...);

int host_counter; // a data object the guest imports (GLOB_DAT)

static void shim_host_log(const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    m1_log("[guest] %s\n", buf);
}

const SoSymbol g_test_symbols[] = {
    {"host_log", (void*)shim_host_log},
    {"host_counter", (void*)&host_counter},
};
const size_t g_test_symbol_count = sizeof g_test_symbols / sizeof *g_test_symbols;
