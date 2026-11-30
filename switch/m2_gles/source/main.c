// SPDX-License-Identifier: MIT
// M2: "GLES triangle". Loads libgles_tri.so (embedded; guest/gles_tri.c), an NDK-style GLES3 program, with the bionic
// layer (switch/bionic), and runs it on ScarletNX's EGL/GLES-over-Vulkan layer (switch/gles_nx) on NVK.
// The + button stops it early. The log goes to stdout (nxlink) and sdmc:/switch/m2_gles/log.txt.
#include <switch.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "bionic.h"
#include "bionic_tls.h"
#include "gles_nx.h"
#include "libgles_tri_so.h"
#include "m2_host.h"
#include "so_loader.h"

extern const SoSymbol g_test_symbols[];
extern const size_t g_test_symbol_count;

#define DIR "sdmc:/switch/m2_gles"
#define FRAMES 600

static FILE* g_log;
static Mutex g_log_lock;

void m2_log(const char* fmt, ...) {
    mutexLock(&g_log_lock);
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    fflush(stdout);
    if (g_log) {
        va_start(a, fmt);
        vfprintf(g_log, fmt, a);
        va_end(a);
        fflush(g_log);
    }
    mutexUnlock(&g_log_lock);
}

// the guest's log: one line per call
static void guest_log(const char* fmt, ...) {
    char buf[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    m2_log("%s\n", buf);
}

static PadState g_pad;

static bool guest_should_quit(void) {
    padUpdate(&g_pad);
    return (padGetButtonsDown(&g_pad) & HidNpadButton_Plus) != 0;
}

static uint64_t guest_now_us(void) { return armTicksToNs(armGetSystemTick()) / 1000; }

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    mutexInit(&g_log_lock);
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    mkdir(DIR, 0777);
    g_log = fopen(DIR "/log.txt", "w");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);

    m2_log("m2_gles (Priconne_X86 M2), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    m2_log("applet type %d, memory %llu/%llu MiB\n", appletGetAppletType(), (unsigned long long)(used >> 20),
           (unsigned long long)(total >> 20));

    so_set_log(m2_log);
    static const BionicConfig config = {
        .root = DIR "/root",
        .lib_dir = DIR "/libs",
        .package = "tw.sonet.princessconnect",
        .log = m2_log,
    };
    mkdir(DIR "/root", 0777);
    bionic_init(&config);

    bionic_tls_install(); // guest code on this thread reads TPIDR_EL0

    // host symbols: the bionic layer's, the EGL/GLES layer's, then the test's own
    size_t nb, ng;
    const SoSymbol* bs = bionic_symbols(&nb);
    const SoSymbol* gs = gles_nx_symbols(&ng);
    SoSymbol* all = malloc((nb + ng + g_test_symbol_count) * sizeof *all);
    memcpy(all, bs, nb * sizeof *all);
    memcpy(all + nb, gs, ng * sizeof *all);
    memcpy(all + nb + ng, g_test_symbols, g_test_symbol_count * sizeof *all);
    so_set_host_symbols(all, nb + ng + g_test_symbol_count);
    m2_log("host symbols: %zu bionic + %zu EGL/GLES + %zu test\n", nb, ng, g_test_symbol_count);

    int failed = -1;
    SoModule* m = so_load_memory("libgles_tri.so", libgles_tri_so, libgles_tri_so_size, true);
    if (!m) {
        m2_log("FAIL: libgles_tri.so did not load\n");
    } else {
        const SoInfo* info = so_info(m);
        m2_log("libgles_tri.so: %u imports, %u host, %u unresolved\n", info->imports, info->from_host, info->unresolved);
        for (uint32_t i = 0; i < so_unresolved_count(m); i++) m2_log("  unresolved: %s\n", so_unresolved_name(m, i));
        m2_log("%s imports resolved: %u unresolved (must be 0)\n", info->unresolved ? "FAIL" : "PASS", info->unresolved);
        int (*entry)(const GuestHost*) = (int (*)(const GuestHost*))so_sym(m, "gles_tri_main");
        if (!entry) {
            m2_log("FAIL: gles_tri_main not exported\n");
        } else if (info->unresolved == 0) {
            GuestHost host = {
                .window = gles_nx_native_window(),
                .log = guest_log,
                .frames = FRAMES,
                .should_quit = guest_should_quit,
                .now_us = guest_now_us,
            };
            failed = entry(&host);
        }
    }

    gles_nx_shutdown();
    if (m) so_unload(m);
    m2_log("== result: %s (guest reported %d failed checks)\n", failed == 0 ? "ALL PASS" : "FAILED", failed);
    if (g_log) fclose(g_log);
    socketExit();
    return 0;
}
