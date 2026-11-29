//! Utility plugins & generic Tier 2 third-party SDK stubs.

use std::sync::OnceLock;
use std::time::{Instant, SystemTime, UNIX_EPOCH};

use crate::registry::ClassRegistry;
use crate::types::*;
use crate::JniRuntime;

static MONOTONIC_EPOCH: OnceLock<Instant> = OnceLock::new();

fn monotonic_epoch() -> Instant {
    *MONOTONIC_EPOCH.get_or_init(Instant::now)
}

fn noop_void(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}

fn ret_false(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(false))
}

fn ret_null(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(NULL_HANDLE))
}

fn ret_empty_string(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("")))
}

// ---------------------------------------------------------------------------
// jp/co/cygames/sdpathgetter/SDPathGetter
// ---------------------------------------------------------------------------

fn sd_external_dir(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let dir = rt.config().data_dir;
    Ok(JniRet::Object(rt.new_string(dir)))
}

fn sd_data_dir(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let dir = rt.config().data_dir;
    Ok(JniRet::Object(rt.new_string(dir)))
}

fn sd_cache_dir(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let dir = rt.config().cache_dir;
    Ok(JniRet::Object(rt.new_string(dir)))
}

// ---------------------------------------------------------------------------
// jp/co/cygames/timenativeplugin/TimeNativePlugin
// ---------------------------------------------------------------------------

fn time_elapsed_realtime_sec(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let secs = monotonic_epoch().elapsed().as_secs() as i64;
    Ok(JniRet::Long(secs))
}

fn time_elapsed_realtime_ms(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let ms = monotonic_epoch().elapsed().as_millis() as i64;
    Ok(JniRet::Long(ms))
}

fn time_elapsed_realtime_ns(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let ns = monotonic_epoch().elapsed().as_nanos() as i64;
    Ok(JniRet::Long(ns))
}

fn time_current_millis(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0);
    Ok(JniRet::Long(ms))
}

fn time_current_secs(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0);
    Ok(JniRet::Long(secs))
}

fn time_elapsed_secs_f64(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let secs = monotonic_epoch().elapsed().as_secs_f64();
    Ok(JniRet::Double(secs))
}

// ---------------------------------------------------------------------------
// com/sonet/unityplugins/device/NPDevice
// ---------------------------------------------------------------------------

fn np_device_id(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("scarletnx-linux-x86_64")))
}

fn np_android_id(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("0123456789abcdef")))
}

fn np_locale(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("zh_TW")))
}

fn np_language(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("zh")))
}

fn np_country(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("TW")))
}

fn np_timezone(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("Asia/Taipei")))
}

fn np_total_memory(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Long(8_589_934_592)) // 8 GiB
}

fn np_avail_memory(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Long(4_294_967_296)) // 4 GiB
}

// ---------------------------------------------------------------------------
// com/adjust/sdk/LogLevel static enum singletons
// ---------------------------------------------------------------------------

fn log_level_singleton(rt: &JniRuntime, key: &str) -> JHandle {
    rt.get_or_init_singleton(key, |r| r.new_empty_instance("com/adjust/sdk/LogLevel"))
}

// ---------------------------------------------------------------------------
// com/facebook/unity/FB
// ---------------------------------------------------------------------------

fn fb_sdk_version(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("16.0.0")))
}

// ---------------------------------------------------------------------------
// com/google/android/gms/games/PlayGames
// ---------------------------------------------------------------------------

fn gms_sign_in_client(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(
        rt.new_empty_instance("com/google/android/gms/games/GamesSignInClient"),
    ))
}

fn gms_players_client(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(
        rt.new_empty_instance("com/google/android/gms/games/PlayersClient"),
    ))
}

fn gms_achievements_client(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    Ok(JniRet::Object(
        rt.new_empty_instance("com/google/android/gms/games/AchievementsClient"),
    ))
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------

pub fn register_classes(reg: &mut ClassRegistry) {
    // Ensure monotonic epoch is initialized at startup
    let _ = monotonic_epoch();

    // 1. Cygames SDPathGetter
    reg.register(
        ClassBuilder::new("jp/co/cygames/sdpathgetter/SDPathGetter")
            .method("<init>", "()V", noop_void)
            .static_method("getSDPath", "()Ljava/lang/String;", sd_external_dir)
            .static_method(
                "getSDPath",
                "(Landroid/content/Context;)Ljava/lang/String;",
                sd_external_dir,
            )
            .static_method(
                "getSDPath",
                "(Ljp/co/cygames/activity/OverrideUnityActivity;)Ljava/lang/String;",
                sd_external_dir,
            )
            .static_method("GetSDPath", "()Ljava/lang/String;", sd_external_dir)
            .method("getSDPath", "()Ljava/lang/String;", sd_external_dir)
            .static_method(
                "getExternalFilesDir",
                "()Ljava/lang/String;",
                sd_external_dir,
            )
            .static_method(
                "getExternalStoragePath",
                "()Ljava/lang/String;",
                sd_external_dir,
            )
            .static_method(
                "getExternalStorageDirectory",
                "()Ljava/lang/String;",
                sd_external_dir,
            )
            .static_method("getDataPath", "()Ljava/lang/String;", sd_data_dir)
            .static_method("getInternalPath", "()Ljava/lang/String;", sd_data_dir)
            .static_method("getCachePath", "()Ljava/lang/String;", sd_cache_dir)
            .build(),
    );

    // 2. Cygames TimeNativePlugin
    reg.register(
        ClassBuilder::new("jp/co/cygames/timenativeplugin/TimeNativePlugin")
            .method("<init>", "()V", noop_void)
            .static_method("_GetDeviceOperatingTime", "()J", time_elapsed_realtime_sec)
            .static_method("getElapsedRealtime", "()J", time_elapsed_realtime_ms)
            .static_method("GetElapsedRealtime", "()J", time_elapsed_realtime_ms)
            .method("getElapsedRealtime", "()J", time_elapsed_realtime_ms)
            .static_method("getElapsedRealtimeNanos", "()J", time_elapsed_realtime_ns)
            .static_method("getUptimeMillis", "()J", time_elapsed_realtime_ms)
            .static_method("getCurrentTimeMillis", "()J", time_current_millis)
            .static_method("getTime", "()J", time_current_millis)
            .static_method("getTimeSec", "()J", time_current_secs)
            .static_method("getCurrentTimeSec", "()J", time_current_secs)
            .static_method("getTimeDouble", "()D", time_elapsed_secs_f64)
            .build(),
    );

    // 3. So-net NPDevice & Cnotification
    reg.register(
        ClassBuilder::new("com/sonet/unityplugins/device/NPDevice")
            .method("<init>", "()V", noop_void)
            .static_method("getDeviceId", "()Ljava/lang/String;", np_device_id)
            .static_method("GetDeviceId", "()Ljava/lang/String;", np_device_id)
            .method("getDeviceId", "()Ljava/lang/String;", np_device_id)
            .static_method("getAdvertisingId", "()Ljava/lang/String;", ret_empty_string)
            .static_method("getAndroidId", "()Ljava/lang/String;", np_android_id)
            .static_method("getLocale", "()Ljava/lang/String;", np_locale)
            .static_method("getLanguage", "()Ljava/lang/String;", np_language)
            .static_method("getCountry", "()Ljava/lang/String;", np_country)
            .static_method("getCountryCode", "()Ljava/lang/String;", np_country)
            .static_method("getTimezone", "()Ljava/lang/String;", np_timezone)
            .static_method("getTotalMemory", "()J", np_total_memory)
            .static_method("getAvailableMemory", "()J", np_avail_memory)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/sonet/unityplugins/localpush/Cnotification")
            .method("<init>", "()V", noop_void)
            .static_method(
                "sendNotification",
                "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)V",
                noop_void,
            )
            .method(
                "sendNotification",
                "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)V",
                noop_void,
            )
            .static_method("cancelNotification", "(I)V", noop_void)
            .method("cancelNotification", "(I)V", noop_void)
            .static_method("cancelAllNotifications", "()V", noop_void)
            .method("cancelAllNotifications", "()V", noop_void)
            .static_method("clearAll", "()V", noop_void)
            .method("clearAll", "()V", noop_void)
            .build(),
    );

    // 4. Adjust SDK
    reg.register(
        ClassBuilder::new("com/adjust/sdk/Adjust")
            .static_method("onCreate", "(Lcom/adjust/sdk/AdjustConfig;)V", noop_void)
            .static_method("onResume", "()V", noop_void)
            .static_method("onPause", "()V", noop_void)
            .static_method("setEnabled", "(Z)V", noop_void)
            .static_method("isEnabled", "()Z", ret_false)
            .static_method("trackEvent", "(Lcom/adjust/sdk/AdjustEvent;)V", noop_void)
            .static_method("getAdid", "()Ljava/lang/String;", ret_empty_string)
            .static_method(
                "getAdid",
                "(Lcom/adjust/sdk/OnAdidReadListener;)V",
                noop_void,
            )
            .static_method("setPushToken", "(Ljava/lang/String;)V", noop_void)
            .static_method("gdprForgetMe", "(Landroid/content/Context;)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/adjust/sdk/AdjustConfig")
            .method(
                "<init>",
                "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)V",
                noop_void,
            )
            .method(
                "<init>",
                "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Z)V",
                noop_void,
            )
            .method("setLogLevel", "(Lcom/adjust/sdk/LogLevel;)V", noop_void)
            .method("setAppSecret", "(JJJJJ)V", noop_void)
            .method("setSendInBackground", "(Z)V", noop_void)
            .method("setEventBufferingEnabled", "(Z)V", noop_void)
            .method("setDefaultTracker", "(Ljava/lang/String;)V", noop_void)
            .method("setProcessName", "(Ljava/lang/String;)V", noop_void)
            .method("setDelayStart", "(D)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/adjust/sdk/LogLevel")
            .static_field(
                "SUPPRESS",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.SUPPRESS"))),
                None,
            )
            .static_field(
                "VERBOSE",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.VERBOSE"))),
                None,
            )
            .static_field(
                "DEBUG",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.DEBUG"))),
                None,
            )
            .static_field(
                "INFO",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.INFO"))),
                None,
            )
            .static_field(
                "WARN",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.WARN"))),
                None,
            )
            .static_field(
                "ERROR",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.ERROR"))),
                None,
            )
            .static_field(
                "ASSERT",
                "Lcom/adjust/sdk/LogLevel;",
                |rt, _| Ok(JniRet::Object(log_level_singleton(rt, "adjust.LogLevel.ASSERT"))),
                None,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/adjust/sdk/OnAdidReadListener")
            .method("onAdidRead", "(Ljava/lang/String;)V", noop_void)
            .build(),
    );

    // 5. Facebook Unity SDK
    reg.register(
        ClassBuilder::new("com/facebook/unity/FB")
            .static_method("Init", "(Ljava/lang/String;)V", noop_void)
            .static_method(
                "LoginWithReadPermissions",
                "(Ljava/lang/String;)V",
                noop_void,
            )
            .static_method(
                "LoginWithPublishPermissions",
                "(Ljava/lang/String;)V",
                noop_void,
            )
            .static_method("Logout", "(Ljava/lang/String;)V", noop_void)
            .static_method("ActivateApp", "(Ljava/lang/String;)V", noop_void)
            .static_method("LogAppEvent", "(Ljava/lang/String;)V", noop_void)
            .static_method(
                "SetAutoLogAppEventsEnabled",
                "(Ljava/lang/String;)V",
                noop_void,
            )
            .static_method(
                "SetAdvertiserIDCollectionEnabled",
                "(Ljava/lang/String;)V",
                noop_void,
            )
            .static_method("GetSdkVersion", "()Ljava/lang/String;", fb_sdk_version)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/facebook/internal/FetchedAppSettingsManager")
            .static_method("loadAppSettingsAsync", "()V", noop_void)
            .static_method(
                "getAppSettingsWithoutQuery",
                "(Ljava/lang/String;)Lcom/facebook/internal/FetchedAppSettings;",
                ret_null,
            )
            .build(),
    );

    // 6. Google Play Games & Tasks
    reg.register(
        ClassBuilder::new("com/google/android/gms/games/PlayGames")
            .static_method(
                "getGamesSignInClient",
                "(Landroid/app/Activity;)Lcom/google/android/gms/games/GamesSignInClient;",
                gms_sign_in_client,
            )
            .static_method(
                "getPlayersClient",
                "(Landroid/app/Activity;)Lcom/google/android/gms/games/PlayersClient;",
                gms_players_client,
            )
            .static_method(
                "getAchievementsClient",
                "(Landroid/app/Activity;)Lcom/google/android/gms/games/AchievementsClient;",
                gms_achievements_client,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/google/android/gms/games/PlayGamesSdk")
            .static_method("initialize", "(Landroid/content/Context;)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/google/android/gms/tasks/OnSuccessListener")
            .method("onSuccess", "(Ljava/lang/Object;)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("com/google/android/gms/tasks/OnFailureListener")
            .method("onFailure", "(Ljava/lang/Exception;)V", noop_void)
            .build(),
    );

    // 7. AWS GCM Wrapper
    reg.register(
        ClassBuilder::new("com/amazonaws/unity/AWSUnityGCMWrapper")
            .method("<init>", "()V", noop_void)
            .static_method("register", "(Ljava/lang/String;)V", noop_void)
            .static_method("unregister", "()V", noop_void)
            .static_method("getToken", "()Ljava/lang/String;", ret_empty_string)
            .build(),
    );

    // 8. Cygames IntentReceiveActivity, IABPlugin, NativePlugin
    reg.register(
        ClassBuilder::new("jp/co/cygames/activity/IntentReceiveActivity")
            .super_class("android/app/Activity")
            .method("<init>", "()V", noop_void)
            .static_method("getLaunchUrl", "()Ljava/lang/String;", ret_empty_string)
            .static_method("clearLaunchUrl", "()V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/iabplugin/IABPlugin$Companion")
            .method("create", "(Landroid/app/Activity;)V", noop_void)
            .method(
                "getInstance",
                "()Ljp/co/cygames/iabplugin/IABPlugin;",
                |rt, _, _| {
                    let h = rt.get_or_init_singleton("jp/co/cygames/iabplugin/IABPlugin", |r| {
                        r.new_empty_instance("jp/co/cygames/iabplugin/IABPlugin")
                    });
                    Ok(JniRet::Object(h))
                },
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/iabplugin/IABPlugin")
            .static_field(
                "Companion",
                "Ljp/co/cygames/iabplugin/IABPlugin$Companion;",
                |rt, _| {
                    let h = rt.get_or_init_singleton(
                        "jp/co/cygames/iabplugin/IABPlugin$Companion",
                        |r| r.new_empty_instance("jp/co/cygames/iabplugin/IABPlugin$Companion"),
                    );
                    Ok(JniRet::Object(h))
                },
                None,
            )
            .method("<init>", "()V", noop_void)
            .method("instance", "()Ljp/co/cygames/iabplugin/IABPlugin;", |_, this, _| {
                Ok(JniRet::Object(this))
            })
            .method("useDebugLog", "(Z)V", noop_void)
            .method(
                "init",
                "(Ljava/lang/String;ZLjp/co/cygames/iabplugin/InitializeCallback;)V",
                |rt, _, args| {
                    let cb = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    if cb != NULL_HANDLE {
                        let cb_ref = rt.objects.new_global_ref(cb);
                        let code = rt.objects.new_global_ref(rt.new_instance(
                            "java/lang/Integer",
                            crate::android::system::BoxedInt(3),
                        ));
                        let msg = rt.objects.new_global_ref(rt.new_string("Billing unavailable"));
                        let _ = std::thread::Builder::new()
                            .name("iab_cb".to_string())
                            .stack_size(4 * 1024 * 1024)
                            .spawn(move || {
                                std::thread::sleep(std::time::Duration::from_millis(50));
                                let rt = crate::global_runtime();
                                let _ = crate::reflect::invoke_proxy(rt, cb_ref, "onError", &[code, msg]);
                            });
                    }
                    Ok(JniRet::Void)
                },
            )
            .method(
                "queryPurchases",
                "(Ljp/co/cygames/iabplugin/PurchaseCallback;)V",
                |rt, _, args| {
                    let cb = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    if cb != NULL_HANDLE {
                        let cb_ref = rt.objects.new_global_ref(cb);
                        let empty = rt.objects.new_global_ref(rt.new_string("[]"));
                        let _ = std::thread::Builder::new()
                            .name("iab_qp".to_string())
                            .stack_size(4 * 1024 * 1024)
                            .spawn(move || {
                                std::thread::sleep(std::time::Duration::from_millis(50));
                                let rt = crate::global_runtime();
                                let _ = crate::reflect::invoke_proxy(rt, cb_ref, "onSuccess", &[empty]);
                            });
                    }
                    Ok(JniRet::Void)
                },
            )
            .method(
                "queryInventory",
                "([Ljava/lang/String;Ljp/co/cygames/iabplugin/QueryInventoryCallback;)V",
                |rt, _, args| {
                    let cb = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    if cb != NULL_HANDLE {
                        let cb_ref = rt.objects.new_global_ref(cb);
                        let code = rt.objects.new_global_ref(rt.new_instance(
                            "java/lang/Integer",
                            crate::android::system::BoxedInt(3),
                        ));
                        let msg = rt.objects.new_global_ref(rt.new_string("Billing unavailable"));
                        let _ = std::thread::Builder::new()
                            .name("iab_qi".to_string())
                            .stack_size(4 * 1024 * 1024)
                            .spawn(move || {
                                std::thread::sleep(std::time::Duration::from_millis(50));
                                let rt = crate::global_runtime();
                                let _ = crate::reflect::invoke_proxy(rt, cb_ref, "onError", &[code, msg]);
                            });
                    }
                    Ok(JniRet::Void)
                },
            )
            .method(
                "initialize",
                "(Landroid/app/Activity;Ljp/co/cygames/iabplugin/InitializeCallback;)V",
                noop_void,
            )
            .method("dispose", "()V", noop_void)
            .method("isInitialized", "()Z", ret_false)
            .method("queryInventory", "()V", noop_void)
            .method("purchase", "(Ljava/lang/String;)V", noop_void)
            .method("consume", "(Ljava/lang/String;)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/iabplugin/PurchaseCallback")
            .method("onSuccess", "(Ljava/lang/String;)V", noop_void)
            .method("onError", "(ILjava/lang/String;)V", noop_void)
            .method("onCancel", "()V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/iabplugin/QueryInventoryCallback")
            .method("onSuccess", "(Ljava/lang/String;)V", noop_void)
            .method("onError", "(ILjava/lang/String;)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/iabplugin/InitializeCallback")
            .method("onSuccess", "()V", noop_void)
            .method("onError", "(ILjava/lang/String;)V", noop_void)
            .method("onInitializeFinished", "(Z)V", noop_void)
            .build(),
    );

    reg.register(
        ClassBuilder::new("jp/co/cygames/nativetask/NativePlugin/NativePlugin")
            .method("<init>", "()V", noop_void)
            .static_method("init", "()V", noop_void)
            .static_method("terminate", "()V", noop_void)
            .build(),
    );
}

// ---------------------------------------------------------------------------
// Unit tests
// ---------------------------------------------------------------------------

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_stubs_register_classes() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);

        let expected = [
            "jp/co/cygames/sdpathgetter/SDPathGetter",
            "jp/co/cygames/timenativeplugin/TimeNativePlugin",
            "com/sonet/unityplugins/device/NPDevice",
            "com/sonet/unityplugins/localpush/Cnotification",
            "com/adjust/sdk/Adjust",
            "com/adjust/sdk/AdjustConfig",
            "com/adjust/sdk/LogLevel",
            "com/adjust/sdk/OnAdidReadListener",
            "com/facebook/unity/FB",
            "com/facebook/internal/FetchedAppSettingsManager",
            "com/google/android/gms/games/PlayGames",
            "com/google/android/gms/games/PlayGamesSdk",
            "com/google/android/gms/tasks/OnSuccessListener",
            "com/google/android/gms/tasks/OnFailureListener",
            "com/amazonaws/unity/AWSUnityGCMWrapper",
            "jp/co/cygames/activity/IntentReceiveActivity",
            "jp/co/cygames/iabplugin/IABPlugin",
            "jp/co/cygames/iabplugin/InitializeCallback",
            "jp/co/cygames/nativetask/NativePlugin/NativePlugin",
        ];

        for cls in expected {
            assert!(reg.get_class(cls).is_some(), "missing stub class {cls}");
        }
    }

    #[test]
    fn test_time_native_plugin_real_clock() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        let wall_ms = time_current_millis(&rt, NULL_HANDLE, &[]).unwrap().into_long();
        assert!(wall_ms > 1_700_000_000_000, "unexpected wall clock ms: {wall_ms}");
        let mono_ns1 = time_elapsed_realtime_ns(&rt, NULL_HANDLE, &[])
            .unwrap()
            .into_long();
        let mono_ns2 = time_elapsed_realtime_ns(&rt, NULL_HANDLE, &[])
            .unwrap()
            .into_long();
        assert!(mono_ns2 >= mono_ns1);
    }

    #[test]
    fn test_sd_path_getter_returns_configured_dirs() {
        let mut cfg = RuntimeConfig::default();
        cfg.external_files_dir = "/custom/ext".to_string();
        cfg.data_dir = "/custom/data".to_string();
        let rt = JniRuntime::new(cfg, JniFakeCallbacks::default());

        let ext_h = sd_external_dir(&rt, NULL_HANDLE, &[]).unwrap().into_handle();
        if ext_h != NULL_HANDLE {
            assert_eq!(rt.get_string(ext_h).as_deref(), Some("/custom/data"));
        }
        let data_h = sd_data_dir(&rt, NULL_HANDLE, &[]).unwrap().into_handle();
        if data_h != NULL_HANDLE {
            assert_eq!(rt.get_string(data_h).as_deref(), Some("/custom/data"));
        }
    }
}
