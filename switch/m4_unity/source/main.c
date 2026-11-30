// SPDX-License-Identifier: MIT
// M4: Boot Unity 6 (Priconne TW v6.0.1) natively on Nintendo Switch using:
//   - switch/bionic (M1/M1b native .so loader + bionic ABI)
//   - switch/gles_nx (M2 ScarletNX EGL/GLES 3 over NVK)
//   - switch/jni_fake_nx (M3 no_std Rust JNI runtime)
//   - switch/libandroid_nx (M4 libandroid + APK ZIP reader)
//
// Press + to exit cleanly. Log goes to stdout (nxlink) and sdmc:/switch/m4_unity/log.txt.

#include <switch.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include "apk_zip.h"
#include "bionic.h"
#include "bionic_tls.h"
#include "gles_nx.h"
#include "jni_abi.h"
#include "jni_fake.h"
#include "jni_varargs_nx.h"
#include "libandroid_nx.h"
#include "so_loader.h"
#include "webview_qr.h"
#include "pad_input.h"

void bionic_net_diag_report(void);


#define APP_DIR "/switch/priconne"
#define LOG_DIR "/switch/m4_unity"

// ---- crash report: libnx calls this on a CPU exception in any thread (data abort, undefined instruction, ...) ----
// One report to nxlink and LOG_DIR/crash.txt: the exception, pc/lr/far with the module they fall in, and the
// frame-pointer chain. Every read of the faulting thread's stack is checked with svcQueryMemory first.
_Alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

static void crash_addr(char* buf, size_t n, uint64_t a) {
    SoModule* m = a ? so_containing((const void*)(uintptr_t)a) : NULL;
    MemoryInfo mi;
    u32 pi;
    if (m) snprintf(buf, n, "%s+0x%llx", so_name(m), (unsigned long long)(a - so_info(m)->base));
    else if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)crash_addr)) && a >= mi.addr && a < mi.addr + mi.size)
        snprintf(buf, n, "nro+0x%llx", (unsigned long long)(a - mi.addr));
    else snprintf(buf, n, "0x%llx", (unsigned long long)a);
}

static bool crash_readable(uint64_t a) {
    MemoryInfo mi;
    u32 pi;
    return a && !(a & 7) && R_SUCCEEDED(svcQueryMemory(&mi, &pi, a)) && (mi.perm & Perm_R) && a >= mi.addr &&
           mi.addr + mi.size - a >= 16;
}

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    static char out[4096];
    char a[160];
    int o = 0;
    o += snprintf(out + o, sizeof out - o, "\n*** m4 CRASH: exception %u, esr 0x%x, thread %p\n", ctx->error_desc,
                  ctx->esr, (void*)(uintptr_t)threadGetCurHandle());
    crash_addr(a, sizeof a, ctx->pc.x);
    o += snprintf(out + o, sizeof out - o, "  pc  %s\n", a);
    crash_addr(a, sizeof a, ctx->lr.x);
    o += snprintf(out + o, sizeof out - o, "  lr  %s\n", a);
    o += snprintf(out + o, sizeof out - o, "  far 0x%llx  sp 0x%llx  fp 0x%llx\n", (unsigned long long)ctx->far.x,
                  (unsigned long long)ctx->sp.x, (unsigned long long)ctx->fp.x);
    for (int i = 0; i < 29 && o < (int)sizeof out - 64; i++)
        o += snprintf(out + o, sizeof out - o, "  x%-2d 0x%016llx%s", i, (unsigned long long)ctx->cpu_gprs[i].x,
                      i % 4 == 3 ? "\n" : "");
    o += snprintf(out + o, sizeof out - o, "\n  backtrace:\n");
    uint64_t fp = ctx->fp.x;
    for (int i = 0; i < 24 && crash_readable(fp) && o < (int)sizeof out - 200; i++) {
        uint64_t next = ((uint64_t*)(uintptr_t)fp)[0], ret = ((uint64_t*)(uintptr_t)fp)[1];
        crash_addr(a, sizeof a, ret);
        o += snprintf(out + o, sizeof out - o, "    %s\n", a);
        if (next <= fp) break;
        fp = next;
    }
    write(1, out, (size_t)o);
    int fd = open(LOG_DIR "/crash.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        write(fd, out, (size_t)o);
        fsync(fd);
        close(fd);
    }
}

// ---- CPU boost while loading ----
// Loading is CPU-bound game work: each screen change runs Unity's UnloadUnusedAssets liveness pass (~470 ms with the
// managed threads stopped) and a full Boehm collection (~130 ms) at the application's default 1020 MHz. FastLoad
// raises the CPU to 1785 MHz (and drops the GPU to its minimum) for as long as it is set, the way games use it on
// loading screens. A watcher turns it on while the guest world is stopped or a frame has run for 150 ms, and off
// again 300 ms after neither holds. With the GPU at its minimum an ordinary frame renders slower, so slow frames
// alone keep it on for at most 5 s, then 2 s off: it cannot hold itself on through its own GPU throttling.
enum { BOOST_POLL_NS = 10000000, BOOST_SLOW_FRAME_NS = 150000000, BOOST_HOLD_NS = 300000000,
       BOOST_SLOW_MAX_NS = 5000000000, BOOST_COOLDOWN_NS = 2000000000 };
static uint64_t g_frame_start_tick; // set by the main loop while a frame renders, 0 between frames
static Thread g_boost_thread;
static bool g_boost_on;

static void boost_set(bool on) {
    if (on == g_boost_on) return;
    Result rc = appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
    char line[96];
    int n = snprintf(line, sizeof line, "m4: cpu boost %s (rc 0x%x) at %llu ms\n", on ? "on" : "off", rc,
                     (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000ull));
    write(1, line, (size_t)n); // not LOG: a stopped guest thread may hold stdout's lock
    if (R_SUCCEEDED(rc)) g_boost_on = on;
}

static void boost_main(void* arg) {
    (void)arg;
    uint64_t last_busy = armTicksToNs(armGetSystemTick()); // start boosted: boot is loading too
    uint64_t slow_since = 0, cooldown_until = 0;
    boost_set(true);
    for (;;) {
        svcSleepThread(BOOST_POLL_NS);
        uint64_t now = armTicksToNs(armGetSystemTick());
        uint64_t f0 = __atomic_load_n(&g_frame_start_tick, __ATOMIC_ACQUIRE);
        bool slow_frame = f0 && now - armTicksToNs(f0) >= BOOST_SLOW_FRAME_NS;
        bool stopped = bionic_world_stopped();
        if (slow_frame) {
            if (!slow_since) slow_since = now;
            if (now - slow_since >= BOOST_SLOW_MAX_NS) {
                cooldown_until = now + BOOST_COOLDOWN_NS;
                slow_since = 0;
            }
        } else {
            slow_since = 0;
        }
        if (stopped || (slow_frame && now >= cooldown_until)) last_busy = now;
        bool want = now - last_busy < BOOST_HOLD_NS;
        if (!stopped && now < cooldown_until) want = false;
        boost_set(want);
    }
}

static void boost_start(void) {
    // above the guest's threads (59) so a stopped or busy world cannot starve it; it sleeps 10 ms at a time
    if (R_SUCCEEDED(threadCreate(&g_boost_thread, boost_main, NULL, NULL, 0x4000, 0x2B, -2)))
        threadStart(&g_boost_thread);
}

// bionic/b_prof.c
void bionic_prof_start(const char* flag_path, bool force);
void bionic_prof_frame(uint64_t render_ns);
#define LIB_DIR "/switch/m1_loader/libs"
#define APK_PATH APP_DIR "/base.apk"

extern int32_t jni_invoke_guest_a64(
    void*           fn_ptr,
    void*           env,
    void*           this_or_class,
    const char*     signature,
    const jf_value* args,
    int32_t         argc,
    jf_value*       ret_out
);

static FILE* g_log;
static Mutex g_log_lock;
static JavaVM* g_vm = NULL;

static void m4_log(const char* fmt, ...) {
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
#define LOG(...) m4_log(__VA_ARGS__)

// ---- jni_fake callbacks ----

static bool cb_load_library(const char* name) {
    if (!name || !*name) return false;
    char fname[256];
    if (strncmp(name, "lib", 3) == 0 && strstr(name, ".so")) {
        snprintf(fname, sizeof fname, "%s", name);
    } else {
        snprintf(fname, sizeof fname, "lib%s.so", name);
    }

    SoModule* m = so_find(fname);
    if (!m) {
        char full[512];
        snprintf(full, sizeof full, "%s/%s", LIB_DIR, fname);
        LOG("m4: load_library(%s) -> %s\n", name, full);
        m = so_load_file(fname, full, true);
        if (!m) {
            LOG("m4: load_library(%s) FAILED\n", name);
            return false;
        }
        const SoInfo* info = so_info(m);
        LOG("m4: loaded %s: %u imports (%u host, %u mod, %u weak, %u unresolved), %llu ms\n",
            fname, info->imports, info->from_host, info->from_module, info->weak_null,
            info->unresolved, (unsigned long long)(info->load_us / 1000));
        for (uint32_t i = 0; i < so_unresolved_count(m) && i < 20; i++) {
            LOG("    unresolved[%u]: %s\n", i, so_unresolved_name(m, i));
        }
        typedef jint (*FnOnLoad)(JavaVM*, void*);
        FnOnLoad on_load = (FnOnLoad)so_sym(m, "JNI_OnLoad");
        if (on_load && g_vm) {
            bionic_thread_attach();
            LOG("m4: calling %s::JNI_OnLoad...\n", fname);
            jint ver = on_load(g_vm, NULL);
            LOG("m4: %s::JNI_OnLoad returned 0x%x\n", fname, ver);
        }
    }
    return true;
}

static void cb_log_message(int32_t level, const char* tag, const char* msg) {
    LOG("[jf/%d/%s] %s\n", level, tag ? tag : "?", msg ? msg : "");
}

static int64_t now_ms(void) {
    return (int64_t)(armTicksToNs(armGetSystemTick()) / 1000000ULL);
}

extern const SoSymbol* sles_stub_symbols(size_t* count);

extern void*   nx_mc_create(const char* mime);
extern int32_t nx_mc_configure(void* decoder, int32_t width, int32_t height);
extern int32_t nx_mc_queue_input(void* decoder, const uint8_t* data, size_t len, int64_t pts_us, int32_t flags);
extern int32_t nx_mc_dequeue_output(void* decoder, uint8_t** out_planes, int32_t* out_strides, int32_t* out_sizes,
                                    int32_t* out_width, int32_t* out_height, int64_t* out_pts_us);
extern void    nx_mc_release_frame(void* decoder, int32_t frame_index);
extern void    nx_mc_destroy(void* decoder);

// ---- Switch Software Keyboard (swkbd) bridge for Unity TouchScreenKeyboard ----
// Unity invokes showSoftInput() from UnityMain during a JNI call; swkbdShow() is a blocking
// Horizon library applet and must run on the host main thread between frames.
static Mutex   g_kbd_lock;
static bool    g_kbd_pending = false;
static char    g_kbd_initial[512];
static int32_t g_kbd_type = 0;
static bool    g_kbd_multiline = false;

static void cb_soft_input_show(const char* initial_text, int32_t input_type, bool multiline) {
    mutexLock(&g_kbd_lock);
    snprintf(g_kbd_initial, sizeof(g_kbd_initial), "%s", initial_text ? initial_text : "");
    g_kbd_type = input_type;
    g_kbd_multiline = multiline;
    g_kbd_pending = true;
    mutexUnlock(&g_kbd_lock);
    LOG("m5-kbd: showSoftInput queued (type=%d multiline=%d initial=\"%s\")\n",
        input_type, multiline ? 1 : 0, initial_text ? initial_text : "");
}

static void cb_soft_input_hide(void) {
    mutexLock(&g_kbd_lock);
    g_kbd_pending = false;
    mutexUnlock(&g_kbd_lock);
}

static void pump_swkbd_if_pending(bool* prev_touch, float last_tx, float last_ty) {
    char initial[512];
    int32_t input_type = 0;
    bool multiline = false;

    mutexLock(&g_kbd_lock);
    if (!g_kbd_pending) {
        mutexUnlock(&g_kbd_lock);
        return;
    }
    memcpy(initial, g_kbd_initial, sizeof(initial));
    input_type = g_kbd_type;
    multiline = g_kbd_multiline;
    g_kbd_pending = false;
    mutexUnlock(&g_kbd_lock);

    // Release any active touch before handing focus to the Horizon swkbd applet.
    if (*prev_touch) {
        jni_fake_unity_inject_touch(1 /* UP */, 0, last_tx, last_ty, now_ms());
        *prev_touch = false;
    }

    SwkbdConfig kbd;
    Result rc = swkbdCreate(&kbd, 0);
    if (R_FAILED(rc)) {
        LOG("m5-kbd: swkbdCreate failed (0x%x)\n", rc);
        jni_fake_unity_set_input_text(initial, true);
        return;
    }

    swkbdConfigMakePresetDefault(&kbd);
    // Unity TouchScreenKeyboardType: 1=ASCIICapable, 3=URL, 4=NumberPad, 5=PhonePad, 7=Email, 11=DecimalPad
    if (input_type == 4 || input_type == 5 || input_type == 11) {
        swkbdConfigSetType(&kbd, SwkbdType_NumPad);
    } else if (input_type == 1 || input_type == 3 || input_type == 7) {
        swkbdConfigSetType(&kbd, SwkbdType_QWERTY);
    } else {
        swkbdConfigSetType(&kbd, SwkbdType_Normal);
    }
    swkbdConfigSetReturnButtonFlag(&kbd, multiline ? 1 : 0);
    swkbdConfigSetBlurBackground(&kbd, 1);
    swkbdConfigSetStringLenMax(&kbd, 500);
    if (initial[0] != '\0') {
        swkbdConfigSetInitialText(&kbd, initial);
    }

    char out_buf[512] = { 0 };
    rc = swkbdShow(&kbd, out_buf, sizeof(out_buf));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc)) {
        LOG("m5-kbd: swkbd accepted (%zu bytes)\n", strlen(out_buf));
        // Deliver string first, pump one Unity frame so InputField commits it, then close soft input.
        jni_fake_unity_set_input_text(out_buf, false);
        jni_fake_unity_render_frame();
        jni_fake_unity_set_input_text(out_buf, true);
    } else {
        LOG("m5-kbd: swkbd cancelled/closed (0x%x)\n", rc);
        jni_fake_unity_set_input_text(initial, true);
    }
}

// ---- in-game HTTP benchmark: the same plain-HTTP download as sdtool's httpbench, from a thread of our own while the
// game runs, to tell the system's network speed under the game's load from the game's own downloader ----
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
static void http_bench_once(void) {
    const char* host = "img-pc.so-net.tw";
    const char* path = "/dl/pool/Movie/e9/e99aee72107bf580"; // 5.5 MB, cached at the CDN
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, "80", &hints, &res) != 0 || !res) { LOG("m4-bench: getaddrinfo failed\n"); return; }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { LOG("m4-bench: connect failed\n"); freeaddrinfo(res); close(fd); return; }
    freeaddrinfo(res);
    char req[256];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    send(fd, req, (size_t)n, 0);
    static char buf[8192];
    uint64_t total = 0, reads = 0, in_read = 0, first = 0;
    for (;;) {
        uint64_t a = armGetSystemTick();
        ssize_t r = read(fd, buf, sizeof buf);
        in_read += armGetSystemTick() - a;
        if (r <= 0) break;
        if (!first) first = armGetSystemTick();
        total += (uint64_t)r;
        reads++;
    }
    double secs = first ? (double)armTicksToNs(armGetSystemTick() - first) / 1e9 : 0.0;
    LOG("m4-bench: in-game plain HTTP %llu bytes in %.2f s = %.2f MB/s (%llu reads of 8 KB, %.2f ms in read)\n",
        (unsigned long long)total, secs, secs > 0 ? (double)total / 1048576.0 / secs : 0.0, (unsigned long long)reads,
        reads ? (double)armTicksToNs(in_read) / 1e6 / (double)reads : 0.0);
    close(fd);
}
static void http_bench_thread(void* arg) {
    (void)arg;
    for (int i = 0; i < 6; i++) { // every 30 s for 3 minutes: before, during and after the game's download
        svcSleepThread(30ll * 1000000000ll);
        http_bench_once();
    }
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    mutexInit(&g_log_lock);
    // Use expanded BSD socket buffers & 8 concurrent sessions for Priconne's parallel HTTPS asset downloader.
    SocketInitConfig sock_cfg = *socketGetDefaultInitConfig();
    // mtheall/ftpd's buffers (source/switch/init.c), as sphaira's too: the asset download ran at ~1 MB/s with
    // 256 KiB / 512 KiB, every read waiting ~10 ms in bsd for its 8 KiB
    sock_cfg.tcp_tx_buf_size     = 1 * 1024 * 1024;
    sock_cfg.tcp_rx_buf_size     = 1 * 1024 * 1024;
    sock_cfg.tcp_tx_buf_max_size = 4 * 1024 * 1024;
    sock_cfg.tcp_rx_buf_max_size = 4 * 1024 * 1024;
    sock_cfg.sb_efficiency       = 8;
    sock_cfg.num_bsd_sessions    = 8;
    socketInitialize(&sock_cfg);
    int nxlink = nxlinkStdio();

    mkdir(APP_DIR, 0777);
    mkdir(APP_DIR "/root", 0777);
    mkdir(APP_DIR "/files", 0777);
    mkdir(APP_DIR "/cache", 0777);
    mkdir(APP_DIR "/external", 0777);
    mkdir(LOG_DIR, 0777);
    g_log = fopen(LOG_DIR "/log.txt", "w");

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    LOG("m4_unity (Priconne_X86 M4), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    // sampling profiler + per-second counters (bionic/b_prof.c), when the flag file exists
    bool prof_arg = false; // nxlink --args --prof
    for (int i = 1; i < argc; i++) prof_arg |= !strcmp(argv[i], "--prof");
    bionic_prof_start(LOG_DIR "/prof", prof_arg);
    if (prof_arg) setenv("GC_PRINT_STATS", "1", 1); // Boehm (in libil2cpp) reports each collection on stdout
    boost_start();
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LOG("applet type %d, memory %llu/%llu MiB\n", appletGetAppletType(),
        (unsigned long long)(used >> 20), (unsigned long long)(total >> 20));

    // 1. Initialize bionic + TLS
    so_set_log(m4_log);
    static const BionicConfig bcfg = {
        .root = APP_DIR "/root",
        .lib_dir = LIB_DIR,
        .package = "tw.sonet.princessconnect",
        .log = m4_log,
    };
    bionic_init(&bcfg);
    // the main thread runs Unity's frame: at the guest threads' priority, so it is time-sliced with them
    // (bionic_internal.h, BIONIC_GUEST_PRIORITY)
    svcSetThreadPriority(CUR_THREAD_HANDLE, 59);
    bionic_thread_attach();
    mutexInit(&g_kbd_lock);
    appletSetMediaPlaybackState(true); // prevent auto-sleep during long asset downloads / cutscenes

    // 2. Initialize libandroid_nx (APK ZIP index + ANativeWindow)
    void* native_win = gles_nx_native_window();
    gles_nx_set_window_size(1280, 720);
    if (!libandroid_nx_init(APK_PATH, native_win, 1280, 720)) {
        LOG("FATAL: failed to open %s\n", APK_PATH);
        goto done;
    }
    LOG("m4: indexed %s (%zu ZIP entries), native_win=%p\n",
        APK_PATH, apk_zip_entry_count(), native_win);

    // 3. Combine host symbol tables: bionic + gles_nx + libandroid_nx + sles null-sink stub
    size_t nb = 0, ng = 0, na = 0, ns = 0;
    const SoSymbol* bs = bionic_symbols(&nb);
    const SoSymbol* gs = gles_nx_symbols(&ng);
    const SoSymbol* as = libandroid_nx_symbols(&na);
    const SoSymbol* ss = sles_stub_symbols(&ns);
    SoSymbol* all = (SoSymbol*)malloc((nb + ng + na + ns) * sizeof(SoSymbol));
    memcpy(all, bs, nb * sizeof(SoSymbol));
    memcpy(all + nb, gs, ng * sizeof(SoSymbol));
    memcpy(all + nb + ng, as, na * sizeof(SoSymbol));
    memcpy(all + nb + ng + na, ss, ns * sizeof(SoSymbol));
    webview_qr_install(all, nb + ng + na + ns, m4_log); // a QR code in place of in-game WebViews
    so_set_host_symbols(all, nb + ng + na + ns);
    LOG("m4: host symbols: %zu bionic + %zu EGL/GLES + %zu libandroid + %zu sles = %zu total\n",
        nb, ng, na, ns, nb + ng + na + ns);

    // Let jni_fake's ClassLoader.findLibrary() find our .so libraries in LIB_DIR
    setenv("JNI_FAKE_LIB_DIR", LIB_DIR, 1);

    // 4. Initialize jni_fake (no_std Rust JNI runtime)
    JniFakeConfig jcfg = {
        .package_name = "tw.sonet.princessconnect",
        .data_dir = APP_DIR "/files",
        .cache_dir = APP_DIR "/cache",
        .external_files_dir = APP_DIR "/external",
        .apk_path = APK_PATH,
        .webview_socket_path = "",
        .display_width = 1280,
        .display_height = 720,
        .display_dpi = 240,
        .refresh_rate = 60.0f,
    };
    JniFakeCallbacks jcbs = { 0 };
    jcbs.load_library = cb_load_library;
    jcbs.invoke_guest_native = jni_invoke_guest_a64;
    jcbs.soft_input_show = cb_soft_input_show;
    jcbs.soft_input_hide = cb_soft_input_hide;
    jcbs.log_message = cb_log_message;
    jcbs.read_asset = libandroid_nx_read_asset;
    jcbs.free_asset = libandroid_nx_free_asset;
    jcbs.mc_create = nx_mc_create;
    jcbs.mc_configure = nx_mc_configure;
    jcbs.mc_queue_input = nx_mc_queue_input;
    jcbs.mc_dequeue_output = nx_mc_dequeue_output;
    jcbs.mc_release_frame = nx_mc_release_frame;
    jcbs.mc_destroy = nx_mc_destroy;

    if (jni_fake_init(&jcfg, &jcbs) != JNI_OK) {
        LOG("FATAL: jni_fake_init failed\n");
        goto done;
    }
    jni_fake_nx_wrap_init();
    g_vm = jni_fake_nx_get_vm();
    JNIEnv* env = jni_fake_nx_get_env();
    LOG("m4: jni_fake initialized (vm=%p env=%p)\n", (void*)g_vm, (void*)env);

    // 5. Load libmain.so -> JNI_OnLoad registers NativeLoader.load
    if (!cb_load_library("main")) {
        LOG("FATAL: failed to load libmain.so\n");
        goto done;
    }

    // 6. Call NativeLoader.load(LIB_DIR) -> loads libunity.so + libil2cpp.so
    void* nl_load = jni_fake_lookup_native("com/unity3d/player/NativeLoader", "load", "(Ljava/lang/String;)Z");
    if (nl_load) {
        jclass nl_cls = (*env)->FindClass(env, "com/unity3d/player/NativeLoader");
        jstring dir_str = (*env)->NewStringUTF(env, LIB_DIR);
        jf_value arg = { .l = dir_str };
        jf_value ret = { 0 };
        LOG("m4: calling NativeLoader.load(%s)...\n", LIB_DIR);
        jni_invoke_guest_a64(nl_load, env, nl_cls, "(Ljava/lang/String;)Z", &arg, 1, &ret);
        LOG("m4: NativeLoader.load returned %d (trap_hits=%u)\n", (int)ret.z, so_trap_hits());
    } else {
        LOG("m4: NativeLoader.load not registered, loading libunity.so directly\n");
        cb_load_library("unity");
    }

    // 7. Call UnityPlayer.initJni(activity, 0) on UnityPlayerForActivityOrService
    void* init_jni = jni_fake_lookup_native("com/unity3d/player/UnityPlayer", "initJni",
                                            "(Landroid/content/Context;I)V");
    if (init_jni) {
        jclass up_cls = (*env)->FindClass(env, "com/unity3d/player/UnityPlayer");
        jclass up_act_cls = (*env)->FindClass(env, "com/unity3d/player/UnityPlayerForActivityOrService");
        jobject player = up_act_cls ? (*env)->AllocObject(env, up_act_cls) : NULL;
        jfieldID act_fid = (*env)->GetStaticFieldID(env, up_cls, "currentActivity", "Landroid/app/Activity;");
        jobject activity = act_fid ? (*env)->GetStaticObjectField(env, up_cls, act_fid) : NULL;
        jf_value args[2] = { { .l = activity }, { .i = 0 } };
        jf_value ret = { 0 };
        LOG("m4: calling UnityPlayer.initJni(player=%p, activity=%p, 0)...\n",
            (void*)player, (void*)activity);
        jni_invoke_guest_a64(init_jni, env, player ? player : up_cls,
                             "(Landroid/content/Context;I)V", args, 2, &ret);
        LOG("m4: UnityPlayer.initJni returned (trap_hits=%u)\n", so_trap_hits());
    } else {
        LOG("m4: WARNING: UnityPlayer.initJni not registered!\n");
    }

    // 8. Attach Surface & drive Unity render loop
    LOG("m4: calling jni_fake_unity_on_surface(%p)...\n", native_win);
    jni_fake_unity_on_surface(native_win);
    LOG("m4: surface attached, entering render loop (hold + and - to exit)\n");
    if (getenv("M4_HTTP_BENCH")) { // the in-game download benchmark, on demand only
        static Thread bench_thread;
        if (R_SUCCEEDED(threadCreate(&bench_thread, http_bench_thread, NULL, NULL, 64 * 1024, 0x2C, -2)))
            threadStart(&bench_thread);
    }

    int frame = 0;
    bool prev_touch = false;
    pad_input_init(m4_log);
    float last_tx = 0.0f, last_ty = 0.0f;

    while (appletMainLoop()) {
        padUpdate(&pad);
        webview_qr_update();

        // Forward Switch touch screen -> Unity MotionEvent
        HidTouchScreenState touch = { 0 };
        bool touch_read = hidGetTouchScreenStates(&touch, 1);
        if (pad_input_update(&pad, (touch_read && touch.count > 0) || prev_touch, (uint64_t)now_ms())) {
            LOG("m4: + and - held at frame %d, exiting\n", frame);
            break;
        }
        if (touch_read) {
            if (touch.count > 0) {
                float tx = (float)touch.touches[0].x;
                float ty = (float)touch.touches[0].y;
                int32_t action = prev_touch ? 2 /* MOVE */ : 0 /* DOWN */;
                bool handled = jni_fake_unity_inject_touch(action, 0, tx, ty, now_ms());
                if (!prev_touch) {
                    LOG("m4: touch DOWN (%.0f, %.0f) -> %d\n", tx, ty, handled ? 1 : 0);
                }
                prev_touch = true;
                last_tx = tx;
                last_ty = ty;
            } else if (prev_touch) {
                bool handled = jni_fake_unity_inject_touch(1 /* UP */, 0, last_tx, last_ty, now_ms());
                LOG("m4: touch UP (%.0f, %.0f) -> %d\n", last_tx, last_ty, handled ? 1 : 0);
                prev_touch = false;
            }
        }

        pump_swkbd_if_pending(&prev_touch, last_tx, last_ty);

extern uint64_t g_bionic_fs_reads;
extern uint64_t g_bionic_fs_writes;
extern uint64_t g_bionic_net_rx;

        uint64_t render_t0 = armGetSystemTick();
        __atomic_store_n(&g_frame_start_tick, render_t0, __ATOMIC_RELEASE);
        bool ok = jni_fake_unity_render_frame();
        __atomic_store_n(&g_frame_start_tick, 0, __ATOMIC_RELEASE);
        bionic_prof_frame(armTicksToNs(armGetSystemTick() - render_t0));
        frame++;
        bionic_net_diag_report();
        if (frame == 1 || frame == 10 || frame % 60 == 0) {
            LOG("m4: frame %d (render=%d, trap_hits=%u, rd=%lluK wr=%lluK rx=%lluK)\n",
                frame, ok ? 1 : 0, so_trap_hits(),
                (unsigned long long)(g_bionic_fs_reads / 1024),
                (unsigned long long)(g_bionic_fs_writes / 1024),
                (unsigned long long)(g_bionic_net_rx / 1024));
        }
        svcSleepThread(4 * 1000 * 1000LL);
    }

extern void bionic_db_flush_all(void);
done:
    appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
    bionic_db_flush_all();
    appletSetMediaPlaybackState(false);
    LOG("m4: exiting (total trap_hits=%u)\n", so_trap_hits());
    if (g_log) fclose(g_log);
    svcSleepThread(50 * 1000 * 1000LL);
    socketExit();
    return 0;
}
