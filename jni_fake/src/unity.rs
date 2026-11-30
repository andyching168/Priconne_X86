//! Unity 6 Classes, RegisterNatives bindings & Host-callable Lifecycle Driver.

use alloc::boxed::Box;
use alloc::collections::VecDeque;
use alloc::ffi::CString;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::ffi::{c_char, c_int, c_void};
use core::sync::atomic::{AtomicBool, Ordering};

use crate::pal;
use crate::registry::ClassRegistry;
use crate::sync::{Mutex, OnceLock};
use crate::types::*;
use crate::JniRuntime;

// ---------------------------------------------------------------------------
// State structs for host-constructed Android objects
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Copy)]
pub struct SurfaceState {
    pub native_window: usize,
}

#[derive(Debug, Clone, Copy)]
pub struct TouchEventState {
    pub action: i32,
    pub pointer_id: i32,
    pub x: f32,
    pub y: f32,
    pub event_time_ms: i64,
}

#[derive(Debug, Clone, Copy)]
pub struct KeyEventState {
    pub action: i32,
    pub key_code: i32,
    pub meta_state: i32,
}

// ---------------------------------------------------------------------------
// Main Thread Job Queue
// ---------------------------------------------------------------------------

static MAIN_THREAD_JOBS: OnceLock<Mutex<VecDeque<JHandle>>> = OnceLock::new();
static FRAME_CALLBACKS: OnceLock<Mutex<VecDeque<JHandle>>> = OnceLock::new();
static HANDLER_MESSAGES: OnceLock<Mutex<VecDeque<(JHandle, JHandle)>>> = OnceLock::new();
static MAIN_THREAD_PROXY_CBS: OnceLock<Mutex<VecDeque<(JHandle, String, Vec<JHandle>)>>> =
    OnceLock::new();
static LOOPER_STARTED: AtomicBool = AtomicBool::new(false);

fn ensure_looper_thread() {
    if LOOPER_STARTED
        .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
        .is_ok()
    {
        let _ = pal::spawn_thread(
            "jni_fake_looper",
            8 * 1024 * 1024,
            Box::new(|| loop {
                let rt = crate::global_runtime();
                pump_main_loop(rt);
                pal::sleep_ms(8);
            }),
        );
    }
}

fn job_queue() -> &'static Mutex<VecDeque<JHandle>> {
    MAIN_THREAD_JOBS.get_or_init(|| Mutex::new(VecDeque::new()))
}

fn frame_cb_queue() -> &'static Mutex<VecDeque<JHandle>> {
    FRAME_CALLBACKS.get_or_init(|| Mutex::new(VecDeque::new()))
}

fn handler_msg_queue() -> &'static Mutex<VecDeque<(JHandle, JHandle)>> {
    HANDLER_MESSAGES.get_or_init(|| Mutex::new(VecDeque::new()))
}

/// Queue a `java/lang/Runnable` (or proxy) handle to be executed on the next
/// `UnityPlayerForActivityOrService.executeMainThreadJobs()` tick.
pub fn post_main_thread_job(job: JHandle) {
    if job == NULL_HANDLE {
        return;
    }
    if let Ok(mut q) = job_queue().lock() {
        q.push_back(job);
    }
}

/// Promote a `Runnable` to a global ref and queue it for the main loop.
pub fn enqueue_runnable(rt: &JniRuntime, runnable: JHandle) {
    if runnable == NULL_HANDLE {
        return;
    }
    let gref = rt.objects.new_global_ref(runnable);
    post_main_thread_job(gref);
}

/// Queue a `Choreographer$FrameCallback` for the next frame tick.
pub fn post_frame_callback(rt: &JniRuntime, cb: JHandle) {
    if cb == NULL_HANDLE {
        return;
    }
    let gref = rt.objects.new_global_ref(cb);
    if let Ok(mut q) = frame_cb_queue().lock() {
        q.push_back(gref);
    }
}

/// Remove a pending `Choreographer$FrameCallback`.
pub fn remove_frame_callback(cb: JHandle) {
    if cb == NULL_HANDLE {
        return;
    }
    if let Ok(mut q) = frame_cb_queue().lock() {
        q.retain(|&h| h != cb);
    }
}

/// Queue a `(Handler$Callback, Message)` pair for the main loop.
pub fn post_handler_message(rt: &JniRuntime, callback: JHandle, msg: JHandle) {
    if callback == NULL_HANDLE || msg == NULL_HANDLE {
        return;
    }
    let cb_ref = rt.objects.new_global_ref(callback);
    let msg_ref = rt.objects.new_global_ref(msg);
    if let Ok(mut q) = handler_msg_queue().lock() {
        q.push_back((cb_ref, msg_ref));
    }
}

fn monotonic_nanos() -> i64 {
    #[repr(C)]
    struct Timespec {
        tv_sec: i64,
        tv_nsec: i64,
    }
    extern "C" {
        fn clock_gettime(clk_id: i32, tp: *mut Timespec) -> i32;
    }
    let mut ts = Timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    const CLOCK_MONOTONIC: i32 = 1;
    unsafe {
        clock_gettime(CLOCK_MONOTONIC, &mut ts);
    }
    ts.tv_sec.saturating_mul(1_000_000_000).saturating_add(ts.tv_nsec)
}

/// Pump queued Runnables, Handler messages, and Choreographer frame callbacks.
pub fn pump_main_loop(rt: &JniRuntime) {
    // 1. Runnables (runOnUiThread / Handler.post)
    let jobs: Vec<JHandle> = job_queue()
        .lock()
        .map(|mut q| q.drain(..).collect())
        .unwrap_or_default();
    for job in jobs {
        let _ = crate::reflect::invoke_proxy(rt, job, "run", &[]);
    }

    // 2. Handler$Callback messages
    let msgs: Vec<(JHandle, JHandle)> = handler_msg_queue()
        .lock()
        .map(|mut q| q.drain(..).collect())
        .unwrap_or_default();
    for (cb, msg) in msgs {
        let _ = crate::reflect::invoke_proxy(rt, cb, "handleMessage", &[msg]);
    }

    // 3. Choreographer$FrameCallback.doFrame(frameTimeNanos)
    let cbs: Vec<JHandle> = frame_cb_queue()
        .lock()
        .map(|mut q| q.drain(..).collect())
        .unwrap_or_default();
    if !cbs.is_empty() {
        let nanos = monotonic_nanos();
        for cb in cbs {
            let boxed = rt.new_instance("java/lang/Long", crate::android::system::BoxedLong(nanos));
            let _ = crate::reflect::invoke_proxy(rt, cb, "doFrame", &[boxed]);
        }
    }
}

// ---------------------------------------------------------------------------
// Class Registration
// ---------------------------------------------------------------------------

pub fn register_classes(reg: &mut ClassRegistry) {
    // com/unity3d/player/NativeLoader
    reg.register(
        ClassBuilder::new("com/unity3d/player/NativeLoader")
            .static_method("load", "(Ljava/lang/String;)Z", native_loader_load)
            .static_method("unload", "()Z", native_loader_unload)
            .build(),
    );

    // com/unity3d/player/UnityPlayer
    reg.register(
        ClassBuilder::new("com/unity3d/player/UnityPlayer")
            .static_field(
                "currentActivity",
                "Landroid/app/Activity;",
                unity_get_current_activity,
                Some(unity_set_current_activity),
            )
            .method("initJni", "(Landroid/content/Context;I)V", up_init_jni)
            .static_method(
                "nativeApplicationUnload",
                "()V",
                up_native_application_unload,
            )
            .method(
                "nativeInjectEvent",
                "(Landroid/view/InputEvent;)Z",
                up_native_inject_event,
            )
            .static_method(
                "nativeUnitySendMessage",
                "(Ljava/lang/String;Ljava/lang/String;[B)V",
                up_native_unity_send_message,
            )
            .method("nativeIsAutorotationOn", "()Z", ret_false)
            .method("nativeMuteMasterAudio", "(Z)V", ret_void)
            .method("nativeSetLaunchURL", "(Ljava/lang/String;)V", ret_void)
            .method("permissionResponseToNative", "(JZ)V", ret_void)
            .method("nativeHidePreservedContent", "()V", ret_void)
            .build(),
    );

    // com/unity3d/player/UnityPlayerForActivityOrService
    reg.register(
        ClassBuilder::new("com/unity3d/player/UnityPlayerForActivityOrService")
            .super_class("com/unity3d/player/UnityPlayer")
            .method("executeMainThreadJobs", "()V", up_execute_main_thread_jobs)
            .method("initializeGoogleAr", "()Z", ret_false)
            .method("shouldSetGameState", "()Z", ret_false)
            .method("loadLibrary", "(Ljava/lang/String;)Z", up_load_library)
            .method("getLaunchURL", "()Ljava/lang/String;", up_get_launch_url)
            .method("startActivityIndicator", "(I)V", ret_void)
            .method("stopActivityIndicator", "()V", ret_void)
            .method("hideSoftInput", "()V", up_hide_soft_input)
            .method(
                "showSoftInput",
                "(Ljava/lang/String;IZZZZLjava/lang/String;IZZ)V",
                up_show_soft_input,
            )
            .method("setHideInputField", "(Z)V", ret_void)
            .method("setSoftInputStr", "(Ljava/lang/String;)V", ret_void)
            .method("isUaaLUseCase", "()Z", ret_false)
            .method("hidePreservedContent", "()V", ret_void)
            .method("getNetworkConnectivity", "()I", up_get_network_connectivity)
            .method(
                "getNetworkProxySettings",
                "(Ljava/lang/String;)Ljava/lang/String;",
                ret_null,
            )
            .build(),
    );

    // com/unity3d/player/UnityPlayerForGameActivity
    reg.register(
        ClassBuilder::new("com/unity3d/player/UnityPlayerForGameActivity")
            .super_class("com/unity3d/player/UnityPlayer")
            .build(),
    );

    // com/unity3d/player/PlayAssetDeliveryUnityWrapper
    reg.register(
        ClassBuilder::new("com/unity3d/player/PlayAssetDeliveryUnityWrapper")
            .static_method(
                "init",
                "(Lcom/unity3d/player/UnityPlayer;Landroid/content/Context;)Lcom/unity3d/player/PlayAssetDeliveryUnityWrapper;",
                pad_init,
            )
            .method("playCoreApiMissing", "()Z", ret_true)
            .build(),
    );

    // com/unity3d/player/UnityAccessibilityDelegate
    reg.register(
        ClassBuilder::new("com/unity3d/player/UnityAccessibilityDelegate")
            .static_method(
                "init",
                "(Lcom/unity3d/player/UnityPlayer;)Lcom/unity3d/player/UnityAccessibilityDelegate;",
                ret_null,
            )
            .method("cleanup", "()V", ret_void)
            .build(),
    );

    // Auxiliary / no-op Unity 6 classes registered via RegisterNatives
    for name in [
        "com/unity3d/player/GoogleARCoreApi",
        "com/unity3d/player/Camera2Wrapper",
        "com/unity3d/player/HFPStatus",
        "com/unity3d/player/AudioVolumeHandler",
        "com/unity3d/player/UnityCoreAssetPacksStatusCallbacks",
        "com/unity3d/player/OrientationLockListener",
        "com/unity3d/player/SoftInputProvider",
    ] {
        reg.register(ClassBuilder::new(name).build());
    }
}

// ---------------------------------------------------------------------------
// Unity Class Method & Field Implementations
// ---------------------------------------------------------------------------

fn ret_void(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}

fn ret_false(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(false))
}

fn ret_true(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(true))
}

fn ret_null(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(NULL_HANDLE))
}

fn native_loader_load(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let dir_h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let jvals = [jvalue {
        l: handle_to_jobject(dir_h),
    }];
    if let Some(ret) = call_guest_native(
        rt,
        "com/unity3d/player/NativeLoader",
        "load",
        "(Ljava/lang/String;)Z",
        this,
        &jvals,
    ) {
        return Ok(JniRet::Bool(unsafe { ret.z != 0 }));
    }
    Ok(JniRet::Bool(true))
}

fn native_loader_unload(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    if let Some(ret) = call_guest_native(
        rt,
        "com/unity3d/player/NativeLoader",
        "unload",
        "()Z",
        this,
        &[],
    ) {
        return Ok(JniRet::Bool(unsafe { ret.z != 0 }));
    }
    Ok(JniRet::Bool(true))
}

fn unity_get_current_activity(rt: &JniRuntime, _this: JHandle) -> JniResult<JniRet> {
    let h = rt.get_or_init_singleton("current_activity", |rt| {
        rt.new_empty_instance("jp/co/cygames/activity/OverrideUnityActivity")
    });
    Ok(JniRet::Object(h))
}

fn unity_set_current_activity(rt: &JniRuntime, _this: JHandle, val: JniArg) -> JniResult<()> {
    let h = val.as_handle();
    let global_h = if h == NULL_HANDLE {
        NULL_HANDLE
    } else {
        rt.objects.new_global_ref(h)
    };
    let mut map = rt.singletons.write().unwrap();
    map.insert("current_activity".to_string(), global_h);
    Ok(())
}

fn up_init_jni(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let ctx = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let flags = args.get(1).map(|a| a.as_int()).unwrap_or(0);
    let jvals = [
        jvalue {
            l: handle_to_jobject(ctx),
        },
        jvalue { i: flags },
    ];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "initJni",
        "(Landroid/content/Context;I)V",
        this,
        &jvals,
    );
    Ok(JniRet::Void)
}

fn up_native_application_unload(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeApplicationUnload",
        "()V",
        this,
        &[],
    );
    Ok(JniRet::Void)
}

fn up_native_inject_event(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let ev = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let jvals = [jvalue {
        l: handle_to_jobject(ev),
    }];
    let handled = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeInjectEvent",
        "(Landroid/view/InputEvent;)Z",
        this,
        &jvals,
    )
    .map(|v| unsafe { v.z != 0 })
    .unwrap_or(false);
    Ok(JniRet::Bool(handled))
}

fn up_native_unity_send_message(
    rt: &JniRuntime,
    this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let go = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let m = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let msg = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let jvals = [
        jvalue {
            l: handle_to_jobject(go),
        },
        jvalue {
            l: handle_to_jobject(m),
        },
        jvalue {
            l: handle_to_jobject(msg),
        },
    ];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeUnitySendMessage",
        "(Ljava/lang/String;Ljava/lang/String;[B)V",
        this,
        &jvals,
    );
    Ok(JniRet::Void)
}

fn up_execute_main_thread_jobs(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let jobs: Vec<JHandle> = {
        let mut q = job_queue().lock().unwrap();
        q.drain(..).collect()
    };

    for job in jobs {
        let is_proxy = rt
            .objects
            .with_object(job, |obj| matches!(obj, JObjectData::Proxy { .. }))
            .unwrap_or(false);
        if is_proxy {
            let _ = crate::reflect::invoke_proxy(rt, job, "run", &[]);
            continue;
        }
        if let Some(cls_name) = rt.objects.class_name_of(job) {
            let method = {
                let reg = rt.registry.read().unwrap();
                reg.find_method(&cls_name, "run", "()V", false)
            };
            if let Some(m) = method {
                let _ = (m.handler)(rt, job, &[]);
            }
        }
    }

    Ok(JniRet::Void)
}

fn up_load_library(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let name_h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let lib_name = rt.get_string(name_h).unwrap_or_default();
    if let Some(cb) = rt.callbacks().load_library {
        if let Ok(c_name) = CString::new(lib_name) {
            return Ok(JniRet::Bool(cb(c_name.as_ptr())));
        }
        return Ok(JniRet::Bool(false));
    }
    Ok(JniRet::Bool(true))
}

fn up_get_launch_url(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("")))
}

fn up_hide_soft_input(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    if let Some(cb) = rt.callbacks().soft_input_hide {
        cb();
    }
    Ok(JniRet::Void)
}

fn up_show_soft_input(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    if let Some(cb) = rt.callbacks().soft_input_show {
        let initial_text_h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
        let initial_text = rt.get_string(initial_text_h).unwrap_or_default();
        let input_type = args.get(1).map(|a| a.as_int()).unwrap_or(0);
        // Unity signature:
        // showSoftInput(String initialText, int type, boolean correction, boolean multiline,
        //               boolean secure, boolean alert, String textPlaceholder,
        //               int characterLimit, boolean hideInputField, boolean ...)
        let multiline = args.get(3).map(|a| a.as_bool()).unwrap_or(false);
        let c_text = CString::new(initial_text).unwrap_or_else(|_| CString::new("").unwrap());
        cb(c_text.as_ptr() as *const c_char, input_type, multiline);
    }
    Ok(JniRet::Void)
}

fn up_get_network_connectivity(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    // 0 = NotReachable, 1 = ReachableViaCarrierDataNetwork / Wi-Fi (Unity reports 1 or 2)
    Ok(JniRet::Int(1))
}

fn pad_init(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let h = rt.get_or_init_singleton("play_asset_delivery", |rt| {
        rt.new_empty_instance("com/unity3d/player/PlayAssetDeliveryUnityWrapper")
    });
    Ok(JniRet::Object(h))
}

// ---------------------------------------------------------------------------
// Host-Callable Lifecycle Driver
// ---------------------------------------------------------------------------

pub fn get_unity_player(rt: &JniRuntime) -> JHandle {
    rt.get_or_init_singleton("unity_player", |rt| {
        rt.new_empty_instance("com/unity3d/player/UnityPlayerForActivityOrService")
    })
}

fn call_guest_native(
    rt: &JniRuntime,
    class_name: &str,
    method_name: &str,
    sig: &str,
    this_or_class: JHandle,
    args: &[jvalue],
) -> Option<jvalue> {
    let fn_ptr = rt.lookup_native(class_name, method_name, sig)?;
    let invoke = rt.callbacks().invoke_guest_native?;
    let sig_c = CString::new(sig).ok()?;
    let env = crate::vm::get_jni_env_ptr();
    let mut ret = jvalue::default();
    let rc = invoke(
        fn_ptr as *mut c_void,
        env,
        handle_to_jobject(this_or_class),
        sig_c.as_ptr(),
        args.as_ptr(),
        args.len() as c_int,
        &mut ret,
    );
    if rc == JNI_OK {
        Some(ret)
    } else {
        None
    }
}

pub fn on_surface(rt: &JniRuntime, native_window_ptr: *mut c_void) {
    ensure_looper_thread();
    let surface = crate::android::display::new_surface(rt, native_window_ptr);
    let player = get_unity_player(rt);

    let recreate_args = [
        jvalue { i: 0 },
        jvalue {
            l: handle_to_jobject(surface),
        },
    ];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeRecreateGfxState",
        "(ILandroid/view/Surface;)V",
        player,
        &recreate_args,
    );

    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeSendSurfaceChangedEvent",
        "()V",
        player,
        &[],
    );

    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeResume",
        "()V",
        player,
        &[],
    );

    let focus_args = [jvalue { z: JNI_TRUE }];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeFocusChanged",
        "(Z)V",
        player,
        &focus_args,
    );
}

/// Queue a proxy callback to run on the Unity main thread on the next `render_frame` tick.
pub fn post_main_thread_proxy_cb(
    rt: &JniRuntime,
    proxy: JHandle,
    method: &str,
    args: Vec<JHandle>,
) {
    if proxy == NULL_HANDLE {
        return;
    }
    let pref = rt.objects.new_global_ref(proxy);
    let arefs: Vec<JHandle> = args
        .into_iter()
        .map(|h| {
            if h != NULL_HANDLE {
                rt.objects.new_global_ref(h)
            } else {
                NULL_HANDLE
            }
        })
        .collect();
    let q = MAIN_THREAD_PROXY_CBS.get_or_init(|| Mutex::new(VecDeque::new()));
    if let Ok(mut guard) = q.lock() {
        guard.push_back((pref, method.to_string(), arefs));
    }
}

static MAIN_THREAD_MESSAGES: OnceLock<Mutex<VecDeque<(String, String, String)>>> = OnceLock::new();

/// Queue a `UnityPlayer.UnitySendMessage(go, method, msg)` for the next main-thread tick.
pub fn post_main_thread_send_message(go: &str, method: &str, msg: &str) {
    let q = MAIN_THREAD_MESSAGES.get_or_init(|| Mutex::new(VecDeque::new()));
    if let Ok(mut g) = q.lock() {
        g.push_back((go.to_string(), method.to_string(), msg.to_string()));
    }
}

pub fn render_frame(rt: &JniRuntime) -> bool {
    if let Some(q) = MAIN_THREAD_MESSAGES.get() {
        let items: Vec<_> = q.lock().map(|mut g| g.drain(..).collect()).unwrap_or_default();
        for (go, m, msg) in items {
            jf_debug!("[jni_fake/unity] UnitySendMessage({go}, {m}, {msg})");
            send_message(rt, &go, &m, &msg);
        }
    }
    if let Some(q) = MAIN_THREAD_PROXY_CBS.get() {
        let items: Vec<_> = q.lock().map(|mut g| g.drain(..).collect()).unwrap_or_default();
        for (proxy, method, args) in items {
            let _ = crate::reflect::invoke_proxy(rt, proxy, &method, &args);
        }
    }
    let player = get_unity_player(rt);
    call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeRender",
        "()Z",
        player,
        &[],
    )
    .map(|v| unsafe { v.z != 0 })
    .unwrap_or(false)
}

pub fn inject_touch(
    rt: &JniRuntime,
    action: i32,
    pointer_id: i32,
    x: f32,
    y: f32,
    event_time_ms: i64,
) -> bool {
    let event = rt.new_instance(
        "android/view/MotionEvent",
        crate::android::input::MotionEventState {
            action,
            pointer_id,
            x,
            y,
            event_time: event_time_ms,
            source: 4098,
            pressure: 1.0,
            tool_type: 1,
        },
    );
    let player = get_unity_player(rt);
    let args = [jvalue {
        l: handle_to_jobject(event),
    }];
    call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeInjectEvent",
        "(Landroid/view/InputEvent;)Z",
        player,
        &args,
    )
    .map(|v| unsafe { v.z != 0 })
    .unwrap_or(false)
}

pub fn inject_key(rt: &JniRuntime, action: i32, key_code: i32, meta_state: i32) -> bool {
    let event = rt.new_instance(
        "android/view/KeyEvent",
        crate::android::input::KeyEventState {
            action,
            key_code,
            meta_state,
            device_id: 0,
        },
    );
    let player = get_unity_player(rt);
    let args = [jvalue {
        l: handle_to_jobject(event),
    }];
    call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeInjectEvent",
        "(Landroid/view/InputEvent;)Z",
        player,
        &args,
    )
    .map(|v| unsafe { v.z != 0 })
    .unwrap_or(false)
}

pub fn set_input_text(rt: &JniRuntime, text: &str, closed: bool) {
    let player = get_unity_player(rt);
    let jstr = rt.new_string(text);
    let args = [jvalue {
        l: handle_to_jobject(jstr),
    }];
    let set_res = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeSetInputString",
        "(Ljava/lang/String;)V",
        player,
        &args,
    )
    .or_else(|| {
        call_guest_native(
            rt,
            "com/unity3d/player/UnityPlayer",
            "nativeSetInputString",
            "(Ljava/lang/String;)V",
            player,
            &args,
        )
    });
    let _ = set_res;
    let char_len = text.encode_utf16().count() as i32;
    let sel_args = [jvalue { i: char_len }, jvalue { i: 0 }];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeSetInputSelection",
        "(II)V",
        player,
        &sel_args,
    )
    .or_else(|| {
        call_guest_native(
            rt,
            "com/unity3d/player/UnityPlayer",
            "nativeSetInputSelection",
            "(II)V",
            player,
            &sel_args,
        )
    });
    if closed {
        let _ = call_guest_native(
            rt,
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeSoftInputClosed",
            "()V",
            player,
            &[],
        )
        .or_else(|| {
            call_guest_native(
                rt,
                "com/unity3d/player/UnityPlayer",
                "nativeSoftInputClosed",
                "()V",
                player,
                &[],
            )
        });
    }
}

pub fn send_message(rt: &JniRuntime, game_object: &str, method: &str, message: &str) {
    let cls = rt.find_class_handle("com/unity3d/player/UnityPlayer");
    let go_str = rt.new_string(game_object);
    let method_str = rt.new_string(method);
    let msg_bytes: Vec<i8> = message.as_bytes().iter().map(|&b| b as i8).collect();
    let bytes_arr = rt.new_byte_array(msg_bytes);

    let args = [
        jvalue {
            l: handle_to_jobject(go_str),
        },
        jvalue {
            l: handle_to_jobject(method_str),
        },
        jvalue {
            l: handle_to_jobject(bytes_arr),
        },
    ];
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeUnitySendMessage",
        "(Ljava/lang/String;Ljava/lang/String;[B)V",
        cls,
        &args,
    );
}

pub fn shutdown(rt: &JniRuntime) {
    let player = get_unity_player(rt);
    let cls = rt.find_class_handle("com/unity3d/player/UnityPlayer");

    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativePause",
        "()Z",
        player,
        &[],
    );
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayerForActivityOrService",
        "nativeDone",
        "()Z",
        player,
        &[],
    );
    let _ = call_guest_native(
        rt,
        "com/unity3d/player/UnityPlayer",
        "nativeApplicationUnload",
        "()V",
        cls,
        &[],
    );
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CStr;

    static CALL_LOG: OnceLock<Mutex<Vec<(usize, String, i32)>>> = OnceLock::new();

    fn log() -> &'static Mutex<Vec<(usize, String, i32)>> {
        CALL_LOG.get_or_init(|| Mutex::new(Vec::new()))
    }

    extern "C" fn mock_invoke_guest_native(
        fn_ptr: *mut c_void,
        _env: *mut c_void,
        _this_or_class: *mut c_void,
        signature: *const c_char,
        _args: *const jvalue,
        argc: c_int,
        ret_out: *mut jvalue,
    ) -> i32 {
        let sig = unsafe { CStr::from_ptr(signature).to_string_lossy().into_owned() };
        log().lock().unwrap().push((fn_ptr as usize, sig, argc));
        if !ret_out.is_null() {
            unsafe {
                (*ret_out).z = JNI_TRUE;
            }
        }
        JNI_OK
    }

    #[test]
    fn test_unity_classes_registered() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);

        assert!(reg.get_class("com/unity3d/player/NativeLoader").is_some());
        assert!(reg
            .find_field(
                "com/unity3d/player/UnityPlayer",
                "currentActivity",
                "Landroid/app/Activity;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/UnityPlayerForActivityOrService",
                "executeMainThreadJobs",
                "()V",
                false
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/UnityPlayerForActivityOrService",
                "showSoftInput",
                "(Ljava/lang/String;IZZZZLjava/lang/String;IZZ)V",
                false
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/UnityPlayerForActivityOrService",
                "getNetworkConnectivity",
                "()I",
                false
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/PlayAssetDeliveryUnityWrapper",
                "playCoreApiMissing",
                "()Z",
                false
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/UnityAccessibilityDelegate",
                "cleanup",
                "()V",
                false
            )
            .is_some());
    }

    #[test]
    fn test_unity_lifecycle_driver_dispatch() {
        log().lock().unwrap().clear();

        let cbs = JniFakeCallbacks {
            invoke_guest_native: Some(mock_invoke_guest_native),
            ..Default::default()
        };
        let rt = JniRuntime::new(RuntimeConfig::default(), cbs);

        const FN_RECREATE: usize = 0x1001;
        const FN_SURFACE_CHANGED: usize = 0x1002;
        const FN_RESUME: usize = 0x1003;
        const FN_FOCUS: usize = 0x1004;
        const FN_RENDER: usize = 0x1005;
        const FN_SEND_MSG: usize = 0x1006;
        const FN_PAUSE: usize = 0x1007;
        const FN_DONE: usize = 0x1008;
        const FN_UNLOAD: usize = 0x1009;

        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeRecreateGfxState",
            "(ILandroid/view/Surface;)V",
            FN_RECREATE,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeSendSurfaceChangedEvent",
            "()V",
            FN_SURFACE_CHANGED,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeResume",
            "()V",
            FN_RESUME,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeFocusChanged",
            "(Z)V",
            FN_FOCUS,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeRender",
            "()Z",
            FN_RENDER,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayer",
            "nativeUnitySendMessage",
            "(Ljava/lang/String;Ljava/lang/String;[B)V",
            FN_SEND_MSG,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativePause",
            "()Z",
            FN_PAUSE,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayerForActivityOrService",
            "nativeDone",
            "()Z",
            FN_DONE,
        );
        rt.register_native(
            "com/unity3d/player/UnityPlayer",
            "nativeApplicationUnload",
            "()V",
            FN_UNLOAD,
        );

        on_surface(&rt, 0xdead_beefusize as *mut c_void);
        assert!(render_frame(&rt));
        send_message(&rt, "WebViewObject", "CallFromJS", "hello");
        shutdown(&rt);

        let entries = log().lock().unwrap().clone();
        let called_ptrs: Vec<usize> = entries.iter().map(|(p, _, _)| *p).collect();
        assert_eq!(
            called_ptrs,
            vec![
                FN_RECREATE,
                FN_SURFACE_CHANGED,
                FN_RESUME,
                FN_FOCUS,
                FN_RENDER,
                FN_SEND_MSG,
                FN_PAUSE,
                FN_DONE,
                FN_UNLOAD,
            ]
        );
        assert_eq!(entries[0].2, 2); // nativeRecreateGfxState argc
        assert_eq!(entries[5].2, 3); // nativeUnitySendMessage argc
    }
}
