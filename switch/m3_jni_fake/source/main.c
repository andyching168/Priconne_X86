// SPDX-License-Identifier: MIT
// M3: jni_fake no_std + alloc running natively on Nintendo Switch (aarch64-nintendo-switch-freestanding)
// with pal_nx.c, tested from both host C and an Android AArch64 guest .so loaded via so_loader.

#include <switch.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bionic.h"
#include "bionic_tls.h"
#include "jni_abi.h"
#include "jni_fake.h"
#include "libjni_guest_so.h"
#include "so_loader.h"

#define DIR "sdmc:/switch/m3_jni_fake"

static FILE* g_log;
static Mutex g_log_lock;
static int g_pass, g_fail;

static void m3_log(const char* fmt, ...) {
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
#define LOG(...) m3_log(__VA_ARGS__)

static void check(bool ok, const char* what, const char* detail_fmt, ...) {
    char detail[256] = "";
    if (detail_fmt) {
        va_list a;
        va_start(a, detail_fmt);
        vsnprintf(detail, sizeof detail, detail_fmt, a);
        va_end(a);
    }
    LOG("  %s %-36s %s\n", ok ? "PASS" : "FAIL", what, detail);
    if (ok)
        g_pass++;
    else
        g_fail++;
}

// ---- host callbacks for jni_fake ----

static int g_invoke_calls = 0;

static bool cb_load_library(const char* name) {
    LOG("    [cb] load_library(%s)\n", name ? name : "(null)");
    return true;
}

static int32_t cb_invoke_guest_native(
    void* fn_ptr,
    void* env,
    void* this_or_class,
    const char* signature,
    const jf_value* args,
    int32_t argc,
    jf_value* ret_out
) {
    (void)args;
    g_invoke_calls++;
    if (!fn_ptr) return -1;
    // Our guest registered nativeRender: ()Z
    if (signature && strcmp(signature, "()Z") == 0 && argc == 0) {
        typedef jboolean (*FnBool0)(JNIEnv*, jobject);
        jboolean r = ((FnBool0)fn_ptr)((JNIEnv*)env, (jobject)this_or_class);
        if (ret_out) ret_out->z = r;
        return 0;
    }
    return -1;
}

static void cb_log_message(int32_t level, const char* tag, const char* msg) {
    LOG("    [jf/%d/%s] %s\n", level, tag ? tag : "?", msg ? msg : "");
}

// ---- 1. Core JNIEnv / JavaVM ABI ----

static void test_core_jni(JavaVM* vm, JNIEnv* env) {
    LOG("== 1. Core JavaVM & JNIEnv ABI\n");

    check(vm != NULL && *vm != NULL, "jni_fake_get_vm", "vm=%p", (void*)vm);
    check(env != NULL && *env != NULL, "jni_fake_get_env", "env=%p", (void*)env);

    void* got_env = NULL;
    jint rc = (*vm)->GetEnv(vm, &got_env, JNI_VERSION_1_6);
    check(rc == JNI_OK && got_env == (void*)env, "JavaVM.GetEnv(1.6)", "rc=%d env=%p", rc, got_env);

    void* att_env = NULL;
    rc = (*vm)->AttachCurrentThread(vm, &att_env, NULL);
    check(rc == JNI_OK && att_env == (void*)env, "JavaVM.AttachCurrentThread", "rc=%d", rc);

    jint ver = (*env)->GetVersion(env);
    check(ver == JNI_VERSION_1_6, "JNIEnv.GetVersion", "0x%x", ver);

    // Strings
    jstring js = (*env)->NewStringUTF(env, "Priconne-Switch-M3-\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88");
    check(js != NULL, "NewStringUTF", "handle=%p", js);
    jsize ulen = (*env)->GetStringUTFLength(env, js);
    const char* utf = (*env)->GetStringUTFChars(env, js, NULL);
    check(utf != NULL && ulen == 28 && strcmp(utf, "Priconne-Switch-M3-\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88") == 0,
          "GetStringUTFChars (UTF-8)", "len=%d", ulen);
    (*env)->ReleaseStringUTFChars(env, js, utf);
    (*env)->DeleteLocalRef(env, js);

    // IntArray
    jintArray ia = (*env)->NewIntArray(env, 4);
    jint src[4] = { 10, 20, 30, 40 };
    jint dst[4] = { 0, 0, 0, 0 };
    (*env)->SetIntArrayRegion(env, ia, 0, 4, src);
    (*env)->GetIntArrayRegion(env, ia, 0, 4, dst);
    check(dst[0] == 10 && dst[1] == 20 && dst[2] == 30 && dst[3] == 40,
          "IntArray region roundtrip", "[%d,%d,%d,%d]", dst[0], dst[1], dst[2], dst[3]);

    jint* elems = (*env)->GetIntArrayElements(env, ia, NULL);
    if (elems) {
        elems[2] = 999;
        (*env)->ReleaseIntArrayElements(env, ia, elems, 0);
    }
    (*env)->GetIntArrayRegion(env, ia, 0, 4, dst);
    check(dst[2] == 999, "IntArrayElements commit", "dst[2]=%d", dst[2]);
    (*env)->DeleteLocalRef(env, ia);

    // DirectByteBuffer
    uint8_t backing[64];
    memset(backing, 0x5A, sizeof backing);
    jobject dbb = (*env)->NewDirectByteBuffer(env, backing, sizeof backing);
    void* addr = (*env)->GetDirectBufferAddress(env, dbb);
    jlong cap = (*env)->GetDirectBufferCapacity(env, dbb);
    check(addr == backing && cap == 64, "DirectByteBuffer", "addr=%p cap=%lld", addr, (long long)cap);
    (*env)->DeleteLocalRef(env, dbb);

    // Refs + PushLocalFrame / PopLocalFrame
    jstring r1 = (*env)->NewStringUTF(env, "ref-test");
    jobject g1 = (*env)->NewGlobalRef(env, r1);
    jweak w1 = (*env)->NewWeakGlobalRef(env, r1);
    check((*env)->GetObjectRefType(env, r1) == JNILocalRefType &&
          (*env)->GetObjectRefType(env, g1) == JNIGlobalRefType &&
          (*env)->GetObjectRefType(env, w1) == JNIWeakGlobalRefType,
          "GetObjectRefType (L/G/W)", NULL);
    check((*env)->IsSameObject(env, r1, g1) == JNI_TRUE &&
          (*env)->IsSameObject(env, g1, w1) == JNI_TRUE,
          "IsSameObject across ref types", NULL);

    (*env)->PushLocalFrame(env, 16);
    jstring inner = (*env)->NewStringUTF(env, "promoted");
    jstring temp = (*env)->NewStringUTF(env, "discarded");
    (void)temp;
    jstring promoted = (jstring)(*env)->PopLocalFrame(env, inner);
    const char* ps = (*env)->GetStringUTFChars(env, promoted, NULL);
    check(ps != NULL && strcmp(ps, "promoted") == 0, "Push/PopLocalFrame promote", "val=%s", ps ? ps : "(null)");
    (*env)->ReleaseStringUTFChars(env, promoted, ps);
    (*env)->DeleteLocalRef(env, promoted);
    (*env)->DeleteWeakGlobalRef(env, w1);
    (*env)->DeleteGlobalRef(env, g1);
    (*env)->DeleteLocalRef(env, r1);

    // Exceptions
    jclass ex_cls = (*env)->FindClass(env, "java/lang/IllegalStateException");
    check((*env)->ExceptionCheck(env) == JNI_FALSE, "ExceptionCheck initially false", NULL);
    (*env)->ThrowNew(env, ex_cls, "boom");
    check((*env)->ExceptionCheck(env) == JNI_TRUE, "ExceptionCheck after ThrowNew", NULL);
    jthrowable ex = (*env)->ExceptionOccurred(env);
    check(ex != NULL, "ExceptionOccurred non-null", "ex=%p", ex);
    (*env)->DeleteLocalRef(env, ex);
    (*env)->ExceptionClear(env);
    check((*env)->ExceptionCheck(env) == JNI_FALSE, "ExceptionClear resets state", NULL);
}

// ---- 2. Builtin Android / Unity / Cygames classes & SD persistence ----

static void test_builtin_classes_and_sd(JNIEnv* env) {
    LOG("== 2. Builtin classes, clocks & SD SharedPreferences\n");

    const char* classes[] = {
        "com/unity3d/player/UnityPlayer",
        "android/content/Context",
        "android/content/SharedPreferences",
        "android/media/MediaCodec",
        "net/gree/unitywebview/CWebViewPlugin",
        "jp/co/cygames/timenativeplugin/TimeNativePlugin",
        "jp/co/cygames/sdpathgetter/SDPathGetter",
        "android/os/Build",
        "java/lang/System",
    };
    int found = 0;
    for (size_t i = 0; i < sizeof classes / sizeof *classes; i++) {
        jclass c = (*env)->FindClass(env, classes[i]);
        if (c) {
            found++;
            (*env)->DeleteLocalRef(env, c);
        }
    }
    check(found == (int)(sizeof classes / sizeof *classes), "FindClass core builtin classes",
          "%d/%zu", found, sizeof classes / sizeof *classes);

    // TimeNativePlugin: monotonic & wall clock
    jclass tnp = (*env)->FindClass(env, "jp/co/cygames/timenativeplugin/TimeNativePlugin");
    jmethodID mid_rt_ms = (*env)->GetStaticMethodID(env, tnp, "getElapsedRealtime", "()J");
    jmethodID mid_cur_s = (*env)->GetStaticMethodID(env, tnp, "getCurrentTimeSec", "()J");
    jlong t0 = (*env)->CallStaticLongMethodA(env, tnp, mid_rt_ms, NULL);
    svcSleepThread(25 * 1000 * 1000LL);
    jlong t1 = (*env)->CallStaticLongMethodA(env, tnp, mid_rt_ms, NULL);
    jlong wall = (*env)->CallStaticLongMethodA(env, tnp, mid_cur_s, NULL);
    check(t1 - t0 >= 15 && t1 - t0 < 500, "TimeNativePlugin monotonic clock", "dt=%lld ms", (long long)(t1 - t0));
    check(wall > 1700000000LL, "TimeNativePlugin wall clock", "unix=%lld", (long long)wall);
    (*env)->DeleteLocalRef(env, tnp);

    // SDPathGetter
    jclass sdp = (*env)->FindClass(env, "jp/co/cygames/sdpathgetter/SDPathGetter");
    jmethodID mid_data = (*env)->GetStaticMethodID(env, sdp, "getDataPath", "()Ljava/lang/String;");
    jstring dstr = (jstring)(*env)->CallStaticObjectMethodA(env, sdp, mid_data, NULL);
    const char* dutf = dstr ? (*env)->GetStringUTFChars(env, dstr, NULL) : NULL;
    check(dutf != NULL && strcmp(dutf, DIR "/files") == 0, "SDPathGetter.getDataPath",
          "val=%s", dutf ? dutf : "(null)");
    if (dutf) (*env)->ReleaseStringUTFChars(env, dstr, dutf);
    if (dstr) (*env)->DeleteLocalRef(env, dstr);
    (*env)->DeleteLocalRef(env, sdp);

    // SharedPreferences persistence on real SD card
    unlink(DIR "/shared_prefs/m3_prefs.xml");
    jclass ctx_cls = (*env)->FindClass(env, "android/content/Context");
    jobject ctx = (*env)->AllocObject(env, ctx_cls);
    jmethodID mid_get_sp = (*env)->GetMethodID(env, ctx_cls, "getSharedPreferences",
                                               "(Ljava/lang/String;I)Landroid/content/SharedPreferences;");
    jstring sp_name = (*env)->NewStringUTF(env, "m3_prefs");
    jvalue sp_args[2];
    sp_args[0].l = sp_name;
    sp_args[1].i = 0;
    jobject sp = (*env)->CallObjectMethodA(env, ctx, mid_get_sp, sp_args);

    jclass sp_cls = (*env)->FindClass(env, "android/content/SharedPreferences");
    jmethodID mid_edit = (*env)->GetMethodID(env, sp_cls, "edit",
                                             "()Landroid/content/SharedPreferences$Editor;");
    jobject ed = (*env)->CallObjectMethodA(env, sp, mid_edit, NULL);

    jclass ed_cls = (*env)->FindClass(env, "android/content/SharedPreferences$Editor");
    jmethodID mid_put_s = (*env)->GetMethodID(env, ed_cls, "putString",
        "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;");
    jmethodID mid_put_i = (*env)->GetMethodID(env, ed_cls, "putInt",
        "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;");
    jmethodID mid_commit = (*env)->GetMethodID(env, ed_cls, "commit", "()Z");

    jstring k_tok = (*env)->NewStringUTF(env, "token");
    jstring v_tok = (*env)->NewStringUTF(env, "switch-horizon-ok");
    jvalue ps_args[2] = { { .l = k_tok }, { .l = v_tok } };
    (*env)->CallObjectMethodA(env, ed, mid_put_s, ps_args);

    jstring k_vol = (*env)->NewStringUTF(env, "volume");
    jvalue pi_args[2] = { { .l = k_vol }, { .i = 77 } };
    (*env)->CallObjectMethodA(env, ed, mid_put_i, pi_args);

    jboolean committed = (*env)->CallBooleanMethodA(env, ed, mid_commit, NULL);
    check(committed == JNI_TRUE, "SharedPreferences.Editor.commit", NULL);

    // Verify XML file actually persisted on SD card
    struct stat st;
    bool file_ok = (stat(DIR "/shared_prefs/m3_prefs.xml", &st) == 0 && st.st_size > 0);
    check(file_ok, "SharedPreferences XML on SD card", "size=%ld", file_ok ? (long)st.st_size : -1L);

    // Read back via SharedPreferences.getString / getInt
    jmethodID mid_get_s = (*env)->GetMethodID(env, sp_cls, "getString",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    jmethodID mid_get_i = (*env)->GetMethodID(env, sp_cls, "getInt", "(Ljava/lang/String;I)I");
    jstring def_s = (*env)->NewStringUTF(env, "");
    jvalue gs_args[2] = { { .l = k_tok }, { .l = def_s } };
    jstring got_s = (jstring)(*env)->CallObjectMethodA(env, sp, mid_get_s, gs_args);
    const char* got_utf = got_s ? (*env)->GetStringUTFChars(env, got_s, NULL) : NULL;
    jvalue gi_args[2] = { { .l = k_vol }, { .i = -1 } };
    jint got_i = (*env)->CallIntMethodA(env, sp, mid_get_i, gi_args);
    check(got_utf != NULL && strcmp(got_utf, "switch-horizon-ok") == 0 && got_i == 77,
          "SharedPreferences getString/getInt", "s=%s i=%d", got_utf ? got_utf : "(null)", got_i);
    if (got_utf) (*env)->ReleaseStringUTFChars(env, got_s, got_utf);

    // Display update
    jni_fake_update_display(1920, 1080, 320, 60.0f);
    check(true, "jni_fake_update_display(1920x1080)", NULL);
}

// ---- 3. Multi-threaded JNI & no_std sync/TLS isolation ----

typedef struct {
    int id;
    JNIEnv* env;
    int iters;
    int errors;
} MtJob;

static void mt_worker(void* arg) {
    MtJob* j = (MtJob*)arg;
    JNIEnv* env = j->env;
    jclass ex_cls = (*env)->FindClass(env, "java/lang/RuntimeException");

    for (int i = 0; i < j->iters; i++) {
        (*env)->PushLocalFrame(env, 8);
        char buf[32];
        snprintf(buf, sizeof buf, "t%d-%d", j->id, i);
        jstring s = (*env)->NewStringUTF(env, buf);
        const char* u = (*env)->GetStringUTFChars(env, s, NULL);
        if (!u || strcmp(u, buf) != 0) j->errors++;
        (*env)->ReleaseStringUTFChars(env, s, u);

        // Even-numbered threads throw/check/clear; odd threads must NOT see exceptions!
        if ((j->id & 1) == 0) {
            (*env)->ThrowNew(env, ex_cls, buf);
            if ((*env)->ExceptionCheck(env) != JNI_TRUE) j->errors++;
            svcSleepThread(0);
            if ((*env)->ExceptionCheck(env) != JNI_TRUE) j->errors++;
            (*env)->ExceptionClear(env);
            if ((*env)->ExceptionCheck(env) != JNI_FALSE) j->errors++;
        } else {
            if ((*env)->ExceptionCheck(env) != JNI_FALSE) j->errors++;
            svcSleepThread(0);
            if ((*env)->ExceptionCheck(env) != JNI_FALSE) j->errors++;
        }

        (*env)->PopLocalFrame(env, NULL);
    }
    (*env)->DeleteLocalRef(env, ex_cls);
}

static void test_multithread(JNIEnv* env) {
    LOG("== 3. Multi-threaded JNI (4 threads x 250 iters, futex sync + per-thread TLS)\n");
    Thread threads[4];
    MtJob jobs[4];
    u64 t0 = armTicksToNs(armGetSystemTick());
    for (int i = 0; i < 4; i++) {
        jobs[i] = (MtJob){ .id = i, .env = env, .iters = 250, .errors = 0 };
        Result rc = threadCreate(&threads[i], mt_worker, &jobs[i], NULL, 128 * 1024, 0x2C, i % 3);
        if (R_FAILED(rc)) {
            check(false, "threadCreate", "rc=0x%x", rc);
            return;
        }
        threadStart(&threads[i]);
    }
    int total_errors = 0;
    for (int i = 0; i < 4; i++) {
        threadWaitForExit(&threads[i]);
        threadClose(&threads[i]);
        total_errors += jobs[i].errors;
    }
    u64 dt_ms = (armTicksToNs(armGetSystemTick()) - t0) / 1000000ULL;
    check(total_errors == 0, "4-thread concurrent JNI + TLS exc", "errors=%d in %llu ms",
          total_errors, (unsigned long long)dt_ms);
}

// ---- 4. Real Android AArch64 guest .so calling into jni_fake ----

static void test_guest_so(JavaVM* vm) {
    LOG("== 4. Android AArch64 guest .so (JNI_OnLoad + RegisterNatives + callback)\n");

    SoModule* mod = so_load_memory("libjni_guest.so", libjni_guest_so, libjni_guest_so_size, true);
    check(mod != NULL, "so_load_memory(libjni_guest.so)", NULL);
    if (!mod) return;

    const SoInfo* info = so_info(mod);
    check(info->unresolved == 0, "libjni_guest.so unresolved == 0", "unresolved=%u", info->unresolved);

    typedef jint (*FnOnLoad)(JavaVM*, void*);
    typedef int (*FnGetCalls)(void);
    FnOnLoad on_load = (FnOnLoad)so_sym(mod, "JNI_OnLoad");
    FnGetCalls get_calls = (FnGetCalls)so_sym(mod, "guest_get_render_calls");
    check(on_load != NULL && get_calls != NULL, "resolve guest exports", "JNI_OnLoad=%p", (void*)on_load);

    if (on_load && get_calls) {
        jint ver = on_load(vm, NULL);
        check(ver == JNI_VERSION_1_6, "guest JNI_OnLoad(vm, NULL)", "ret=0x%x", ver);

        // Now drive Unity render frame from host -> jni_fake -> cb_invoke_guest_native -> guest_native_render!
        int before = get_calls();
        bool rendered = jni_fake_unity_render_frame();
        int after = get_calls();
        check(rendered && after == before + 1 && g_invoke_calls >= 1,
              "jni_fake_unity_render_frame -> guest", "rendered=%d calls=%d->%d", rendered, before, after);
    }

    so_unload(mod);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    mutexInit(&g_log_lock);
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    mkdir(DIR, 0777);
    mkdir(DIR "/files", 0777);
    mkdir(DIR "/cache", 0777);
    g_log = fopen(DIR "/log.txt", "w");

    LOG("m3_jni_fake (Priconne_X86 M3), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LOG("applet type %d, memory %llu/%llu MiB\n", appletGetAppletType(),
        (unsigned long long)(used >> 20), (unsigned long long)(total >> 20));

    // Init bionic + so_loader for guest .so test
    so_set_log(m3_log);
    static const BionicConfig bcfg = {
        .root = DIR "/root",
        .lib_dir = DIR "/libs",
        .package = "tw.sonet.princessconnect",
        .log = m3_log,
    };
    mkdir(DIR "/root", 0777);
    bionic_init(&bcfg);
    size_t nb = 0;
    const SoSymbol* bs = bionic_symbols(&nb);
    so_set_host_symbols(bs, nb);

    // Init jni_fake (no_std Rust staticlib)
    JniFakeConfig cfg = {
        .package_name = "tw.sonet.princessconnect",
        .data_dir = DIR "/files",
        .cache_dir = DIR "/cache",
        .external_files_dir = DIR "/files",
        .apk_path = DIR "/base.apk",
        .webview_socket_path = "",
        .display_width = 1280,
        .display_height = 720,
        .display_dpi = 240,
        .refresh_rate = 60.0f,
    };
    JniFakeCallbacks cbs = { 0 };
    cbs.load_library = cb_load_library;
    cbs.invoke_guest_native = cb_invoke_guest_native;
    cbs.log_message = cb_log_message;

    int32_t init_rc = jni_fake_init(&cfg, &cbs);
    check(init_rc == JNI_OK, "jni_fake_init", "rc=%d", init_rc);

    JavaVM* vm = (JavaVM*)jni_fake_get_vm();
    JNIEnv* env = (JNIEnv*)jni_fake_get_env();

    test_core_jni(vm, env);
    test_builtin_classes_and_sd(env);
    test_multithread(env);
    test_guest_so(vm);

    jni_fake_shutdown();
    check(true, "jni_fake_shutdown", NULL);

    LOG("== result: %s (%d passed, %d failed)\n", g_fail ? "FAILED" : "ALL PASS", g_pass, g_fail);
    if (g_log) fclose(g_log);
    svcSleepThread(100 * 1000 * 1000LL);
    socketExit();
    return 0;
}
