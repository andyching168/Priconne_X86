#![allow(non_camel_case_types, dead_code)]

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::any::Any;
use core::ffi::{c_char, c_int, c_void, CStr};

use crate::sync::{Mutex, RwLock};

// ---------------------------------------------------------------------------
// Standard JNI C ABI primitive types & constants
// ---------------------------------------------------------------------------

pub type jboolean = u8;
pub type jbyte = i8;
pub type jchar = u16;
pub type jshort = i16;
pub type jint = i32;
pub type jlong = i64;
pub type jfloat = f32;
pub type jdouble = f64;
pub type jsize = i32;

pub type jobject = *mut c_void;
pub type jclass = jobject;
pub type jstring = jobject;
pub type jarray = jobject;
pub type jobjectArray = jarray;
pub type jbooleanArray = jarray;
pub type jbyteArray = jarray;
pub type jcharArray = jarray;
pub type jshortArray = jarray;
pub type jintArray = jarray;
pub type jlongArray = jarray;
pub type jfloatArray = jarray;
pub type jdoubleArray = jarray;
pub type jthrowable = jobject;
pub type jweak = jobject;

pub type jmethodID = *const MethodDesc;
pub type jfieldID = *const FieldDesc;

pub const JNI_FALSE: jboolean = 0;
pub const JNI_TRUE: jboolean = 1;

pub const JNI_OK: jint = 0;
pub const JNI_ERR: jint = -1;
pub const JNI_EDETACHED: jint = -2;
pub const JNI_EVERSION: jint = -3;
pub const JNI_ENOMEM: jint = -4;
pub const JNI_EEXIST: jint = -5;
pub const JNI_EINVAL: jint = -6;

pub const JNI_VERSION_1_1: jint = 0x0001_0001;
pub const JNI_VERSION_1_2: jint = 0x0001_0002;
pub const JNI_VERSION_1_4: jint = 0x0001_0004;
pub const JNI_VERSION_1_6: jint = 0x0001_0006;

pub const JNI_COMMIT: jint = 1;
pub const JNI_ABORT: jint = 2;

#[repr(C)]
#[derive(Copy, Clone)]
pub union jvalue {
    pub z: jboolean,
    pub b: jbyte,
    pub c: jchar,
    pub s: jshort,
    pub i: jint,
    pub j: jlong,
    pub f: jfloat,
    pub d: jdouble,
    pub l: jobject,
}

impl Default for jvalue {
    fn default() -> Self {
        Self { j: 0 }
    }
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct JNINativeMethod {
    pub name: *const c_char,
    pub signature: *const c_char,
    pub fn_ptr: *mut c_void,
}

// ---------------------------------------------------------------------------
// Opaque Handle & Safe Rust Dispatch Types
// ---------------------------------------------------------------------------

/// Non-zero opaque object handle. `0` represents Java `null`.
pub type JHandle = u64;

pub const NULL_HANDLE: JHandle = 0;

#[inline]
pub fn handle_to_jobject(h: JHandle) -> jobject {
    h as usize as jobject
}

#[inline]
pub fn jobject_to_handle(obj: jobject) -> JHandle {
    obj as usize as JHandle
}

/// Wrapper for raw pointers stored inside `JObjectData::DirectBuffer`.
#[derive(Debug, Copy, Clone)]
pub struct SendPtr(pub *mut u8);
unsafe impl Send for SendPtr {}
unsafe impl Sync for SendPtr {}

#[derive(Debug, Clone)]
pub enum JniArg {
    Bool(bool),
    Byte(i8),
    Char(u16),
    Short(i16),
    Int(i32),
    Long(i64),
    Float(f32),
    Double(f64),
    Object(JHandle),
}

impl JniArg {
    pub fn as_bool(&self) -> bool {
        match *self {
            JniArg::Bool(v) => v,
            JniArg::Int(v) => v != 0,
            _ => false,
        }
    }
    pub fn as_byte(&self) -> i8 {
        match *self {
            JniArg::Byte(v) => v,
            JniArg::Int(v) => v as i8,
            _ => 0,
        }
    }
    pub fn as_char(&self) -> u16 {
        match *self {
            JniArg::Char(v) => v,
            JniArg::Int(v) => v as u16,
            _ => 0,
        }
    }
    pub fn as_short(&self) -> i16 {
        match *self {
            JniArg::Short(v) => v,
            JniArg::Int(v) => v as i16,
            _ => 0,
        }
    }
    pub fn as_int(&self) -> i32 {
        match *self {
            JniArg::Int(v) => v,
            JniArg::Long(v) => v as i32,
            JniArg::Bool(v) => i32::from(v),
            _ => 0,
        }
    }
    pub fn as_long(&self) -> i64 {
        match *self {
            JniArg::Long(v) => v,
            JniArg::Int(v) => i64::from(v),
            _ => 0,
        }
    }
    pub fn as_float(&self) -> f32 {
        match *self {
            JniArg::Float(v) => v,
            JniArg::Double(v) => v as f32,
            _ => 0.0,
        }
    }
    pub fn as_double(&self) -> f64 {
        match *self {
            JniArg::Double(v) => v,
            JniArg::Float(v) => f64::from(v),
            _ => 0.0,
        }
    }
    pub fn as_handle(&self) -> JHandle {
        match *self {
            JniArg::Object(h) => h,
            _ => NULL_HANDLE,
        }
    }
}

#[derive(Debug, Clone)]
pub enum JniRet {
    Void,
    Bool(bool),
    Byte(i8),
    Char(u16),
    Short(i16),
    Int(i32),
    Long(i64),
    Float(f32),
    Double(f64),
    Object(JHandle),
}

impl JniRet {
    pub fn into_bool(self) -> bool {
        match self {
            JniRet::Bool(v) => v,
            JniRet::Int(v) => v != 0,
            _ => false,
        }
    }
    pub fn into_byte(self) -> i8 {
        match self {
            JniRet::Byte(v) => v,
            JniRet::Int(v) => v as i8,
            _ => 0,
        }
    }
    pub fn into_char(self) -> u16 {
        match self {
            JniRet::Char(v) => v,
            JniRet::Int(v) => v as u16,
            _ => 0,
        }
    }
    pub fn into_short(self) -> i16 {
        match self {
            JniRet::Short(v) => v,
            JniRet::Int(v) => v as i16,
            _ => 0,
        }
    }
    pub fn into_int(self) -> i32 {
        match self {
            JniRet::Int(v) => v,
            JniRet::Long(v) => v as i32,
            JniRet::Bool(v) => i32::from(v),
            _ => 0,
        }
    }
    pub fn into_long(self) -> i64 {
        match self {
            JniRet::Long(v) => v,
            JniRet::Int(v) => i64::from(v),
            _ => 0,
        }
    }
    pub fn into_float(self) -> f32 {
        match self {
            JniRet::Float(v) => v,
            JniRet::Double(v) => v as f32,
            _ => 0.0,
        }
    }
    pub fn into_double(self) -> f64 {
        match self {
            JniRet::Double(v) => v,
            JniRet::Float(v) => f64::from(v),
            _ => 0.0,
        }
    }
    pub fn into_handle(self) -> JHandle {
        match self {
            JniRet::Object(h) => h,
            _ => NULL_HANDLE,
        }
    }
}

#[derive(Debug, Clone)]
pub struct JniException {
    pub class_name: String,
    pub message: String,
}

impl JniException {
    pub fn new(class_name: impl Into<String>, message: impl Into<String>) -> Self {
        Self {
            class_name: class_name.into(),
            message: message.into(),
        }
    }
}

pub type JniResult<T = JniRet> = Result<T, JniException>;

// ---------------------------------------------------------------------------
// Heap Object Representation
// ---------------------------------------------------------------------------

pub enum JObjectData {
    Class(String),
    String(String),
    BooleanArray(Vec<u8>),
    ByteArray(Vec<i8>),
    CharArray(Vec<u16>),
    ShortArray(Vec<i16>),
    IntArray(Vec<i32>),
    LongArray(Vec<i64>),
    FloatArray(Vec<f32>),
    DoubleArray(Vec<f64>),
    ObjectArray {
        elem_class: String,
        elems: Vec<JHandle>,
    },
    DirectBuffer {
        ptr: SendPtr,
        cap: usize,
        owned: Option<Box<[u8]>>,
    },
    ReflectMethod {
        class_name: String,
        method_name: String,
        sig: String,
        is_static: bool,
        is_ctor: bool,
    },
    ReflectField {
        class_name: String,
        field_name: String,
        sig: String,
        is_static: bool,
    },
    Proxy {
        gc_handle: i64,
        ifaces: Vec<String>,
        active: bool,
    },
    Throwable {
        class_name: String,
        message: String,
    },
    Instance {
        class_name: String,
        state: Arc<Mutex<Box<dyn Any + Send>>>,
    },
}

impl JObjectData {
    pub fn class_name(&self) -> &str {
        match self {
            JObjectData::Class(_) => "java/lang/Class",
            JObjectData::String(_) => "java/lang/String",
            JObjectData::BooleanArray(_) => "[Z",
            JObjectData::ByteArray(_) => "[B",
            JObjectData::CharArray(_) => "[C",
            JObjectData::ShortArray(_) => "[S",
            JObjectData::IntArray(_) => "[I",
            JObjectData::LongArray(_) => "[J",
            JObjectData::FloatArray(_) => "[F",
            JObjectData::DoubleArray(_) => "[D",
            JObjectData::ObjectArray { .. } => "[Ljava/lang/Object;",
            JObjectData::DirectBuffer { .. } => "java/nio/DirectByteBuffer",
            JObjectData::ReflectMethod { is_ctor: true, .. } => "java/lang/reflect/Constructor",
            JObjectData::ReflectMethod { is_ctor: false, .. } => "java/lang/reflect/Method",
            JObjectData::ReflectField { .. } => "java/lang/reflect/Field",
            JObjectData::Proxy { ifaces, .. } => {
                ifaces.first().map(|s| s.as_str()).unwrap_or("java/lang/Object")
            }
            JObjectData::Throwable { class_name, .. } => class_name.as_str(),
            JObjectData::Instance { class_name, .. } => class_name.as_str(),
        }
    }
}

// ---------------------------------------------------------------------------
// Class / Method / Field Descriptors
// ---------------------------------------------------------------------------

pub type MethodFn = fn(rt: &crate::JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet>;
pub type FieldGetFn = fn(rt: &crate::JniRuntime, this: JHandle) -> JniResult<JniRet>;
pub type FieldSetFn = fn(rt: &crate::JniRuntime, this: JHandle, val: JniArg) -> JniResult<()>;

pub struct MethodDesc {
    pub class_name: String,
    pub name: String,
    pub sig: String,
    pub is_static: bool,
    pub handler: MethodFn,
}

pub struct FieldDesc {
    pub class_name: String,
    pub name: String,
    pub sig: String,
    pub is_static: bool,
    pub getter: FieldGetFn,
    pub setter: Option<FieldSetFn>,
}

pub struct ClassDesc {
    pub name: String,
    pub super_class: Option<String>,
    pub interfaces: Vec<String>,
    pub methods: Vec<&'static MethodDesc>,
    pub fields: Vec<&'static FieldDesc>,
}

/// Builder used by module registration functions (`android::register`, `media::register`, etc.)
pub struct ClassBuilder {
    name: String,
    super_class: Option<String>,
    interfaces: Vec<String>,
    methods: Vec<&'static MethodDesc>,
    fields: Vec<&'static FieldDesc>,
}

impl ClassBuilder {
    pub fn new(name: impl Into<String>) -> Self {
        let n = name.into();
        let super_class = if n == "java/lang/Object" {
            None
        } else {
            Some("java/lang/Object".to_string())
        };
        Self {
            name: n,
            super_class,
            interfaces: Vec::new(),
            methods: Vec::new(),
            fields: Vec::new(),
        }
    }

    pub fn super_class(mut self, sup: impl Into<String>) -> Self {
        self.super_class = Some(sup.into());
        self
    }

    pub fn interface(mut self, iface: impl Into<String>) -> Self {
        self.interfaces.push(iface.into());
        self
    }

    pub fn method(
        mut self,
        name: impl Into<String>,
        sig: impl Into<String>,
        handler: MethodFn,
    ) -> Self {
        let desc: &'static MethodDesc = Box::leak(Box::new(MethodDesc {
            class_name: self.name.clone(),
            name: name.into(),
            sig: sig.into(),
            is_static: false,
            handler,
        }));
        self.methods.push(desc);
        self
    }

    pub fn static_method(
        mut self,
        name: impl Into<String>,
        sig: impl Into<String>,
        handler: MethodFn,
    ) -> Self {
        let desc: &'static MethodDesc = Box::leak(Box::new(MethodDesc {
            class_name: self.name.clone(),
            name: name.into(),
            sig: sig.into(),
            is_static: true,
            handler,
        }));
        self.methods.push(desc);
        self
    }

    pub fn field(
        mut self,
        name: impl Into<String>,
        sig: impl Into<String>,
        getter: FieldGetFn,
        setter: Option<FieldSetFn>,
    ) -> Self {
        let desc: &'static FieldDesc = Box::leak(Box::new(FieldDesc {
            class_name: self.name.clone(),
            name: name.into(),
            sig: sig.into(),
            is_static: false,
            getter,
            setter,
        }));
        self.fields.push(desc);
        self
    }

    pub fn static_field(
        mut self,
        name: impl Into<String>,
        sig: impl Into<String>,
        getter: FieldGetFn,
        setter: Option<FieldSetFn>,
    ) -> Self {
        let desc: &'static FieldDesc = Box::leak(Box::new(FieldDesc {
            class_name: self.name.clone(),
            name: name.into(),
            sig: sig.into(),
            is_static: true,
            getter,
            setter,
        }));
        self.fields.push(desc);
        self
    }

    pub fn build(self) -> &'static ClassDesc {
        Box::leak(Box::new(ClassDesc {
            name: self.name,
            super_class: self.super_class,
            interfaces: self.interfaces,
            methods: self.methods,
            fields: self.fields,
        }))
    }
}

/// Registered native method entry (populated by `JNIEnv::RegisterNatives`).
#[derive(Debug, Clone)]
pub struct NativeMethodEntry {
    pub class_name: String,
    pub name: String,
    pub sig: String,
    pub fn_ptr: usize,
}

// ---------------------------------------------------------------------------
// Host Config & Callbacks (matching include/jni_fake.h)
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Copy, Clone)]
pub struct JniFakeConfigRaw {
    pub package_name: *const c_char,
    pub data_dir: *const c_char,
    pub cache_dir: *const c_char,
    pub external_files_dir: *const c_char,
    pub apk_path: *const c_char,
    pub webview_socket_path: *const c_char,
    pub display_width: i32,
    pub display_height: i32,
    pub display_dpi: i32,
    pub refresh_rate: f32,
}

#[derive(Debug, Clone)]
pub struct RuntimeConfig {
    pub package_name: String,
    pub data_dir: String,
    pub cache_dir: String,
    pub external_files_dir: String,
    pub apk_path: String,
    pub webview_socket_path: String,
    pub display_width: i32,
    pub display_height: i32,
    pub display_dpi: i32,
    pub refresh_rate: f32,
}

impl Default for RuntimeConfig {
    fn default() -> Self {
        Self {
            package_name: "tw.sonet.princessconnect".to_string(),
            data_dir: "/tmp/jni_fake/files".to_string(),
            cache_dir: "/tmp/jni_fake/cache".to_string(),
            external_files_dir: "/tmp/jni_fake/ext".to_string(),
            apk_path: "/opt/app.xapk".to_string(),
            webview_socket_path: "/tmp/snx_webview.sock".to_string(),
            display_width: 1440,
            display_height: 810,
            display_dpi: 320,
            refresh_rate: 60.0,
        }
    }
}

impl RuntimeConfig {
    /// # Safety
    /// Caller must ensure any non-null C string pointers in `raw` are valid NUL-terminated strings.
    pub unsafe fn from_raw(raw: *const JniFakeConfigRaw) -> Self {
        let mut cfg = Self::default();
        if raw.is_null() {
            return cfg;
        }
        let r = &*raw;
        let read_str = |p: *const c_char| -> Option<String> {
            if p.is_null() {
                None
            } else {
                Some(CStr::from_ptr(p).to_string_lossy().into_owned())
            }
        };
        if let Some(s) = read_str(r.package_name) {
            cfg.package_name = s;
        }
        if let Some(s) = read_str(r.data_dir) {
            cfg.data_dir = s;
        }
        if let Some(s) = read_str(r.cache_dir) {
            cfg.cache_dir = s;
        }
        if let Some(s) = read_str(r.external_files_dir) {
            cfg.external_files_dir = s;
        }
        if let Some(s) = read_str(r.apk_path) {
            cfg.apk_path = s;
        }
        if let Some(s) = read_str(r.webview_socket_path) {
            cfg.webview_socket_path = s;
        }
        if r.display_width > 0 {
            cfg.display_width = r.display_width;
        }
        if r.display_height > 0 {
            cfg.display_height = r.display_height;
        }
        if r.display_dpi > 0 {
            cfg.display_dpi = r.display_dpi;
        }
        if r.refresh_rate > 0.0 {
            cfg.refresh_rate = r.refresh_rate;
        }
        cfg
    }
}

#[repr(C)]
#[derive(Copy, Clone, Default)]
pub struct JniFakeCallbacks {
    pub load_library: Option<extern "C" fn(*const c_char) -> bool>,
    pub invoke_guest_native: Option<
        extern "C" fn(
            fn_ptr: *mut c_void,
            env: *mut c_void,
            this_or_class: *mut c_void,
            signature: *const c_char,
            args: *const jvalue,
            argc: c_int,
            ret_out: *mut jvalue,
        ) -> i32,
    >,
    pub soft_input_show: Option<extern "C" fn(*const c_char, i32, bool)>,
    pub soft_input_hide: Option<extern "C" fn()>,
    pub log_message: Option<extern "C" fn(i32, *const c_char, *const c_char)>,
    pub mc_create: Option<extern "C" fn(*const c_char) -> *mut c_void>,
    pub mc_configure: Option<extern "C" fn(*mut c_void, i32, i32) -> i32>,
    pub mc_queue_input: Option<extern "C" fn(*mut c_void, *const u8, usize, i64, i32) -> i32>,
    pub mc_dequeue_output: Option<
        extern "C" fn(
            *mut c_void,
            *mut *mut u8,
            *mut i32,
            *mut i32,
            *mut i32,
            *mut i32,
            *mut i64,
        ) -> i32,
    >,
    pub mc_release_frame: Option<extern "C" fn(*mut c_void, i32)>,
    pub mc_destroy: Option<extern "C" fn(*mut c_void)>,
    pub read_asset: Option<extern "C" fn(*const c_char, *mut usize) -> *mut u8>,
    pub free_asset: Option<extern "C" fn(*mut u8)>,
}

/// Shared key-value store for static mutable fields or singleton handles.
pub type SingletonMap = RwLock<BTreeMap<String, JHandle>>;
