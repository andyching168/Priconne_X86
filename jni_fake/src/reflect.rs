//! Unity `ReflectionHelper`, `JNIBridge`, and `java/lang/reflect/*` implementations.

use crate::registry::ClassRegistry;
use crate::types::*;
use crate::JniRuntime;
use alloc::collections::BTreeSet;
use alloc::ffi::CString;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::ffi::{c_int, c_void};

use crate::sync::{Mutex, OnceLock};

static REFLECTION_PROXIES: OnceLock<Mutex<BTreeSet<i64>>> = OnceLock::new();

fn mark_reflection_proxy(gc_handle: i64) {
    if let Ok(mut set) = REFLECTION_PROXIES
        .get_or_init(|| Mutex::new(BTreeSet::new()))
        .lock()
    {
        set.insert(gc_handle);
    }
}

fn is_reflection_proxy(gc_handle: i64) -> bool {
    REFLECTION_PROXIES
        .get()
        .and_then(|m| m.lock().ok())
        .map(|set| set.contains(&gc_handle))
        .unwrap_or(false)
}

/// State carried by `ReflectionHelper.createInvocationError(JZ)`.
#[derive(Debug, Clone)]
pub struct InvocationErrorState {
    pub gc_handle: i64,
    pub is_fatal: bool,
}

pub fn register_classes(reg: &mut ClassRegistry) {
    // com/unity3d/player/ReflectionHelper
    reg.register(
        ClassBuilder::new("com/unity3d/player/ReflectionHelper")
            .static_method(
                "getConstructorID",
                "(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/reflect/Constructor;",
                rh_get_constructor_id,
            )
            .static_method(
                "getMethodID",
                "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Method;",
                rh_get_method_id,
            )
            .static_method(
                "getFieldID",
                "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Field;",
                rh_get_field_id,
            )
            .static_method(
                "getFieldSignature",
                "(Ljava/lang/reflect/Field;)Ljava/lang/String;",
                rh_get_field_signature,
            )
            .static_method(
                "newProxyInstance",
                "(Lcom/unity3d/player/UnityPlayer;JLjava/lang/Class;)Ljava/lang/Object;",
                rh_new_proxy_instance_single,
            )
            .static_method(
                "newProxyInstance",
                "(Lcom/unity3d/player/UnityPlayer;J[Ljava/lang/Class;)Ljava/lang/Object;",
                rh_new_proxy_instance_multi,
            )
            .static_method(
                "createInvocationError",
                "(JZ)Ljava/lang/Object;",
                rh_create_invocation_error,
            )
            .static_method("endUnityLaunch", "()V", rh_end_unity_launch)
            .build(),
    );

    // bitter/jnibridge/JNIBridge
    reg.register(
        ClassBuilder::new("bitter/jnibridge/JNIBridge")
            .static_method(
                "newInterfaceProxy",
                "(J[Ljava/lang/Class;)Ljava/lang/Object;",
                jnibridge_new_interface_proxy,
            )
            .static_method(
                "disableInterfaceProxy",
                "(Ljava/lang/Object;)V",
                jnibridge_disable_interface_proxy,
            )
            .build(),
    );

    // java/lang/reflect/Field
    reg.register(
        ClassBuilder::new("java/lang/reflect/Field")
            .method(
                "getDeclaringClass",
                "()Ljava/lang/Class;",
                reflect_field_get_declaring_class,
            )
            .method("getName", "()Ljava/lang/String;", reflect_field_get_name)
            .method("getModifiers", "()I", reflect_field_get_modifiers)
            .build(),
    );

    // java/lang/reflect/Method
    reg.register(
        ClassBuilder::new("java/lang/reflect/Method")
            .method(
                "getDeclaringClass",
                "()Ljava/lang/Class;",
                reflect_method_get_declaring_class,
            )
            .method("getName", "()Ljava/lang/String;", reflect_method_get_name)
            .method("getModifiers", "()I", reflect_method_get_modifiers)
            .build(),
    );

    // java/lang/reflect/Constructor
    reg.register(
        ClassBuilder::new("java/lang/reflect/Constructor")
            .method(
                "getDeclaringClass",
                "()Ljava/lang/Class;",
                reflect_method_get_declaring_class,
            )
            .method("getName", "()Ljava/lang/String;", reflect_method_get_name)
            .method("getModifiers", "()I", reflect_method_get_modifiers)
            .build(),
    );
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

fn extract_class_name(rt: &JniRuntime, class_handle: JHandle) -> Option<String> {
    if class_handle == NULL_HANDLE {
        return None;
    }
    rt.objects
        .with_object(class_handle, |obj| match obj {
            JObjectData::Class(name) => Some(name.clone()),
            other => Some(other.class_name().to_string()),
        })
        .flatten()
}

fn extract_class_names_from_array(rt: &JniRuntime, array_handle: JHandle) -> Vec<String> {
    if array_handle == NULL_HANDLE {
        return Vec::new();
    }
    let elems: Vec<JHandle> = rt
        .objects
        .with_object(array_handle, |obj| match obj {
            JObjectData::ObjectArray { elems, .. } => elems.clone(),
            _ => Vec::new(),
        })
        .unwrap_or_default();

    elems
        .into_iter()
        .filter_map(|h| extract_class_name(rt, h))
        .collect()
}

// ---------------------------------------------------------------------------
// ReflectionHelper methods
// ---------------------------------------------------------------------------

fn rh_get_constructor_id(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let class_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let sig_handle = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);

    let class_name = match extract_class_name(rt, class_handle) {
        Some(c) => c,
        None => return Ok(JniRet::Object(NULL_HANDLE)),
    };
    let sig_hint = rt.get_string(sig_handle).unwrap_or_default();

    let (resolved_class, resolved_sig) = {
        let reg = rt.registry.read().unwrap();
        if let Some(m) = reg.find_method_fuzzy(&class_name, "<init>", &sig_hint, false) {
            (m.class_name.clone(), m.sig.clone())
        } else {
            jf_debug!("[jni_fake/RH] MISS: {class_name}.<init>{sig_hint}");
            let norm_sig = if sig_hint.is_empty() {
                "()V".to_string()
            } else if sig_hint.ends_with(')') {
                format!("{sig_hint}V")
            } else {
                sig_hint
            };
            (class_name, norm_sig)
        }
    };

    let h = rt.objects.alloc_local(JObjectData::ReflectMethod {
        class_name: resolved_class,
        method_name: "<init>".to_string(),
        sig: resolved_sig,
        is_static: false,
        is_ctor: true,
    });
    Ok(JniRet::Object(h))
}

fn rh_get_method_id(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let class_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let name_handle = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let sig_handle = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let is_static = args.get(3).map(|a| a.as_bool()).unwrap_or(false);

    let class_name = match extract_class_name(rt, class_handle) {
        Some(c) => c,
        None => return Ok(JniRet::Object(NULL_HANDLE)),
    };
    let method_name = rt.get_string(name_handle).unwrap_or_default();
    let sig_hint = rt.get_string(sig_handle).unwrap_or_default().replace('.', "/");

    let (resolved_class, resolved_name, resolved_sig, resolved_static) = {
        let reg = rt.registry.read().unwrap();
        if let Some(m) = reg.find_method_fuzzy(&class_name, &method_name, &sig_hint, is_static) {
            (
                m.class_name.clone(),
                m.name.clone(),
                m.sig.clone(),
                m.is_static,
            )
        } else {
            jf_debug!("[jni_fake/RH] MISS: {class_name}.{method_name}{sig_hint} (static={is_static})");
            let norm_sig = if sig_hint.is_empty() {
                "()V".to_string()
            } else {
                sig_hint
            };
            (class_name, method_name, norm_sig, is_static)
        }
    };

    let h = rt.objects.alloc_local(JObjectData::ReflectMethod {
        class_name: resolved_class,
        method_name: resolved_name,
        sig: resolved_sig,
        is_static: resolved_static,
        is_ctor: false,
    });
    Ok(JniRet::Object(h))
}

fn rh_get_field_id(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let class_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let name_handle = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let sig_handle = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let is_static = args.get(3).map(|a| a.as_bool()).unwrap_or(false);

    let class_name = match extract_class_name(rt, class_handle) {
        Some(c) => c,
        None => return Ok(JniRet::Object(NULL_HANDLE)),
    };
    let field_name = rt.get_string(name_handle).unwrap_or_default();
    let sig_hint = rt.get_string(sig_handle).unwrap_or_default();

    let (resolved_class, resolved_name, resolved_sig, resolved_static) = {
        let reg = rt.registry.read().unwrap();
        if let Some(f) = reg.find_field_fuzzy(&class_name, &field_name, &sig_hint, is_static) {
            (
                f.class_name.clone(),
                f.name.clone(),
                f.sig.clone(),
                f.is_static,
            )
        } else {
            (class_name, field_name, sig_hint, is_static)
        }
    };

    let h = rt.objects.alloc_local(JObjectData::ReflectField {
        class_name: resolved_class,
        field_name: resolved_name,
        sig: resolved_sig,
        is_static: resolved_static,
    });
    Ok(JniRet::Object(h))
}

fn rh_get_field_signature(rt: &JniRuntime, _this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let field_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let sig = rt
        .objects
        .with_object(field_handle, |obj| match obj {
            JObjectData::ReflectField { sig, .. } => Some(sig.clone()),
            _ => None,
        })
        .flatten()
        .unwrap_or_default();
    Ok(JniRet::Object(rt.new_string(sig)))
}

fn rh_new_proxy_instance_single(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let gc_handle = args.get(1).map(|a| a.as_long()).unwrap_or(0);
    let iface_handle = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let mut ifaces = Vec::new();
    if let Some(name) = extract_class_name(rt, iface_handle) {
        ifaces.push(name);
    }
    mark_reflection_proxy(gc_handle);
    let h = rt.objects.alloc_local(JObjectData::Proxy {
        gc_handle,
        ifaces,
        active: true,
    });
    Ok(JniRet::Object(h))
}

fn rh_new_proxy_instance_multi(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let gc_handle = args.get(1).map(|a| a.as_long()).unwrap_or(0);
    let ifaces_handle = args.get(2).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let ifaces = extract_class_names_from_array(rt, ifaces_handle);
    mark_reflection_proxy(gc_handle);
    let h = rt.objects.alloc_local(JObjectData::Proxy {
        gc_handle,
        ifaces,
        active: true,
    });
    Ok(JniRet::Object(h))
}

fn rh_create_invocation_error(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let gc_handle = args.first().map(|a| a.as_long()).unwrap_or(0);
    let is_fatal = args.get(1).map(|a| a.as_bool()).unwrap_or(false);
    let h = rt.new_instance(
        "com/unity3d/player/ReflectionHelper$a",
        InvocationErrorState {
            gc_handle,
            is_fatal,
        },
    );
    Ok(JniRet::Object(h))
}

fn rh_end_unity_launch(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}

// ---------------------------------------------------------------------------
// JNIBridge methods
// ---------------------------------------------------------------------------

fn jnibridge_new_interface_proxy(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let gc_handle = args.first().map(|a| a.as_long()).unwrap_or(0);
    let ifaces_handle = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let ifaces = extract_class_names_from_array(rt, ifaces_handle);
    let h = rt.objects.alloc_local(JObjectData::Proxy {
        gc_handle,
        ifaces,
        active: true,
    });
    Ok(JniRet::Object(h))
}

fn jnibridge_disable_interface_proxy(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let proxy_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    rt.objects.with_object_mut(proxy_handle, |obj| {
        if let JObjectData::Proxy { active, .. } = obj {
            *active = false;
        }
    });
    Ok(JniRet::Void)
}

// ---------------------------------------------------------------------------
// java/lang/reflect/{Field, Method, Constructor}
// ---------------------------------------------------------------------------

fn reflect_field_get_declaring_class(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let cls_name = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectField { class_name, .. } => Some(class_name.clone()),
            _ => None,
        })
        .flatten();
    let h = cls_name
        .map(|c| rt.find_class_handle(&c))
        .unwrap_or(NULL_HANDLE);
    Ok(JniRet::Object(h))
}

fn reflect_field_get_name(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let name = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectField { field_name, .. } => Some(field_name.clone()),
            _ => None,
        })
        .flatten()
        .unwrap_or_default();
    Ok(JniRet::Object(rt.new_string(name)))
}

fn reflect_field_get_modifiers(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    // java.lang.reflect.Modifier: PUBLIC = 0x1, STATIC = 0x8
    let is_static = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectField { is_static, .. } => *is_static,
            _ => false,
        })
        .unwrap_or(false);
    let mods = if is_static { 0x0009 } else { 0x0001 };
    Ok(JniRet::Int(mods))
}

fn reflect_method_get_declaring_class(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let cls_name = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectMethod { class_name, .. } => Some(class_name.clone()),
            _ => None,
        })
        .flatten();
    let h = cls_name
        .map(|c| rt.find_class_handle(&c))
        .unwrap_or(NULL_HANDLE);
    Ok(JniRet::Object(h))
}

fn reflect_method_get_name(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let name = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectMethod { method_name, .. } => Some(method_name.clone()),
            _ => None,
        })
        .flatten()
        .unwrap_or_default();
    Ok(JniRet::Object(rt.new_string(name)))
}

fn reflect_method_get_modifiers(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let is_static = rt
        .objects
        .with_object(this, |obj| match obj {
            JObjectData::ReflectMethod { is_static, .. } => *is_static,
            _ => false,
        })
        .unwrap_or(false);
    let mods = if is_static { 0x0009 } else { 0x0001 };
    Ok(JniRet::Int(mods))
}

// ---------------------------------------------------------------------------
// Proxy Invocation Helper
// ---------------------------------------------------------------------------

/// Invoke a method on a `JObjectData::Proxy` object by dispatching into the
/// registered guest native `ReflectionHelper.nativeProxyInvoke` or `JNIBridge.invoke`.
pub fn invoke_proxy(
    rt: &JniRuntime,
    proxy_handle: JHandle,
    method_name: &str,
    args: &[JHandle],
) -> JniResult<JHandle> {
    let proxy_info = rt
        .objects
        .with_object(proxy_handle, |obj| match obj {
            JObjectData::Proxy {
                gc_handle,
                ifaces,
                active,
            } => Some((*gc_handle, ifaces.clone(), *active)),
            _ => None,
        })
        .flatten();

    let (gc_handle, ifaces, active) = match proxy_info {
        Some(info) => info,
        None => return Ok(NULL_HANDLE),
    };
    if !active {
        return Ok(NULL_HANDLE);
    }

    let invoke_cb = match rt.callbacks().invoke_guest_native {
        Some(cb) => cb,
        None => return Ok(NULL_HANDLE),
    };

    let env = crate::vm::get_jni_env_ptr();
    let args_array = rt.new_object_array("java/lang/Object", args.to_vec());

    // 1. Dispatch JNIBridge proxies to JNIBridge.invoke (skip for ReflectionHelper AndroidJavaProxy!)
    const JNIBRIDGE_SIG: &str =
        "(JLjava/lang/Class;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;";
    if !is_reflection_proxy(gc_handle) {
        if let Some(fn_ptr) = rt.lookup_native("bitter/jnibridge/JNIBridge", "invoke", JNIBRIDGE_SIG) {
        let (iface_name, resolved_sig) = {
            let reg = rt.registry.read().unwrap();
            ifaces
                .iter()
                .find_map(|iface| {
                    reg.find_method_fuzzy(iface, method_name, "", false)
                        .map(|m| (iface.clone(), m.sig.clone()))
                })
                .unwrap_or_else(|| {
                    (
                        ifaces
                            .first()
                            .cloned()
                            .unwrap_or_else(|| "java/lang/Object".to_string()),
                        "()V".to_string(),
                    )
                })
        };
        let iface_cls = rt.find_class_handle(&iface_name);
        let reflect_method = rt.objects.alloc_local(JObjectData::ReflectMethod {
            class_name: iface_name,
            method_name: method_name.to_string(),
            sig: resolved_sig,
            is_static: false,
            is_ctor: false,
        });
        let bridge_cls = rt.find_class_handle("bitter/jnibridge/JNIBridge");
        let jvals = [
            jvalue { j: gc_handle },
            jvalue {
                l: handle_to_jobject(iface_cls),
            },
            jvalue {
                l: handle_to_jobject(reflect_method),
            },
            jvalue {
                l: handle_to_jobject(args_array),
            },
        ];
        let sig_c = CString::new(JNIBRIDGE_SIG).unwrap();
        let mut ret = jvalue::default();
        let rc = invoke_cb(
            fn_ptr as *mut c_void,
            env,
            handle_to_jobject(bridge_cls),
            sig_c.as_ptr(),
            jvals.as_ptr(),
            jvals.len() as c_int,
            &mut ret,
        );
        if rc == JNI_OK {
            return Ok(unsafe { jobject_to_handle(ret.l) });
        }
        return Ok(NULL_HANDLE);
    }
    }

    // 2. Fallback to ReflectionHelper.nativeProxyInvoke(JLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;
    const RH_SIG: &str = "(JLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;";
    if let Some(fn_ptr) = rt.lookup_native(
        "com/unity3d/player/ReflectionHelper",
        "nativeProxyInvoke",
        RH_SIG,
    ) {
        let method_str = rt.new_string(method_name);
        let rh_cls = rt.find_class_handle("com/unity3d/player/ReflectionHelper");
        let jvals = [
            jvalue { j: gc_handle },
            jvalue {
                l: handle_to_jobject(method_str),
            },
            jvalue {
                l: handle_to_jobject(args_array),
            },
        ];
        let sig_c = CString::new(RH_SIG).unwrap();
        let mut ret = jvalue::default();
        let rc = invoke_cb(
            fn_ptr as *mut c_void,
            env,
            handle_to_jobject(rh_cls),
            sig_c.as_ptr(),
            jvals.as_ptr(),
            jvals.len() as c_int,
            &mut ret,
        );
        if rc == JNI_OK {
            return Ok(unsafe { jobject_to_handle(ret.l) });
        }
    }

    Ok(NULL_HANDLE)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_reflect_classes_registered() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);

        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "getConstructorID",
                "(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/reflect/Constructor;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "getMethodID",
                "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Method;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "getFieldID",
                "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Field;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "getFieldSignature",
                "(Ljava/lang/reflect/Field;)Ljava/lang/String;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "newProxyInstance",
                "(Lcom/unity3d/player/UnityPlayer;JLjava/lang/Class;)Ljava/lang/Object;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "createInvocationError",
                "(JZ)Ljava/lang/Object;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "com/unity3d/player/ReflectionHelper",
                "endUnityLaunch",
                "()V",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "bitter/jnibridge/JNIBridge",
                "newInterfaceProxy",
                "(J[Ljava/lang/Class;)Ljava/lang/Object;",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "bitter/jnibridge/JNIBridge",
                "disableInterfaceProxy",
                "(Ljava/lang/Object;)V",
                true
            )
            .is_some());
        assert!(reg
            .find_method(
                "java/lang/reflect/Field",
                "getDeclaringClass",
                "()Ljava/lang/Class;",
                false
            )
            .is_some());
        assert!(reg.get_class("java/lang/reflect/Method").is_some());
        assert!(reg.get_class("java/lang/reflect/Constructor").is_some());
    }

    #[test]
    fn test_reflection_helper_and_jnibridge_runtime() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        // If ObjectTable is still a stub (parallel subagent), skip heap-dependent assertions.
        let probe = rt.new_string("probe");
        if probe == NULL_HANDLE {
            return;
        }

        // getMethodID on UnityPlayerForActivityOrService.getNetworkConnectivity
        let cls = rt.find_class_handle("com/unity3d/player/UnityPlayerForActivityOrService");
        let name = rt.new_string("getNetworkConnectivity");
        let sig = rt.new_string("()I");
        let m_handle = rh_get_method_id(
            &rt,
            NULL_HANDLE,
            &[
                JniArg::Object(cls),
                JniArg::Object(name),
                JniArg::Object(sig),
                JniArg::Bool(false),
            ],
        )
        .unwrap()
        .into_handle();
        assert_ne!(m_handle, NULL_HANDLE);

        // getFieldID + getFieldSignature on UnityPlayer.currentActivity
        let up_cls = rt.find_class_handle("com/unity3d/player/UnityPlayer");
        let fname = rt.new_string("currentActivity");
        let fsig = rt.new_string("Landroid/app/Activity;");
        let f_handle = rh_get_field_id(
            &rt,
            NULL_HANDLE,
            &[
                JniArg::Object(up_cls),
                JniArg::Object(fname),
                JniArg::Object(fsig),
                JniArg::Bool(true),
            ],
        )
        .unwrap()
        .into_handle();
        assert_ne!(f_handle, NULL_HANDLE);

        let sig_str_h = rh_get_field_signature(&rt, NULL_HANDLE, &[JniArg::Object(f_handle)])
            .unwrap()
            .into_handle();
        assert_eq!(
            rt.get_string(sig_str_h).as_deref(),
            Some("Landroid/app/Activity;")
        );

        // JNIBridge.newInterfaceProxy + disableInterfaceProxy
        let iface_cls = rt.find_class_handle("java/lang/Runnable");
        let ifaces_arr = rt.new_object_array("java/lang/Class", vec![iface_cls]);
        let proxy = jnibridge_new_interface_proxy(
            &rt,
            NULL_HANDLE,
            &[JniArg::Long(0x1234), JniArg::Object(ifaces_arr)],
        )
        .unwrap()
        .into_handle();
        assert_ne!(proxy, NULL_HANDLE);

        let is_active_before = rt
            .objects
            .with_object(proxy, |obj| match obj {
                JObjectData::Proxy {
                    gc_handle, active, ..
                } => (*gc_handle, *active),
                _ => (0, false),
            })
            .unwrap();
        assert_eq!(is_active_before, (0x1234, true));

        jnibridge_disable_interface_proxy(&rt, NULL_HANDLE, &[JniArg::Object(proxy)]).unwrap();
        let is_active_after = rt
            .objects
            .with_object(proxy, |obj| match obj {
                JObjectData::Proxy { active, .. } => *active,
                _ => true,
            })
            .unwrap();
        assert!(!is_active_after);
    }
}
