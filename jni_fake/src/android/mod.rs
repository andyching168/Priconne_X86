//! Tier 1 Android framework & core `java.*` / `javax.*` classes.

pub mod context;
pub mod display;
pub mod input;
pub mod prefs;
pub mod system;

use crate::registry::ClassRegistry;

pub fn register_classes(reg: &mut ClassRegistry) {
    context::register_classes(reg);
    display::register_classes(reg);
    input::register_classes(reg);
    prefs::register_classes(reg);
    system::register_classes(reg);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::types::RuntimeConfig;
    use alloc::collections::BTreeMap;
    use std::time::{SystemTime, UNIX_EPOCH};

    #[test]
    fn registers_all_tier1_android_and_java_classes() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);

        let expected = [
            // context.rs (15)
            "android/content/Context",
            "android/view/ContextThemeWrapper",
            "android/app/Activity",
            "jp/co/cygames/activity/OverrideUnityActivity",
            "android/content/Intent",
            "android/os/Bundle",
            "android/content/res/AssetManager",
            "android/content/res/Resources",
            "android/content/pm/PackageManager",
            "android/content/pm/PackageInfo",
            "android/content/pm/ApplicationInfo",
            "android/content/pm/ActivityInfo",
            "android/os/Environment",
            "java/io/File",
            "java/io/InputStream",
            // display.rs (14)
            "android/view/Display",
            "android/view/Display$Mode",
            "android/hardware/display/DisplayManager",
            "android/view/WindowManager",
            "android/view/WindowManager$LayoutParams",
            "android/view/WindowMetrics",
            "android/graphics/Rect",
            "android/view/Window",
            "android/view/View",
            "android/view/Surface",
            "android/view/WindowInsets",
            "android/content/res/Configuration",
            "android/view/Choreographer",
            "android/view/Choreographer$FrameCallback",
            // input.rs (6)
            "android/view/InputEvent",
            "android/view/MotionEvent",
            "android/view/KeyEvent",
            "android/view/KeyCharacterMap",
            "android/view/InputDevice",
            "android/hardware/input/InputManager",
            // prefs.rs (2)
            "android/content/SharedPreferences",
            "android/content/SharedPreferences$Editor",
            // system.rs (34)
            "android/os/Build",
            "android/os/Build$VERSION",
            "java/util/Locale",
            "android/os/LocaleList",
            "android/media/AudioManager",
            "android/media/AudioDeviceInfo",
            "android/os/PowerManager",
            "android/os/Looper",
            "android/os/Handler",
            "android/os/HandlerThread",
            "android/os/Handler$Callback",
            "android/os/Message",
            "android/os/Process",
            "android/net/Uri",
            "android/provider/Settings$Secure",
            "android/util/Log",
            "javax/net/ssl/TrustManagerFactory",
            "javax/net/ssl/X509TrustManager",
            "java/security/cert/Certificate",
            "java/security/cert/X509Certificate",
            "java/lang/Object",
            "java/lang/Class",
            "java/lang/ClassLoader",
            "java/lang/String",
            "java/lang/StringBuilder",
            "java/lang/Integer",
            "java/lang/Double",
            "java/lang/Long",
            "java/lang/Boolean",
            "java/lang/Thread",
            "java/lang/Runnable",
            "java/lang/System",
            "java/lang/Throwable",
            "java/util/Scanner",
        ];

        assert_eq!(expected.len(), 71);
        for cls in expected {
            assert!(
                reg.get_class(cls).is_some(),
                "expected class {cls} to be registered"
            );
        }

        // Verify Configuration has all 18 fields + getLocales method
        let cfg_cls = reg.get_class("android/content/res/Configuration").unwrap();
        assert_eq!(cfg_cls.fields.len(), 18);
        assert_eq!(cfg_cls.methods.len(), 1);
    }

    #[test]
    fn uri_encode_and_decode_roundtrip() {
        assert_eq!(
            system::uri_encode("hello world/a?b=c&d=1"),
            "hello%20world%2Fa%3Fb%3Dc%26d%3D1"
        );
        assert_eq!(
            system::uri_decode("hello%20world%2Fa%3Fb%3Dc%26d%3D1"),
            "hello world/a?b=c&d=1"
        );

        let utf8 = "公主連結! Re:Dive (繁中)";
        let encoded = system::uri_encode(utf8);
        assert!(encoded.contains('%'));
        assert_eq!(system::uri_decode(&encoded), utf8);
    }

    #[test]
    fn shared_preferences_roundtrip_persistence() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let tmp_dir = std::env::temp_dir().join(format!(
            "jni_fake_prefs_test_{}_{}",
            std::process::id(),
            nanos
        ));
        let tmp_dir_str = tmp_dir.to_string_lossy().into_owned();

        {
            let mut store = prefs::PrefsStore::open(&tmp_dir_str, "player_prefs");
            assert!(!store.contains("token"));

            let mut edits = BTreeMap::new();
            edits.insert(
                "token".to_string(),
                Some(prefs::PrefValue::String("abc\tdef\nline2\\end".to_string())),
            );
            edits.insert("volume".to_string(), Some(prefs::PrefValue::Int(85)));
            edits.insert("muted".to_string(), Some(prefs::PrefValue::Bool(true)));
            assert!(store.apply_edits(&edits));
        }

        // Re-open from disk and verify persistence
        {
            let mut reloaded = prefs::PrefsStore::open(&tmp_dir_str, "player_prefs");
            assert!(reloaded.contains("token"));
            assert_eq!(reloaded.get_string("token"), Some("abc\tdef\nline2\\end"));
            assert_eq!(reloaded.get_int("volume"), Some(85));
            assert_eq!(reloaded.get_bool("muted"), Some(true));

            // Remove a key and persist
            let mut edits = BTreeMap::new();
            edits.insert("muted".to_string(), None);
            assert!(reloaded.apply_edits(&edits));
        }

        {
            let after_remove = prefs::PrefsStore::open(&tmp_dir_str, "player_prefs");
            assert!(!after_remove.contains("muted"));
            assert_eq!(after_remove.get_int("volume"), Some(85));
        }

        let _ = std::fs::remove_dir_all(&tmp_dir);
    }

    #[test]
    fn configuration_and_display_metrics() {
        let cfg = RuntimeConfig {
            display_width: 1440,
            display_height: 810,
            display_dpi: 320,
            refresh_rate: 60.0,
            ..RuntimeConfig::default()
        };
        let m = display::compute_config_metrics(&cfg);
        assert_eq!(m.density_dpi, 320);
        assert_eq!(m.orientation, 2); // LANDSCAPE
        assert_eq!(m.screen_width_dp, 720);
        assert_eq!(m.screen_height_dp, 405);
        assert_eq!(m.smallest_screen_width_dp, 405);

        let portrait_cfg = RuntimeConfig {
            display_width: 720,
            display_height: 1280,
            display_dpi: 320,
            refresh_rate: 120.0,
            ..RuntimeConfig::default()
        };
        let pm = display::compute_config_metrics(&portrait_cfg);
        assert_eq!(pm.orientation, 1); // PORTRAIT
        assert_eq!(pm.screen_width_dp, 360);
        assert_eq!(pm.screen_height_dp, 640);
        assert_eq!(pm.smallest_screen_width_dp, 360);
    }

    #[test]
    fn keycode_to_unicode_mapping() {
        assert_eq!(input::keycode_to_unicode(29, 0), 'a' as i32);
        assert_eq!(input::keycode_to_unicode(29, 1), 'A' as i32);
        assert_eq!(input::keycode_to_unicode(7, 0), '0' as i32);
        assert_eq!(input::keycode_to_unicode(62, 0), ' ' as i32);
        assert_eq!(input::keycode_to_unicode(66, 0), '\n' as i32);
    }

    #[test]
    fn resource_id_lookup() {
        assert_eq!(
            context::resolve_resource_id("ok", "string", "android"),
            0x0104_000a
        );
        assert_eq!(
            context::resolve_resource_id("android:string/ok", "", ""),
            0x0104_000a
        );
        assert_eq!(context::resolve_resource_id("unknown", "string", "app"), 0);
    }
}
