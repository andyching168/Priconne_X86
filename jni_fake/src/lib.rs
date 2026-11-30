//! `jni_fake` — JVM-free Rust JNI runtime and Android compatibility shim.

#![cfg_attr(not(feature = "std"), no_std)]

extern crate alloc;

/// Diagnostics printed only when `SNX_JNI_FAKE_DEBUG=1` (method misses, IAB/WebView traces).
pub fn debug_enabled() -> bool {
    static ON: crate::sync::OnceLock<bool> = crate::sync::OnceLock::new();
    *ON.get_or_init(|| {
        crate::pal::env_var("SNX_JNI_FAKE_DEBUG")
            .map(|v| v == "1")
            .unwrap_or(false)
    })
}

#[macro_export]
macro_rules! jf_debug {
    ($($arg:tt)*) => {
        if $crate::debug_enabled() {
            $crate::jf_eprintln!($($arg)*);
        }
    };
}

pub mod android;
pub mod media;
pub mod object;
pub mod pal;
pub mod reflect;
pub mod registry;
pub mod stubs;
pub mod sync;
pub mod types;
pub mod unity;
pub mod vm;
pub mod webview;

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::any::Any;
use core::ffi::{c_char, c_void, CStr};

use crate::sync::{Mutex, OnceLock, RwLock};
use object::ObjectTable;
use registry::ClassRegistry;
use types::*;

/// Global runtime state owned by `jni_fake`.
pub struct JniRuntime {
    pub objects: ObjectTable,
    pub registry: RwLock<ClassRegistry>,
    pub natives: RwLock<BTreeMap<(String, String, String), NativeMethodEntry>>,
    pub config: RwLock<RuntimeConfig>,
    pub callbacks: RwLock<JniFakeCallbacks>,
    pub singletons: SingletonMap,
}

impl JniRuntime {
    pub fn new(config: RuntimeConfig, callbacks: JniFakeCallbacks) -> Self {
        let rt = Self {
            objects: ObjectTable::new(),
            registry: RwLock::new(ClassRegistry::new()),
            natives: RwLock::new(BTreeMap::new()),
            config: RwLock::new(config),
            callbacks: RwLock::new(callbacks),
            singletons: RwLock::new(BTreeMap::new()),
        };
        rt.register_all_builtin_classes();
        rt
    }

    fn register_all_builtin_classes(&self) {
        let mut reg = self.registry.write().unwrap();
        reflect::register_classes(&mut reg);
        unity::register_classes(&mut reg);
        android::register_classes(&mut reg);
        media::register_classes(&mut reg);
        webview::register_classes(&mut reg);
        stubs::register_classes(&mut reg);
    }

    // -- Convenience helpers used by all class implementations ---------------

    pub fn new_string(&self, s: impl Into<String>) -> JHandle {
        self.objects.alloc_local(JObjectData::String(s.into()))
    }

    pub fn get_string(&self, h: JHandle) -> Option<String> {
        self.objects.with_object(h, |obj| match obj {
            JObjectData::String(s) => Some(s.clone()),
            _ => None,
        })?
    }

    pub fn new_instance<T: Any + Send + 'static>(
        &self,
        class_name: impl Into<String>,
        state: T,
    ) -> JHandle {
        self.objects.alloc_local(JObjectData::Instance {
            class_name: class_name.into(),
            state: Arc::new(Mutex::new(Box::new(state))),
        })
    }

    pub fn new_empty_instance(&self, class_name: impl Into<String>) -> JHandle {
        self.new_instance(class_name, ())
    }

    pub fn with_instance<T: Any + Send + 'static, R>(
        &self,
        h: JHandle,
        f: impl FnOnce(&mut T) -> R,
    ) -> Option<R> {
        let arc = self.objects.with_object(h, |obj| match obj {
            JObjectData::Instance { state, .. } => Some(Arc::clone(state)),
            _ => None,
        })??;
        let mut guard = arc.lock().ok()?;
        let concrete = guard.downcast_mut::<T>()?;
        Some(f(concrete))
    }

    pub fn new_byte_array(&self, data: Vec<i8>) -> JHandle {
        self.objects.alloc_local(JObjectData::ByteArray(data))
    }

    pub fn new_int_array(&self, data: Vec<i32>) -> JHandle {
        self.objects.alloc_local(JObjectData::IntArray(data))
    }

    pub fn new_object_array(&self, elem_class: impl Into<String>, elems: Vec<JHandle>) -> JHandle {
        self.objects.alloc_local(JObjectData::ObjectArray {
            elem_class: elem_class.into(),
            elems,
        })
    }

    pub fn new_direct_buffer(&self, buf: Vec<u8>) -> JHandle {
        let cap = buf.len();
        let boxed = buf.into_boxed_slice();
        let ptr = boxed.as_ptr() as *mut u8;
        self.objects.alloc_local(JObjectData::DirectBuffer {
            ptr: SendPtr(ptr),
            cap,
            owned: Some(boxed),
        })
    }

    pub fn new_external_direct_buffer(&self, ptr: *mut u8, cap: usize) -> JHandle {
        self.objects.alloc_local(JObjectData::DirectBuffer {
            ptr: SendPtr(ptr),
            cap,
            owned: None,
        })
    }

    pub fn find_class_handle(&self, name: &str) -> JHandle {
        let norm = name.replace('.', "/");
        let reg = self.registry.read().unwrap();
        if reg.get_class(&norm).is_some() {
            drop(reg);
            return self.objects.alloc_local(JObjectData::Class(norm));
        }
        drop(reg);
        // Auto-register dynamic stub class for unknown classes when needed
        let mut reg_w = self.registry.write().unwrap();
        reg_w.ensure_stub_class(&norm);
        drop(reg_w);
        self.objects.alloc_local(JObjectData::Class(norm))
    }

    pub fn get_or_init_singleton(
        &self,
        key: &str,
        init: impl FnOnce(&Self) -> JHandle,
    ) -> JHandle {
        if let Some(&h) = self.singletons.read().unwrap().get(key) {
            return h;
        }
        let h = init(self);
        let global_h = self.objects.new_global_ref(h);
        let mut map = self.singletons.write().unwrap();
        *map.entry(key.to_string()).or_insert(global_h)
    }

    pub fn register_native(&self, class_name: &str, name: &str, sig: &str, fn_ptr: usize) {
        let mut map = self.natives.write().unwrap();
        map.insert(
            (class_name.to_string(), name.to_string(), sig.to_string()),
            NativeMethodEntry {
                class_name: class_name.to_string(),
                name: name.to_string(),
                sig: sig.to_string(),
                fn_ptr,
            },
        );
    }

    pub fn lookup_native(&self, class_name: &str, name: &str, sig: &str) -> Option<usize> {
        self.natives
            .read()
            .unwrap()
            .get(&(class_name.to_string(), name.to_string(), sig.to_string()))
            .map(|e| e.fn_ptr)
    }

    pub fn config(&self) -> RuntimeConfig {
        self.config.read().unwrap().clone()
    }

    pub fn callbacks(&self) -> JniFakeCallbacks {
        *self.callbacks.read().unwrap()
    }
}

static GLOBAL_RUNTIME: OnceLock<Arc<JniRuntime>> = OnceLock::new();

pub fn global_runtime() -> &'static Arc<JniRuntime> {
    GLOBAL_RUNTIME.get_or_init(|| {
        Arc::new(JniRuntime::new(
            RuntimeConfig::default(),
            JniFakeCallbacks::default(),
        ))
    })
}

// ---------------------------------------------------------------------------
// C FFI Entrypoints (matching include/jni_fake.h)
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn jni_fake_init(
    cfg: *const JniFakeConfigRaw,
    cbs: *const JniFakeCallbacks,
) -> i32 {
    let config = RuntimeConfig::from_raw(cfg);
    let callbacks = if cbs.is_null() {
        JniFakeCallbacks::default()
    } else {
        *cbs
    };
    if let Some(rt) = GLOBAL_RUNTIME.get() {
        *rt.config.write().unwrap() = config;
        *rt.callbacks.write().unwrap() = callbacks;
    } else {
        let _ = GLOBAL_RUNTIME.set(Arc::new(JniRuntime::new(config, callbacks)));
    }
    JNI_OK
}

#[no_mangle]
pub extern "C" fn jni_fake_shutdown() {
    unity::shutdown(global_runtime());
}

#[no_mangle]
pub extern "C" fn jni_fake_get_vm() -> *mut c_void {
    let _ = global_runtime();
    vm::get_java_vm_ptr()
}

#[no_mangle]
pub extern "C" fn jni_fake_get_env() -> *mut c_void {
    let _ = global_runtime();
    vm::get_jni_env_ptr()
}

#[no_mangle]
pub unsafe extern "C" fn jni_fake_lookup_native(
    class_name: *const c_char,
    method_name: *const c_char,
    signature: *const c_char,
) -> *mut c_void {
    if class_name.is_null() || method_name.is_null() || signature.is_null() {
        return core::ptr::null_mut();
    }
    let Ok(cls) = CStr::from_ptr(class_name).to_str() else {
        return core::ptr::null_mut();
    };
    let Ok(name) = CStr::from_ptr(method_name).to_str() else {
        return core::ptr::null_mut();
    };
    let Ok(sig) = CStr::from_ptr(signature).to_str() else {
        return core::ptr::null_mut();
    };
    global_runtime()
        .lookup_native(cls, name, sig)
        .map(|p| p as *mut c_void)
        .unwrap_or(core::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn jni_fake_method_signature(
    mid: jmethodID,
    buf: *mut c_char,
    buf_len: usize,
) -> usize {
    if mid.is_null() || buf.is_null() || buf_len == 0 {
        return 0;
    }
    let desc = &*mid;
    let bytes = desc.sig.as_bytes();
    let n = bytes.len().min(buf_len - 1);
    core::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, n);
    *buf.add(n) = 0;
    n
}

#[no_mangle]
pub extern "C" fn jni_fake_update_display(width: i32, height: i32, dpi: i32, refresh_rate: f32) {
    let rt = global_runtime();
    let mut cfg = rt.config.write().unwrap();
    if width > 0 {
        cfg.display_width = width;
    }
    if height > 0 {
        cfg.display_height = height;
    }
    if dpi > 0 {
        cfg.display_dpi = dpi;
    }
    if refresh_rate > 0.0 {
        cfg.refresh_rate = refresh_rate;
    }
}

#[no_mangle]
pub extern "C" fn jni_fake_unity_on_surface(native_window_ptr: *mut c_void) {
    unity::on_surface(global_runtime(), native_window_ptr);
}

#[no_mangle]
pub extern "C" fn jni_fake_unity_render_frame() -> bool {
    unity::render_frame(global_runtime())
}

#[no_mangle]
pub extern "C" fn jni_fake_unity_inject_touch(
    action: i32,
    pointer_id: i32,
    x: f32,
    y: f32,
    event_time_ms: i64,
) -> bool {
    unity::inject_touch(global_runtime(), action, pointer_id, x, y, event_time_ms)
}

#[no_mangle]
pub extern "C" fn jni_fake_unity_inject_key(action: i32, key_code: i32, meta_state: i32) -> bool {
    unity::inject_key(global_runtime(), action, key_code, meta_state)
}

#[no_mangle]
pub unsafe extern "C" fn jni_fake_unity_set_input_text(text: *const c_char, closed: bool) {
    let s = if text.is_null() {
        String::new()
    } else {
        CStr::from_ptr(text).to_string_lossy().into_owned()
    };
    unity::set_input_text(global_runtime(), &s, closed);
}

#[no_mangle]
pub unsafe extern "C" fn jni_fake_unity_send_message(
    game_object: *const c_char,
    method: *const c_char,
    message: *const c_char,
) {
    let go = if game_object.is_null() {
        ""
    } else {
        CStr::from_ptr(game_object).to_str().unwrap_or("")
    };
    let m = if method.is_null() {
        ""
    } else {
        CStr::from_ptr(method).to_str().unwrap_or("")
    };
    let msg = if message.is_null() {
        ""
    } else {
        CStr::from_ptr(message).to_str().unwrap_or("")
    };
    unity::send_message(global_runtime(), go, m, msg);
}
