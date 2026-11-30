//! Display, Window, View, Surface, Configuration, and Choreographer Android classes.

use alloc::vec;
use core::ffi::c_void;
use core::sync::atomic::{AtomicI32, Ordering};

use crate::registry::ClassRegistry;
use crate::types::*;
use crate::JniRuntime;

/// Backing state for `android/graphics/Rect`.
#[derive(Debug, Clone, Copy, Default)]
pub struct RectState {
    pub left: i32,
    pub top: i32,
    pub right: i32,
    pub bottom: i32,
}

/// Backing state for `android/view/View`.
#[derive(Debug, Clone, Default)]
pub struct ViewState {
    pub system_ui_visibility: i32,
}

/// Backing state for `android/view/Surface`, holding an optional native window pointer.
#[derive(Debug, Clone, Copy, Default)]
pub struct SurfaceState {
    pub native_window: Option<usize>,
}

impl SurfaceState {
    pub fn from_ptr(ptr: *mut c_void) -> Self {
        Self {
            native_window: if ptr.is_null() {
                None
            } else {
                Some(ptr as usize)
            },
        }
    }

    pub fn as_ptr(&self) -> *mut c_void {
        self.native_window
            .map(|p| p as *mut c_void)
            .unwrap_or(core::ptr::null_mut())
    }
}

/// Create a new `android/view/Surface` instance wrapping `native_window`.
pub fn new_surface(rt: &JniRuntime, native_window: *mut c_void) -> JHandle {
    rt.new_instance("android/view/Surface", SurfaceState::from_ptr(native_window))
}

/// Derived Android `Configuration` metrics computed from live `RuntimeConfig`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ConfigMetrics {
    pub density_dpi: i32,
    pub orientation: i32,
    pub screen_width_dp: i32,
    pub screen_height_dp: i32,
    pub smallest_screen_width_dp: i32,
    pub screen_layout: i32,
}

/// Compute live `Configuration` metrics from `RuntimeConfig`.
pub fn compute_config_metrics(cfg: &RuntimeConfig) -> ConfigMetrics {
    let dpi = if cfg.display_dpi > 0 {
        cfg.display_dpi
    } else {
        320
    };
    let w = if cfg.display_width > 0 {
        cfg.display_width
    } else {
        1440
    };
    let h = if cfg.display_height > 0 {
        cfg.display_height
    } else {
        810
    };
    let screen_width_dp = (w * 160) / dpi;
    let screen_height_dp = (h * 160) / dpi;
    let smallest_screen_width_dp = screen_width_dp.min(screen_height_dp);
    // Configuration.ORIENTATION_LANDSCAPE = 2, ORIENTATION_PORTRAIT = 1
    let orientation = if w >= h { 2 } else { 1 };
    // SCREENLAYOUT_SIZE_NORMAL (0x02) | SCREENLAYOUT_LONG_YES (0x20)
    let screen_layout = 0x22;
    ConfigMetrics {
        density_dpi: dpi,
        orientation,
        screen_width_dp,
        screen_height_dp,
        smallest_screen_width_dp,
        screen_layout,
    }
}

static FALLBACK_SYS_UI_VIS: AtomicI32 = AtomicI32::new(0);

pub const FLAG_KEEP_SCREEN_ON: i32 = 128;
pub const SYSTEM_UI_FLAG_HIDE_NAVIGATION: i32 = 0x0000_0002;
pub const SYSTEM_UI_FLAG_FULLSCREEN: i32 = 0x0000_0004;
pub const SYSTEM_UI_FLAG_LAYOUT_STABLE: i32 = 0x0000_0100;
pub const SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION: i32 = 0x0000_0200;
pub const SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN: i32 = 0x0000_0400;
pub const SYSTEM_UI_FLAG_IMMERSIVE: i32 = 0x0000_0800;
pub const SYSTEM_UI_FLAG_IMMERSIVE_STICKY: i32 = 0x0000_1000;

pub fn register_classes(reg: &mut ClassRegistry) {
    // 1. android/view/Display
    reg.register(
        ClassBuilder::new("android/view/Display")
            .method("getDisplayId", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("getRotation", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("getWidth", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_width))
            })
            .method("getHeight", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_height))
            })
            .method("getRefreshRate", "()F", |rt, _, _| {
                Ok(JniRet::Float(rt.config().refresh_rate))
            })
            .method("isWideColorGamut", "()Z", |_, _, _| Ok(JniRet::Bool(false)))
            .method("getAppVsyncOffsetNanos", "()J", |_, _, _| Ok(JniRet::Long(0)))
            .method("getPresentationDeadlineNanos", "()J", |_, _, _| {
                Ok(JniRet::Long(16_666_666))
            })
            .method("isHdr", "()Z", |_, _, _| Ok(JniRet::Bool(false)))
            .method("getSupportedModes", "()[Landroid/view/Display$Mode;", |rt, _, _| {
                let mode = rt.new_empty_instance("android/view/Display$Mode");
                let arr = rt.new_object_array("android/view/Display$Mode", vec![mode]);
                Ok(JniRet::Object(arr))
            })
            .build(),
    );

    // 2. android/view/Display$Mode
    reg.register(
        ClassBuilder::new("android/view/Display$Mode")
            .method("getPhysicalWidth", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_width))
            })
            .method("getPhysicalHeight", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_height))
            })
            .method("getRefreshRate", "()F", |rt, _, _| {
                Ok(JniRet::Float(rt.config().refresh_rate))
            })
            .build(),
    );

    // 3. android/hardware/display/DisplayManager
    reg.register(
        ClassBuilder::new("android/hardware/display/DisplayManager")
            .method("getDisplay", "(I)Landroid/view/Display;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/Display", |r| {
                    r.new_empty_instance("android/view/Display")
                });
                Ok(JniRet::Object(h))
            })
            .method(
                "registerDisplayListener",
                "(Landroid/hardware/display/DisplayManager$DisplayListener;Landroid/os/Handler;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .method(
                "unregisterDisplayListener",
                "(Landroid/hardware/display/DisplayManager$DisplayListener;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .build(),
    );

    // 4. android/view/WindowManager
    reg.register(
        ClassBuilder::new("android/view/WindowManager")
            .method("getMaximumWindowMetrics", "()Landroid/view/WindowMetrics;", |rt, _, _| {
                let h = rt.new_empty_instance("android/view/WindowMetrics");
                Ok(JniRet::Object(h))
            })
            .method("getDefaultDisplay", "()Landroid/view/Display;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/Display", |r| {
                    r.new_empty_instance("android/view/Display")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 5. android/view/WindowManager$LayoutParams
    reg.register(
        ClassBuilder::new("android/view/WindowManager$LayoutParams")
            .static_field(
                "FLAG_KEEP_SCREEN_ON",
                "I",
                |_, _| Ok(JniRet::Int(FLAG_KEEP_SCREEN_ON)),
                None,
            )
            .build(),
    );

    // 6. android/view/WindowMetrics
    reg.register(
        ClassBuilder::new("android/view/WindowMetrics")
            .method("getBounds", "()Landroid/graphics/Rect;", |rt, _, _| {
                let cfg = rt.config();
                let rect = rt.new_instance(
                    "android/graphics/Rect",
                    RectState {
                        left: 0,
                        top: 0,
                        right: cfg.display_width,
                        bottom: cfg.display_height,
                    },
                );
                Ok(JniRet::Object(rect))
            })
            .build(),
    );

    // 7. android/graphics/Rect
    reg.register(
        ClassBuilder::new("android/graphics/Rect")
            .field(
                "left",
                "I",
                |rt, this| {
                    let v = rt
                        .with_instance::<RectState, _>(this, |r| r.left)
                        .unwrap_or(0);
                    Ok(JniRet::Int(v))
                },
                None,
            )
            .field(
                "top",
                "I",
                |rt, this| {
                    let v = rt
                        .with_instance::<RectState, _>(this, |r| r.top)
                        .unwrap_or(0);
                    Ok(JniRet::Int(v))
                },
                None,
            )
            .field(
                "right",
                "I",
                |rt, this| {
                    let v = rt
                        .with_instance::<RectState, _>(this, |r| r.right)
                        .unwrap_or_else(|| rt.config().display_width);
                    Ok(JniRet::Int(v))
                },
                None,
            )
            .field(
                "bottom",
                "I",
                |rt, this| {
                    let v = rt
                        .with_instance::<RectState, _>(this, |r| r.bottom)
                        .unwrap_or_else(|| rt.config().display_height);
                    Ok(JniRet::Int(v))
                },
                None,
            )
            .method("width", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<RectState, _>(this, |r| r.right - r.left)
                    .unwrap_or_else(|| rt.config().display_width);
                Ok(JniRet::Int(v))
            })
            .method("height", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<RectState, _>(this, |r| r.bottom - r.top)
                    .unwrap_or_else(|| rt.config().display_height);
                Ok(JniRet::Int(v))
            })
            .build(),
    );

    // 8. android/view/Window
    reg.register(
        ClassBuilder::new("android/view/Window")
            .method("setFlags", "(II)V", |_, _, _| Ok(JniRet::Void))
            .method("getDecorView", "()Landroid/view/View;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/View:decor", |r| {
                    r.new_instance("android/view/View", ViewState::default())
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 9. android/view/View
    reg.register(
        ClassBuilder::new("android/view/View")
            .static_field(
                "SYSTEM_UI_FLAG_HIDE_NAVIGATION",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_HIDE_NAVIGATION)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_FULLSCREEN",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_FULLSCREEN)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_LAYOUT_STABLE",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_LAYOUT_STABLE)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_IMMERSIVE",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_IMMERSIVE)),
                None,
            )
            .static_field(
                "SYSTEM_UI_FLAG_IMMERSIVE_STICKY",
                "I",
                |_, _| Ok(JniRet::Int(SYSTEM_UI_FLAG_IMMERSIVE_STICKY)),
                None,
            )
            .method(
                "setOnSystemUiVisibilityChangeListener",
                "(Landroid/view/View$OnSystemUiVisibilityChangeListener;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .method("getSystemUiVisibility", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<ViewState, _>(this, |s| s.system_ui_visibility)
                    .unwrap_or_else(|| FALLBACK_SYS_UI_VIS.load(Ordering::Relaxed));
                Ok(JniRet::Int(v))
            })
            .method("setSystemUiVisibility", "(I)V", |rt, this, args| {
                let v = args.first().map(|a| a.as_int()).unwrap_or(0);
                FALLBACK_SYS_UI_VIS.store(v, Ordering::Relaxed);
                let _ = rt.with_instance::<ViewState, _>(this, |s| {
                    s.system_ui_visibility = v;
                });
                Ok(JniRet::Void)
            })
            .method("getDisplay", "()Landroid/view/Display;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/Display", |r| {
                    r.new_empty_instance("android/view/Display")
                });
                Ok(JniRet::Object(h))
            })
            .method(
                "addOnLayoutChangeListener",
                "(Landroid/view/View$OnLayoutChangeListener;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .method(
                "removeOnLayoutChangeListener",
                "(Landroid/view/View$OnLayoutChangeListener;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .method("getRootView", "()Landroid/view/View;", |_, this, _| {
                Ok(JniRet::Object(this))
            })
            .method("getLeft", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("getTop", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("getWidth", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_width))
            })
            .method("getHeight", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_height))
            })
            .method("requestApplyInsets", "()V", |_, _, _| Ok(JniRet::Void))
            .method("getRootWindowInsets", "()Landroid/view/WindowInsets;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/WindowInsets", |r| {
                    r.new_empty_instance("android/view/WindowInsets")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 10. android/view/Surface
    reg.register(
        ClassBuilder::new("android/view/Surface")
            .method("isValid", "()Z", |rt, this, _| {
                let valid = rt
                    .with_instance::<SurfaceState, _>(this, |s| s.native_window.is_some())
                    .unwrap_or(true);
                Ok(JniRet::Bool(valid))
            })
            .method("isWindow", "()Z", |_, _, _| Ok(JniRet::Bool(true)))
            .method("isTexture", "()Z", |_, _, _| Ok(JniRet::Bool(false)))
            .method("width", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_width))
            })
            .method("height", "()I", |rt, _, _| {
                Ok(JniRet::Int(rt.config().display_height))
            })
            .method("release", "()V", |rt, this, _| {
                let _ = rt.with_instance::<SurfaceState, _>(this, |s| {
                    s.native_window = None;
                });
                Ok(JniRet::Void)
            })
            .build(),
    );

    // 11. android/view/WindowInsets
    reg.register(
        ClassBuilder::new("android/view/WindowInsets")
            .method("getDisplayCutout", "()Landroid/view/DisplayCutout;", |_, _, _| {
                Ok(JniRet::Object(NULL_HANDLE))
            })
            .build(),
    );

    // 12. android/content/res/Configuration
    reg.register(
        ClassBuilder::new("android/content/res/Configuration")
            .field("colorMode", "I", |_, _| Ok(JniRet::Int(0)), None)
            .field("fontScale", "F", |_, _| Ok(JniRet::Float(1.0)), None)
            .field("fontWeightAdjustment", "I", |_, _| Ok(JniRet::Int(0)), None)
            .field(
                "densityDpi",
                "I",
                |rt, _| Ok(JniRet::Int(compute_config_metrics(&rt.config()).density_dpi)),
                None,
            )
            .field("keyboard", "I", |_, _| Ok(JniRet::Int(2)), None)
            .field("hardKeyboardHidden", "I", |_, _| Ok(JniRet::Int(1)), None)
            .field("keyboardHidden", "I", |_, _| Ok(JniRet::Int(1)), None)
            .field("mcc", "I", |_, _| Ok(JniRet::Int(0)), None)
            .field("mnc", "I", |_, _| Ok(JniRet::Int(0)), None)
            .field("navigation", "I", |_, _| Ok(JniRet::Int(1)), None)
            .field("navigationHidden", "I", |_, _| Ok(JniRet::Int(2)), None)
            .field(
                "orientation",
                "I",
                |rt, _| Ok(JniRet::Int(compute_config_metrics(&rt.config()).orientation)),
                None,
            )
            .field(
                "screenHeightDp",
                "I",
                |rt, _| {
                    Ok(JniRet::Int(
                        compute_config_metrics(&rt.config()).screen_height_dp,
                    ))
                },
                None,
            )
            .field(
                "screenWidthDp",
                "I",
                |rt, _| {
                    Ok(JniRet::Int(
                        compute_config_metrics(&rt.config()).screen_width_dp,
                    ))
                },
                None,
            )
            .field(
                "smallestScreenWidthDp",
                "I",
                |rt, _| {
                    Ok(JniRet::Int(
                        compute_config_metrics(&rt.config()).smallest_screen_width_dp,
                    ))
                },
                None,
            )
            .field(
                "screenLayout",
                "I",
                |rt, _| Ok(JniRet::Int(compute_config_metrics(&rt.config()).screen_layout)),
                None,
            )
            .field("touchscreen", "I", |_, _| Ok(JniRet::Int(3)), None)
            .field("uiMode", "I", |_, _| Ok(JniRet::Int(0x11)), None)
            .method("getLocales", "()Landroid/os/LocaleList;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/os/LocaleList", |r| {
                    r.new_empty_instance("android/os/LocaleList")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 13. android/view/Choreographer
    reg.register(
        ClassBuilder::new("android/view/Choreographer")
            .static_method("getInstance", "()Landroid/view/Choreographer;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/Choreographer", |r| {
                    r.new_empty_instance("android/view/Choreographer")
                });
                Ok(JniRet::Object(h))
            })
            .method(
                "postFrameCallback",
                "(Landroid/view/Choreographer$FrameCallback;)V",
                |rt, _, args| {
                    let cb = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    crate::unity::post_frame_callback(rt, cb);
                    Ok(JniRet::Void)
                },
            )
            .method(
                "removeFrameCallback",
                "(Landroid/view/Choreographer$FrameCallback;)V",
                |_, _, args| {
                    let cb = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    crate::unity::remove_frame_callback(cb);
                    Ok(JniRet::Void)
                },
            )
            .build(),
    );

    // 14. android/view/Choreographer$FrameCallback
    reg.register(
        ClassBuilder::new("android/view/View$OnSystemUiVisibilityChangeListener")
            .method("onSystemUiVisibilityChange", "(I)V", |_, _, _| {
                Ok(JniRet::Void)
            })
            .build(),
    );
    reg.register(
        ClassBuilder::new("android/view/Choreographer$FrameCallback")
            .method("doFrame", "(J)V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );
}
