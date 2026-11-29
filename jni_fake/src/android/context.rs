//! Core Android Context, Activity, AssetManager, Resources, PackageManager, and File classes.

use std::path::Path;
use std::sync::atomic::{AtomicI32, Ordering};

use crate::android::prefs;
use crate::registry::ClassRegistry;
use crate::types::*;
use crate::JniRuntime;

/// Backing state for `java/io/File`.
#[derive(Debug, Clone)]
pub struct FileState {
    pub path: String,
}

/// Backing state for `java/io/InputStream`.
#[derive(Debug, Clone)]
pub struct InputStreamState {
    pub data: Vec<u8>,
    pub pos: usize,
}

/// Backing state for `android/app/Activity`.
#[derive(Debug, Clone)]
pub struct ActivityState {
    pub requested_orientation: i32,
}

impl Default for ActivityState {
    fn default() -> Self {
        Self {
            requested_orientation: SCREEN_ORIENTATION_UNSPECIFIED,
        }
    }
}

pub const MODE_PRIVATE: i32 = 0;
pub const PERMISSION_GRANTED: i32 = 0;
pub const SCREEN_ORIENTATION_UNSPECIFIED: i32 = -1;
pub const SCREEN_ORIENTATION_LANDSCAPE: i32 = 0;
pub const SCREEN_ORIENTATION_PORTRAIT: i32 = 1;
pub const SCREEN_ORIENTATION_REVERSE_LANDSCAPE: i32 = 8;
pub const SCREEN_ORIENTATION_REVERSE_PORTRAIT: i32 = 9;

static FALLBACK_ORIENTATION: AtomicI32 = AtomicI32::new(SCREEN_ORIENTATION_UNSPECIFIED);

/// Create a new `java/io/File` instance wrapping `path`.
pub fn new_file(rt: &JniRuntime, path: impl Into<String>) -> JHandle {
    rt.new_instance("java/io/File", FileState { path: path.into() })
}

/// Resolve built-in Android framework resource IDs.
pub fn resolve_resource_id(name: &str, def_type: &str, def_package: &str) -> i32 {
    if name == "android:string/ok" || (def_package == "android" && def_type == "string" && name == "ok")
    {
        return 0x0104_000a;
    }
    if name == "android:string/cancel"
        || (def_package == "android" && def_type == "string" && name == "cancel")
    {
        return 0x0104_0000;
    }
    if name == "android:string/yes"
        || (def_package == "android" && def_type == "string" && name == "yes")
    {
        return 0x0104_0013;
    }
    if name == "android:string/no"
        || (def_package == "android" && def_type == "string" && name == "no")
    {
        return 0x0104_0009;
    }
    if name == "android:id/content"
        || (def_package == "android" && def_type == "id" && name == "content")
    {
        return 0x0102_0002;
    }
    0
}

fn read_asset_bytes(rt: &JniRuntime, asset_path: &str) -> Vec<u8> {
    let cfg = rt.config();
    let candidates = [
        Path::new(&cfg.data_dir).join("assets").join(asset_path),
        Path::new(&cfg.apk_path)
            .parent()
            .unwrap_or_else(|| Path::new("."))
            .join("assets")
            .join(asset_path),
        Path::new(asset_path).to_path_buf(),
    ];
    for p in &candidates {
        if let Ok(bytes) = std::fs::read(p) {
            return bytes;
        }
    }
    Vec::new()
}

fn get_assets_impl(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult {
    let h = rt.get_or_init_singleton("android/content/res/AssetManager", |r| {
        r.new_empty_instance("android/content/res/AssetManager")
    });
    Ok(JniRet::Object(h))
}

fn get_resources_impl(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult {
    let h = rt.get_or_init_singleton("android/content/res/Resources", |r| {
        r.new_empty_instance("android/content/res/Resources")
    });
    Ok(JniRet::Object(h))
}

pub fn register_classes(reg: &mut ClassRegistry) {
    // 1. android/content/Context
    reg.register(
        ClassBuilder::new("android/content/Context")
            .static_field("MODE_PRIVATE", "I", |_, _| Ok(JniRet::Int(MODE_PRIVATE)), None)
            .static_field(
                "DISPLAY_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("display"))),
                None,
            )
            .static_field(
                "WINDOW_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("window"))),
                None,
            )
            .static_field(
                "AUDIO_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("audio"))),
                None,
            )
            .static_field(
                "POWER_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("power"))),
                None,
            )
            .static_field(
                "MEDIA_ROUTER_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("media_router"))),
                None,
            )
            .static_field(
                "INPUT_SERVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("input"))),
                None,
            )
            .method(
                "getContentResolver",
                "()Landroid/content/ContentResolver;",
                |rt, _, _| {
                    let h = rt.get_or_init_singleton("android/content/ContentResolver", |r| {
                        r.new_empty_instance("android/content/ContentResolver")
                    });
                    Ok(JniRet::Object(h))
                },
            )
            .method("getAssets", "()Landroid/content/res/AssetManager;", get_assets_impl)
            .method("getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;", |rt, _, args| {
                // Align with ScarletNX's Context.java: external files live under <app_data>/files
                let base = rt.config().data_dir;
                let sub = args.first().and_then(|a| rt.get_string(a.as_handle()));
                let path = match sub {
                    Some(ref s) if !s.is_empty() => {
                        Path::new(&base).join(s).to_string_lossy().into_owned()
                    }
                    _ => base,
                };
                Ok(JniRet::Object(new_file(rt, path)))
            })
            .method("getFilesDir", "()Ljava/io/File;", |rt, _, _| {
                let p = rt.config().data_dir;
                Ok(JniRet::Object(new_file(rt, p)))
            })
            .method("getCacheDir", "()Ljava/io/File;", |rt, _, _| {
                let p = rt.config().cache_dir;
                Ok(JniRet::Object(new_file(rt, p)))
            })
            .method("getPackageCodePath", "()Ljava/lang/String;", |rt, _, _| {
                let p = rt.config().apk_path;
                Ok(JniRet::Object(rt.new_string(p)))
            })
            .method("getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/content/pm/ApplicationInfo", |r| {
                    r.new_empty_instance("android/content/pm/ApplicationInfo")
                });
                Ok(JniRet::Object(h))
            })
            .method("getObbDirs", "()[Ljava/io/File;", |rt, _, _| {
                let obb = Path::new(&rt.config().external_files_dir)
                    .join("obb")
                    .to_string_lossy()
                    .into_owned();
                let f = new_file(rt, obb);
                let arr = rt.new_object_array("java/io/File", vec![f]);
                Ok(JniRet::Object(arr))
            })
            .method("getPackageName", "()Ljava/lang/String;", |rt, _, _| {
                let pkg = rt.config().package_name;
                Ok(JniRet::Object(rt.new_string(pkg)))
            })
            .method("getPackageManager", "()Landroid/content/pm/PackageManager;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/content/pm/PackageManager", |r| {
                    r.new_empty_instance("android/content/pm/PackageManager")
                });
                Ok(JniRet::Object(h))
            })
            .method(
                "getSharedPreferences",
                "(Ljava/lang/String;I)Landroid/content/SharedPreferences;",
                |rt, _, args| {
                    let name = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_else(|| "default".to_string());
                    Ok(JniRet::Object(prefs::open_shared_preferences(rt, &name)))
                },
            )
            .method("getResources", "()Landroid/content/res/Resources;", get_resources_impl)
            .method("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", |rt, _, args| {
                let svc = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let handle = match svc.as_str() {
                    "display" => rt.get_or_init_singleton("svc:display", |r| {
                        r.new_empty_instance("android/hardware/display/DisplayManager")
                    }),
                    "window" => rt.get_or_init_singleton("svc:window", |r| {
                        r.new_empty_instance("android/view/WindowManager")
                    }),
                    "audio" => rt.get_or_init_singleton("svc:audio", |r| {
                        r.new_empty_instance("android/media/AudioManager")
                    }),
                    "power" => rt.get_or_init_singleton("svc:power", |r| {
                        r.new_empty_instance("android/os/PowerManager")
                    }),
                    "input" => rt.get_or_init_singleton("svc:input", |r| {
                        r.new_empty_instance("android/hardware/input/InputManager")
                    }),
                    _ => NULL_HANDLE,
                };
                Ok(JniRet::Object(handle))
            })
            .method("checkCallingOrSelfPermission", "(Ljava/lang/String;)I", |_, _, _| {
                Ok(JniRet::Int(PERMISSION_GRANTED))
            })
            .method("getApplicationContext", "()Landroid/content/Context;", |_, this, _| {
                Ok(JniRet::Object(this))
            })
            .build(),
    );

    // 2. android/view/ContextThemeWrapper
    reg.register(
        ClassBuilder::new("android/view/ContextThemeWrapper")
            .super_class("android/content/Context")
            .method("getResources", "()Landroid/content/res/Resources;", get_resources_impl)
            .build(),
    );

    // 3. android/app/Activity
    reg.register(
        ClassBuilder::new("android/app/Activity")
            .super_class("android/view/ContextThemeWrapper")
            .method("getIntent", "()Landroid/content/Intent;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/content/Intent", |r| {
                    r.new_empty_instance("android/content/Intent")
                });
                Ok(JniRet::Object(h))
            })
            .method("runOnUiThread", "(Ljava/lang/Runnable;)V", |rt, _, args| {
                let runnable = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                crate::unity::enqueue_runnable(rt, runnable);
                Ok(JniRet::Void)
            })
            .method("getWindow", "()Landroid/view/Window;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/Window", |r| {
                    r.new_empty_instance("android/view/Window")
                });
                Ok(JniRet::Object(h))
            })
            .method("findViewById", "(I)Landroid/view/View;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/View:decor", |r| {
                    r.new_instance("android/view/View", crate::android::display::ViewState::default())
                });
                Ok(JniRet::Object(h))
            })
            .method("getRequestedOrientation", "()I", |rt, this, _| {
                let ori = rt
                    .with_instance::<ActivityState, _>(this, |s| s.requested_orientation)
                    .unwrap_or_else(|| FALLBACK_ORIENTATION.load(Ordering::Relaxed));
                Ok(JniRet::Int(ori))
            })
            .method("setRequestedOrientation", "(I)V", |rt, this, args| {
                let ori = args
                    .first()
                    .map(|a| a.as_int())
                    .unwrap_or(SCREEN_ORIENTATION_UNSPECIFIED);
                FALLBACK_ORIENTATION.store(ori, Ordering::Relaxed);
                let _ = rt.with_instance::<ActivityState, _>(this, |s| {
                    s.requested_orientation = ori;
                });
                Ok(JniRet::Void)
            })
            .method("getWindowManager", "()Landroid/view/WindowManager;", |rt, _, _| {
                let h = rt.get_or_init_singleton("svc:window", |r| {
                    r.new_empty_instance("android/view/WindowManager")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 4. jp/co/cygames/activity/OverrideUnityActivity
    reg.register(
        ClassBuilder::new("jp/co/cygames/activity/OverrideUnityActivity")
            .super_class("android/app/Activity")
            .method(
                "getContentResolver",
                "()Landroid/content/ContentResolver;",
                |rt, _, _| {
                    let h = rt.get_or_init_singleton("android/content/ContentResolver", |r| {
                        r.new_empty_instance("android/content/ContentResolver")
                    });
                    Ok(JniRet::Object(h))
                },
            )
            .method("getAssets", "()Landroid/content/res/AssetManager;", get_assets_impl)
            .build(),
    );

    // 5. android/content/Intent
    reg.register(
        ClassBuilder::new("android/content/Intent")
            .method("getExtras", "()Landroid/os/Bundle;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/os/Bundle:empty", |r| {
                    r.new_empty_instance("android/os/Bundle")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 6. android/os/Bundle
    reg.register(
        ClassBuilder::new("android/os/Bundle")
            .method("containsKey", "(Ljava/lang/String;)Z", |_, _, _| {
                Ok(JniRet::Bool(false))
            })
            .method(
                "getString",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                |_, _, args| {
                    let def = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    Ok(JniRet::Object(def))
                },
            )
            .method("getString", "(Ljava/lang/String;)Ljava/lang/String;", |_, _, _| {
                Ok(JniRet::Object(NULL_HANDLE))
            })
            .build(),
    );

    // 7. android/content/res/AssetManager
    reg.register(ClassBuilder::new("android/content/ContentResolver").build());
    reg.register(
        ClassBuilder::new("android/content/res/AssetManager")
            .method("open", "(Ljava/lang/String;)Ljava/io/InputStream;", |rt, _, args| {
                let name = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let mut data = Vec::new();
                if let Some(read_fn) = rt.callbacks().read_asset {
                    if let Ok(cpath) = std::ffi::CString::new(name.as_str()) {
                        let mut len: usize = 0;
                        let ptr = read_fn(cpath.as_ptr(), &mut len);
                        if !ptr.is_null() && len > 0 {
                            data = unsafe { std::slice::from_raw_parts(ptr, len) }.to_vec();
                        }
                        if !ptr.is_null() {
                            if let Some(free_fn) = rt.callbacks().free_asset {
                                free_fn(ptr);
                            }
                        }
                    }
                }
                if data.is_empty() {
                    data = read_asset_bytes(rt, &name);
                }
                let h = rt.new_instance("java/io/InputStream", InputStreamState { data, pos: 0 });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 8. android/content/res/Resources
    reg.register(
        ClassBuilder::new("android/content/res/Resources")
            .method("getConfiguration", "()Landroid/content/res/Configuration;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/content/res/Configuration", |r| {
                    r.new_empty_instance("android/content/res/Configuration")
                });
                Ok(JniRet::Object(h))
            })
            .method(
                "getIdentifier",
                "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I",
                |rt, _, args| {
                    let name = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let def_type = args
                        .get(1)
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let def_pkg = args
                        .get(2)
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    Ok(JniRet::Int(resolve_resource_id(&name, &def_type, &def_pkg)))
                },
            )
            .build(),
    );

    // 9. android/content/pm/PackageManager
    reg.register(
        ClassBuilder::new("android/content/pm/PackageManager")
            .static_field(
                "PERMISSION_GRANTED",
                "I",
                |_, _| Ok(JniRet::Int(PERMISSION_GRANTED)),
                None,
            )
            .method(
                "getPackageInfo",
                "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;",
                |rt, _, _| {
                    let h = rt.get_or_init_singleton("android/content/pm/PackageInfo", |r| {
                        r.new_empty_instance("android/content/pm/PackageInfo")
                    });
                    Ok(JniRet::Object(h))
                },
            )
            .method("hasSystemFeature", "(Ljava/lang/String;)Z", |rt, _, args| {
                let feat = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let supported = matches!(
                    feat.as_str(),
                    "android.hardware.touchscreen"
                        | "android.hardware.touchscreen.multitouch"
                        | "android.hardware.touchscreen.multitouch.distinct"
                        | "android.hardware.screen.landscape"
                        | "android.hardware.screen.portrait"
                        | "android.hardware.opengles.aep"
                        | "android.hardware.vulkan.level"
                        | "android.hardware.vulkan.version"
                );
                Ok(JniRet::Bool(supported))
            })
            .build(),
    );

    // 10. android/content/pm/PackageInfo
    reg.register(
        ClassBuilder::new("android/content/pm/PackageInfo")
            .field("versionCode", "I", |_, _| Ok(JniRet::Int(600001)), None)
            .field(
                "versionName",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("6.0.1"))),
                None,
            )
            .build(),
    );

    // 11. android/content/pm/ApplicationInfo
    reg.register(
        ClassBuilder::new("android/content/pm/ApplicationInfo")
            .field(
                "splitPublicSourceDirs",
                "[Ljava/lang/String;",
                |rt, _| {
                    let apk_path = rt.config().apk_path;
                    let mut splits: Vec<JHandle> = Vec::new();
                    if let Some(app_dir) = Path::new(&apk_path).parent() {
                        if let Ok(rd) = std::fs::read_dir(app_dir) {
                            let mut paths: Vec<String> = rd
                                .flatten()
                                .map(|e| e.path())
                                .filter(|p| {
                                    p.is_file()
                                        && p.file_name()
                                            .and_then(|n| n.to_str())
                                            .map(|n| n.starts_with("split_") && n.ends_with(".apk"))
                                            .unwrap_or(false)
                                })
                                .map(|p| p.to_string_lossy().into_owned())
                                .collect();
                            paths.sort();
                            for p in paths {
                                splits.push(rt.new_string(p));
                            }
                        }
                    }
                    if splits.is_empty() {
                        Ok(JniRet::Object(NULL_HANDLE))
                    } else {
                        Ok(JniRet::Object(
                            rt.new_object_array("java/lang/String", splits),
                        ))
                    }
                },
                None,
            )
            .field("minSdkVersion", "I", |_, _| Ok(JniRet::Int(26)), None)
            .field("targetSdkVersion", "I", |_, _| Ok(JniRet::Int(35)), None)
            .build(),
    );

    // 12. android/content/pm/ActivityInfo
    reg.register(
        ClassBuilder::new("android/content/pm/ActivityInfo")
            .static_field(
                "SCREEN_ORIENTATION_UNSPECIFIED",
                "I",
                |_, _| Ok(JniRet::Int(SCREEN_ORIENTATION_UNSPECIFIED)),
                None,
            )
            .static_field(
                "SCREEN_ORIENTATION_LANDSCAPE",
                "I",
                |_, _| Ok(JniRet::Int(SCREEN_ORIENTATION_LANDSCAPE)),
                None,
            )
            .static_field(
                "SCREEN_ORIENTATION_PORTRAIT",
                "I",
                |_, _| Ok(JniRet::Int(SCREEN_ORIENTATION_PORTRAIT)),
                None,
            )
            .static_field(
                "SCREEN_ORIENTATION_REVERSE_LANDSCAPE",
                "I",
                |_, _| Ok(JniRet::Int(SCREEN_ORIENTATION_REVERSE_LANDSCAPE)),
                None,
            )
            .static_field(
                "SCREEN_ORIENTATION_REVERSE_PORTRAIT",
                "I",
                |_, _| Ok(JniRet::Int(SCREEN_ORIENTATION_REVERSE_PORTRAIT)),
                None,
            )
            .build(),
    );

    // 13. android/os/Environment
    reg.register(
        ClassBuilder::new("android/os/Environment")
            .static_field(
                "MEDIA_MOUNTED",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("mounted"))),
                None,
            )
            .static_method("getExternalStorageState", "()Ljava/lang/String;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_string("mounted")))
            })
            .build(),
    );

    // 14. java/io/File
    reg.register(
        ClassBuilder::new("java/io/File")
            .method("<init>", "(Ljava/lang/String;)V", |rt, this, args| {
                let p = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let _ = rt.objects.with_object_mut(this, |obj| {
                    *obj = JObjectData::Instance {
                        class_name: "java/io/File".to_string(),
                        state: std::sync::Arc::new(std::sync::Mutex::new(Box::new(FileState {
                            path: p,
                        }))),
                    };
                });
                Ok(JniRet::Void)
            })
            .method("getPath", "()Ljava/lang/String;", |rt, this, _| {
                let p = rt
                    .with_instance::<FileState, _>(this, |s| s.path.clone())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_string(p)))
            })
            .method("getAbsolutePath", "()Ljava/lang/String;", |rt, this, _| {
                let p = rt
                    .with_instance::<FileState, _>(this, |s| s.path.clone())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_string(p)))
            })
            .method("getCanonicalPath", "()Ljava/lang/String;", |rt, this, _| {
                let p = rt
                    .with_instance::<FileState, _>(this, |s| s.path.clone())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_string(p)))
            })
            .method("getParent", "()Ljava/lang/String;", |rt, this, _| {
                let parent = rt
                    .with_instance::<FileState, _>(this, |s| {
                        Path::new(&s.path)
                            .parent()
                            .map(|p| p.to_string_lossy().into_owned())
                    })
                    .flatten();
                match parent {
                    Some(p) => Ok(JniRet::Object(rt.new_string(p))),
                    None => Ok(JniRet::Object(NULL_HANDLE)),
                }
            })
            .build(),
    );

    // 15. java/io/InputStream
    reg.register(
        ClassBuilder::new("java/io/InputStream")
            .method("read", "()I", |rt, this, _| {
                let b = rt
                    .with_instance::<InputStreamState, _>(this, |s| {
                        if s.pos < s.data.len() {
                            let val = s.data[s.pos] as i32;
                            s.pos += 1;
                            val
                        } else {
                            -1
                        }
                    })
                    .unwrap_or(-1);
                Ok(JniRet::Int(b))
            })
            .method("available", "()I", |rt, this, _| {
                let rem = rt
                    .with_instance::<InputStreamState, _>(this, |s| {
                        s.data.len().saturating_sub(s.pos) as i32
                    })
                    .unwrap_or(0);
                Ok(JniRet::Int(rem))
            })
            .method("close", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 16. android/app/AlertDialog & android/app/AlertDialog$Builder
    reg.register(
        ClassBuilder::new("android/app/AlertDialog")
            .method("show", "()V", |_, _, _| Ok(JniRet::Void))
            .method("dismiss", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );
    reg.register(
        ClassBuilder::new("android/app/AlertDialog$Builder")
            .method("<init>", "(Landroid/content/Context;)V", |_, _, _| {
                Ok(JniRet::Void)
            })
            .method(
                "setTitle",
                "(Ljava/lang/CharSequence;)Landroid/app/AlertDialog$Builder;",
                |rt, this, args| {
                    if let Some(s) = args.first().and_then(|a| rt.get_string(a.as_handle())) {
                        eprintln!("[jni_fake/AlertDialog] Title: {s}");
                    }
                    Ok(JniRet::Object(this))
                },
            )
            .method(
                "setMessage",
                "(Ljava/lang/CharSequence;)Landroid/app/AlertDialog$Builder;",
                |rt, this, args| {
                    if let Some(s) = args.first().and_then(|a| rt.get_string(a.as_handle())) {
                        eprintln!("[jni_fake/AlertDialog] Message: {s}");
                    }
                    Ok(JniRet::Object(this))
                },
            )
            .method(
                "setPositiveButton",
                "(Ljava/lang/CharSequence;Landroid/content/DialogInterface$OnClickListener;)Landroid/app/AlertDialog$Builder;",
                |_, this, _| Ok(JniRet::Object(this)),
            )
            .method(
                "setNegativeButton",
                "(Ljava/lang/CharSequence;Landroid/content/DialogInterface$OnClickListener;)Landroid/app/AlertDialog$Builder;",
                |_, this, _| Ok(JniRet::Object(this)),
            )
            .method(
                "setCancelable",
                "(Z)Landroid/app/AlertDialog$Builder;",
                |_, this, _| Ok(JniRet::Object(this)),
            )
            .method("create", "()Landroid/app/AlertDialog;", |rt, _, _| {
                Ok(JniRet::Object(
                    rt.new_empty_instance("android/app/AlertDialog"),
                ))
            })
            .method("show", "()Landroid/app/AlertDialog;", |rt, _, _| {
                Ok(JniRet::Object(
                    rt.new_empty_instance("android/app/AlertDialog"),
                ))
            })
            .build(),
    );
}
