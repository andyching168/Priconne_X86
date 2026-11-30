//! Android OS/System, Audio, SSL/TrustManager, Uri, and core `java/lang/*` + `java/util/*` classes.

use alloc::boxed::Box;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;

use crate::pal;
use crate::sync::Mutex;

use crate::android::context::InputStreamState;
use crate::registry::ClassRegistry;
use crate::types::*;

/// Backing state for `android/os/Handler`.
#[derive(Debug, Clone, Default)]
pub struct HandlerState {
    pub looper: JHandle,
    pub callback: JHandle,
}

/// Backing state for `android/os/Message`.
#[derive(Debug, Clone, Default)]
pub struct MessageState {
    pub what: i32,
    pub target: JHandle,
}

/// Backing state for `java/security/cert/Certificate` & `X509Certificate`.
#[derive(Debug, Clone)]
pub struct CertState {
    pub der: Vec<u8>,
}

/// Backing state for `java/lang/StringBuilder`.
#[derive(Debug, Clone, Default)]
pub struct StringBuilderState {
    pub buf: String,
}

/// Backing state for boxed `java/lang/Integer`.
#[derive(Debug, Clone, Copy, Default)]
pub struct BoxedInt(pub i32);

/// Backing state for boxed `java/lang/Double`.
#[derive(Debug, Clone, Copy, Default)]
pub struct BoxedDouble(pub f64);

/// Backing state for boxed `java/lang/Long`.
#[derive(Debug, Clone, Copy, Default)]
pub struct BoxedLong(pub i64);

/// Backing state for boxed `java/lang/Boolean`.
#[derive(Debug, Clone, Copy, Default)]
pub struct BoxedBool(pub bool);

/// Backing state for `java/util/Scanner`.
#[derive(Debug, Clone, Default)]
pub struct ScannerState {
    pub content: String,
    pub delimiter: String,
    pub pos: usize,
}

/// Percent-encode a string following Android `android.net.Uri.encode(String)`.
/// Unreserved characters (`A-Z`, `a-z`, `0-9`, `_`, `-`, `!`, `.`, `~`, `'`, `(`, `)`, `*`) are kept as-is.
pub fn uri_encode(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for &b in input.as_bytes() {
        let keep = b.is_ascii_alphanumeric()
            || matches!(b, b'_' | b'-' | b'!' | b'.' | b'~' | b'\'' | b'(' | b')' | b'*');
        if keep {
            out.push(b as char);
        } else {
            const HEX: &[u8; 16] = b"0123456789ABCDEF";
            out.push('%');
            out.push(HEX[(b >> 4) as usize] as char);
            out.push(HEX[(b & 0x0f) as usize] as char);
        }
    }
    out
}

/// Percent-decode a string following Android `android.net.Uri.decode(String)`.
pub fn uri_decode(input: &str) -> String {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' && i + 2 < bytes.len() {
            if let (Some(hi), Some(lo)) = (hex_val(bytes[i + 1]), hex_val(bytes[i + 2])) {
                out.push((hi << 4) | lo);
                i += 3;
                continue;
            }
        }
        out.push(bytes[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

fn hex_val(b: u8) -> Option<u8> {
    match b {
        b'0'..=b'9' => Some(b - b'0'),
        b'a'..=b'f' => Some(b - b'a' + 10),
        b'A'..=b'F' => Some(b - b'A' + 10),
        _ => None,
    }
}

/// Minimal pure-Rust base64 decoder for PEM certificates.
fn base64_decode(input: &str) -> Vec<u8> {
    let mut out = Vec::with_capacity(input.len() * 3 / 4);
    let mut buf: u32 = 0;
    let mut bits: u8 = 0;
    for b in input.bytes() {
        let val = match b {
            b'A'..=b'Z' => b - b'A',
            b'a'..=b'z' => b - b'a' + 26,
            b'0'..=b'9' => b - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            b'=' => break,
            _ => continue,
        };
        buf = (buf << 6) | (val as u32);
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((buf >> bits) as u8);
        }
    }
    out
}

/// Parse all PEM `CERTIFICATE` blocks from system CA bundle into DER byte vectors.
fn load_system_ca_certs() -> Vec<Vec<u8>> {
    const CA_PATHS: &[&str] = &[
        "/switch/priconne/ca-bundle.crt",
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
    ];
    let contents = CA_PATHS
        .iter()
        .find_map(|p| pal::fs_read_to_string(p));
    let Some(pem) = contents else {
        return Vec::new();
    };
    let mut certs = Vec::new();
    let mut in_cert = false;
    let mut b64 = String::new();
    for line in pem.lines() {
        let trimmed = line.trim();
        if trimmed == "-----BEGIN CERTIFICATE-----" {
            in_cert = true;
            b64.clear();
        } else if trimmed == "-----END CERTIFICATE-----" {
            if in_cert {
                let der = base64_decode(&b64);
                if !der.is_empty() {
                    certs.push(der);
                }
            }
            in_cert = false;
            b64.clear();
        } else if in_cert {
            b64.push_str(trimmed);
        }
    }
    certs
}

pub fn register_classes(reg: &mut ClassRegistry) {
    // 1. android/os/Build
    reg.register(
        ClassBuilder::new("android/os/Build")
            .static_field(
                "MANUFACTURER",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("Generic"))),
                None,
            )
            .static_field(
                "MODEL",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("Linux-x86_64"))),
                None,
            )
            .static_field(
                "DEVICE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("generic_x86_64"))),
                None,
            )
            .static_field(
                "BRAND",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("Android"))),
                None,
            )
            .static_field(
                "ID",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("AP4A.250105.002"))),
                None,
            )
            .static_field(
                "SUPPORTED_ABIS",
                "[Ljava/lang/String;",
                |rt, _| {
                    let abi = rt.new_string("arm64-v8a");
                    Ok(JniRet::Object(
                        rt.new_object_array("java/lang/String", vec![abi]),
                    ))
                },
                None,
            )
            .build(),
    );

    // 2. android/os/Build$VERSION
    reg.register(
        ClassBuilder::new("android/os/Build$VERSION")
            .static_field("SDK_INT", "I", |_, _| Ok(JniRet::Int(35)), None)
            .static_field(
                "RELEASE",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("15"))),
                None,
            )
            .static_field(
                "INCREMENTAL",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("1"))),
                None,
            )
            .build(),
    );

    // 3. java/util/Locale
    reg.register(
        ClassBuilder::new("java/util/Locale")
            .static_method("getDefault", "()Ljava/util/Locale;", |rt, _, _| {
                let h = rt.get_or_init_singleton("java/util/Locale:default", |r| {
                    r.new_empty_instance("java/util/Locale")
                });
                Ok(JniRet::Object(h))
            })
            .method("getCountry", "()Ljava/lang/String;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_string("TW")))
            })
            .method("getLanguage", "()Ljava/lang/String;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_string("zh")))
            })
            .method("toLanguageTag", "()Ljava/lang/String;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_string("zh-TW")))
            })
            .build(),
    );

    // 4. android/os/LocaleList
    reg.register(
        ClassBuilder::new("android/os/LocaleList")
            .method("get", "(I)Ljava/util/Locale;", |rt, _, _| {
                let h = rt.get_or_init_singleton("java/util/Locale:default", |r| {
                    r.new_empty_instance("java/util/Locale")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 5. android/media/AudioManager
    reg.register(
        ClassBuilder::new("android/media/AudioManager")
            .static_field("GET_DEVICES_OUTPUTS", "I", |_, _| Ok(JniRet::Int(2)), None)
            .static_field(
                "PROPERTY_OUTPUT_FRAMES_PER_BUFFER",
                "Ljava/lang/String;",
                |rt, _| {
                    Ok(JniRet::Object(
                        rt.new_string("android.media.property.OUTPUT_FRAMES_PER_BUFFER"),
                    ))
                },
                None,
            )
            .static_field(
                "PROPERTY_OUTPUT_SAMPLE_RATE",
                "Ljava/lang/String;",
                |rt, _| {
                    Ok(JniRet::Object(
                        rt.new_string("android.media.property.OUTPUT_SAMPLE_RATE"),
                    ))
                },
                None,
            )
            .static_field("STREAM_MUSIC", "I", |_, _| Ok(JniRet::Int(3)), None)
            .method("getDevices", "(I)[Landroid/media/AudioDeviceInfo;", |rt, _, _| {
                Ok(JniRet::Object(
                    rt.new_object_array("android/media/AudioDeviceInfo", Vec::new()),
                ))
            })
            .method("getProperty", "(Ljava/lang/String;)Ljava/lang/String;", |rt, _, args| {
                let key = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let val = match key.as_str() {
                    "android.media.property.OUTPUT_SAMPLE_RATE" => Some("48000"),
                    "android.media.property.OUTPUT_FRAMES_PER_BUFFER" => Some("256"),
                    _ => None,
                };
                match val {
                    Some(v) => Ok(JniRet::Object(rt.new_string(v))),
                    None => Ok(JniRet::Object(NULL_HANDLE)),
                }
            })
            .method("getStreamVolume", "(I)I", |_, _, _| Ok(JniRet::Int(10)))
            .method("getStreamMaxVolume", "(I)I", |_, _, _| Ok(JniRet::Int(15)))
            .build(),
    );

    // 6. android/media/AudioDeviceInfo
    reg.register(
        ClassBuilder::new("android/media/AudioDeviceInfo")
            .static_field("TYPE_BLUETOOTH_A2DP", "I", |_, _| Ok(JniRet::Int(8)), None)
            .method("getType", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .build(),
    );

    // 7. android/os/PowerManager
    reg.register(
        ClassBuilder::new("android/os/PowerManager")
            .method("isSustainedPerformanceModeSupported", "()Z", |_, _, _| {
                Ok(JniRet::Bool(false))
            })
            .build(),
    );

    // 8. android/os/Looper
    reg.register(
        ClassBuilder::new("android/os/Looper")
            .static_method("getMainLooper", "()Landroid/os/Looper;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/os/Looper:main", |r| {
                    r.new_empty_instance("android/os/Looper")
                });
                Ok(JniRet::Object(h))
            })
            .method("quit", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 9. android/os/Handler
    reg.register(
        ClassBuilder::new("android/os/Handler")
            .method("<init>", "(Landroid/os/Looper;)V", |rt, this, args| {
                let looper = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                let looper_ref = if looper != NULL_HANDLE {
                    rt.objects.new_global_ref(looper)
                } else {
                    NULL_HANDLE
                };
                let _ = rt.objects.with_object_mut(this, |obj| {
                    *obj = JObjectData::Instance {
                        class_name: "android/os/Handler".to_string(),
                        state: Arc::new(Mutex::new(Box::new(HandlerState {
                            looper: looper_ref,
                            callback: NULL_HANDLE,
                        }))),
                    };
                });
                Ok(JniRet::Void)
            })
            .method(
                "<init>",
                "(Landroid/os/Looper;Landroid/os/Handler$Callback;)V",
                |rt, this, args| {
                    let looper = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let cb = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let looper_ref = if looper != NULL_HANDLE {
                        rt.objects.new_global_ref(looper)
                    } else {
                        NULL_HANDLE
                    };
                    let cb_ref = if cb != NULL_HANDLE {
                        rt.objects.new_global_ref(cb)
                    } else {
                        NULL_HANDLE
                    };
                    let _ = rt.objects.with_object_mut(this, |obj| {
                        *obj = JObjectData::Instance {
                            class_name: "android/os/Handler".to_string(),
                            state: Arc::new(Mutex::new(Box::new(
                                HandlerState {
                                    looper: looper_ref,
                                    callback: cb_ref,
                                },
                            ))),
                        };
                    });
                    Ok(JniRet::Void)
                },
            )
            .method("post", "(Ljava/lang/Runnable;)Z", |rt, _, args| {
                let runnable = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                crate::unity::enqueue_runnable(rt, runnable);
                Ok(JniRet::Bool(true))
            })
            .method("postDelayed", "(Ljava/lang/Runnable;J)Z", |rt, _, args| {
                let runnable = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                crate::unity::enqueue_runnable(rt, runnable);
                Ok(JniRet::Bool(true))
            })
            .method("obtainMessage", "(I)Landroid/os/Message;", |rt, this, args| {
                let what = args.first().map(|a| a.as_int()).unwrap_or(0);
                let msg = rt.new_instance(
                    "android/os/Message",
                    MessageState { what, target: this },
                );
                Ok(JniRet::Object(msg))
            })
            .method("getLooper", "()Landroid/os/Looper;", |rt, this, _| {
                let looper = rt
                    .with_instance::<HandlerState, _>(this, |s| s.looper)
                    .filter(|&h| h != NULL_HANDLE)
                    .unwrap_or_else(|| {
                        rt.get_or_init_singleton("android/os/Looper:main", |r| {
                            r.new_empty_instance("android/os/Looper")
                        })
                    });
                Ok(JniRet::Object(looper))
            })
            .build(),
    );

    // 10. android/os/HandlerThread
    reg.register(
        ClassBuilder::new("android/os/HandlerThread")
            .super_class("java/lang/Thread")
            .method("<init>", "(Ljava/lang/String;)V", |_, _, _| Ok(JniRet::Void))
            .method("getLooper", "()Landroid/os/Looper;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/os/Looper:main", |r| {
                    r.new_empty_instance("android/os/Looper")
                });
                Ok(JniRet::Object(h))
            })
            .build(),
    );

    // 11. android/os/Handler$Callback
    reg.register(
        ClassBuilder::new("android/os/Handler$Callback")
            .method("handleMessage", "(Landroid/os/Message;)Z", |_, _, _| {
                Ok(JniRet::Bool(false))
            })
            .build(),
    );

    // 12. android/os/Message
    reg.register(
        ClassBuilder::new("android/os/Message")
            .field(
                "what",
                "I",
                |rt, this| {
                    let w = rt
                        .with_instance::<MessageState, _>(this, |s| s.what)
                        .unwrap_or(0);
                    Ok(JniRet::Int(w))
                },
                Some(|rt, this, val| {
                    let _ = rt.with_instance::<MessageState, _>(this, |s| s.what = val.as_int());
                    Ok(())
                }),
            )
            .method("sendToTarget", "()V", |rt, this, _| {
                let target = rt
                    .with_instance::<MessageState, _>(this, |s| s.target)
                    .unwrap_or(NULL_HANDLE);
                let cb = rt
                    .with_instance::<HandlerState, _>(target, |h| h.callback)
                    .unwrap_or(NULL_HANDLE);
                if cb != NULL_HANDLE {
                    crate::unity::post_handler_message(rt, cb, this);
                }
                Ok(JniRet::Void)
            })
            .method("getTarget", "()Landroid/os/Handler;", |rt, this, _| {
                let target = rt
                    .with_instance::<MessageState, _>(this, |s| s.target)
                    .unwrap_or(NULL_HANDLE);
                Ok(JniRet::Object(target))
            })
            .build(),
    );

    // 13. android/os/Process
    reg.register(
        ClassBuilder::new("android/os/Process")
            .static_method("setThreadPriority", "(II)V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 14. android/net/Uri
    reg.register(
        ClassBuilder::new("android/net/Uri")
            .static_method("encode", "(Ljava/lang/String;)Ljava/lang/String;", |rt, _, args| {
                let Some(s) = args.first().and_then(|a| rt.get_string(a.as_handle())) else {
                    return Ok(JniRet::Object(NULL_HANDLE));
                };
                Ok(JniRet::Object(rt.new_string(uri_encode(&s))))
            })
            .static_method("decode", "(Ljava/lang/String;)Ljava/lang/String;", |rt, _, args| {
                let Some(s) = args.first().and_then(|a| rt.get_string(a.as_handle())) else {
                    return Ok(JniRet::Object(NULL_HANDLE));
                };
                Ok(JniRet::Object(rt.new_string(uri_decode(&s))))
            })
            .build(),
    );

    // 15. android/provider/Settings$Secure
    reg.register(
        ClassBuilder::new("android/provider/Settings$Secure")
            .static_field(
                "ANDROID_ID",
                "Ljava/lang/String;",
                |rt, _| Ok(JniRet::Object(rt.new_string("android_id"))),
                None,
            )
            .static_method(
                "getString",
                "(Landroid/content/ContentResolver;Ljava/lang/String;)Ljava/lang/String;",
                |rt, _, _| Ok(JniRet::Object(rt.new_string("0123456789abcdef"))),
            )
            .build(),
    );

    // 16. android/util/Log
    reg.register(
        ClassBuilder::new("android/util/Log")
            .static_method(
                "getStackTraceString",
                "(Ljava/lang/Throwable;)Ljava/lang/String;",
                |rt, _, args| {
                    let h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let msg = rt
                        .objects
                        .with_object(h, |obj| match obj {
                            JObjectData::Throwable {
                                class_name,
                                message,
                            } => format!("{class_name}: {message}"),
                            _ => String::new(),
                        })
                        .unwrap_or_default();
                    Ok(JniRet::Object(rt.new_string(msg)))
                },
            )
            .build(),
    );

    // 17. javax/net/ssl/TrustManagerFactory
    reg.register(
        ClassBuilder::new("javax/net/ssl/TrustManagerFactory")
            .static_method("getDefaultAlgorithm", "()Ljava/lang/String;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_string("PKIX")))
            })
            .static_method(
                "getInstance",
                "(Ljava/lang/String;)Ljavax/net/ssl/TrustManagerFactory;",
                |rt, _, _| {
                    let h = rt.new_empty_instance("javax/net/ssl/TrustManagerFactory");
                    Ok(JniRet::Object(h))
                },
            )
            .method("init", "(Ljava/security/KeyStore;)V", |_, _, _| Ok(JniRet::Void))
            .method("getTrustManagers", "()[Ljavax/net/ssl/TrustManager;", |rt, _, _| {
                let tm = rt.new_empty_instance("javax/net/ssl/X509TrustManager");
                let arr = rt.new_object_array("javax/net/ssl/TrustManager", vec![tm]);
                Ok(JniRet::Object(arr))
            })
            .build(),
    );

    // 18. javax/net/ssl/X509TrustManager
    reg.register(
        ClassBuilder::new("javax/net/ssl/X509TrustManager")
            .method(
                "getAcceptedIssuers",
                "()[Ljava/security/cert/X509Certificate;",
                |rt, _, _| {
                    let certs = load_system_ca_certs();
                    let handles: Vec<JHandle> = certs
                        .into_iter()
                        .map(|der| {
                            rt.new_instance("java/security/cert/X509Certificate", CertState { der })
                        })
                        .collect();
                    let arr = rt.new_object_array("java/security/cert/X509Certificate", handles);
                    Ok(JniRet::Object(arr))
                },
            )
            .build(),
    );

    // 19. java/security/cert/Certificate & X509Certificate
    let cert_get_encoded: MethodFn = |rt, this, _| {
        let bytes = rt
            .with_instance::<CertState, _>(this, |c| {
                c.der.iter().map(|&b| b as i8).collect::<Vec<i8>>()
            })
            .unwrap_or_default();
        Ok(JniRet::Object(rt.new_byte_array(bytes)))
    };
    reg.register(
        ClassBuilder::new("java/security/cert/Certificate")
            .method("getEncoded", "()[B", cert_get_encoded)
            .build(),
    );
    reg.register(
        ClassBuilder::new("java/security/cert/X509Certificate")
            .super_class("java/security/cert/Certificate")
            .method("getEncoded", "()[B", cert_get_encoded)
            .build(),
    );

    // 20. java/lang/Object
    reg.register(
        ClassBuilder::new("java/lang/Object")
            .method("getClass", "()Ljava/lang/Class;", |rt, this, _| {
                let cls_name = rt
                    .objects
                    .class_name_of(this)
                    .unwrap_or_else(|| "java/lang/Object".to_string());
                Ok(JniRet::Object(rt.find_class_handle(&cls_name)))
            })
            .method("toString", "()Ljava/lang/String;", |rt, this, _| {
                let s = rt
                    .objects
                    .with_object(this, |obj| match obj {
                        JObjectData::String(s) => s.clone(),
                        JObjectData::Class(c) => format!("class {}", c.replace('/', ".")),
                        JObjectData::Throwable {
                            class_name,
                            message,
                        } => format!("{class_name}: {message}"),
                        other => format!("{}@{this:x}", other.class_name().replace('/', ".")),
                    })
                    .unwrap_or_else(|| format!("java.lang.Object@{this:x}"));
                Ok(JniRet::Object(rt.new_string(s)))
            })
            .method("hashCode", "()I", |rt, this, _| {
                let h = rt
                    .get_string(this)
                    .map(|s| {
                        let mut hash: i32 = 0;
                        for u in s.encode_utf16() {
                            hash = hash.wrapping_mul(31).wrapping_add(u as i32);
                        }
                        hash
                    })
                    .unwrap_or(this as i32);
                Ok(JniRet::Int(h))
            })
            .method("equals", "(Ljava/lang/Object;)Z", |rt, this, args| {
                let other = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                if this == other {
                    return Ok(JniRet::Bool(true));
                }
                if let (Some(a), Some(b)) = (rt.get_string(this), rt.get_string(other)) {
                    return Ok(JniRet::Bool(a == b));
                }
                Ok(JniRet::Bool(false))
            })
            .build(),
    );

    // 21. java/lang/Class
    reg.register(
        ClassBuilder::new("java/lang/Class")
            .method("getClassLoader", "()Ljava/lang/ClassLoader;", |rt, _, _| {
                let h = rt.get_or_init_singleton("java/lang/ClassLoader:system", |r| {
                    r.new_empty_instance("java/lang/ClassLoader")
                });
                Ok(JniRet::Object(h))
            })
            .static_method(
                "forName",
                "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;",
                |rt, _, args| {
                    let name = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_else(|| "java/lang/Object".to_string());
                    Ok(JniRet::Object(rt.find_class_handle(&name)))
                },
            )
            .static_method("forName", "(Ljava/lang/String;)Ljava/lang/Class;", |rt, _, args| {
                let name = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_else(|| "java/lang/Object".to_string());
                Ok(JniRet::Object(rt.find_class_handle(&name)))
            })
            .method("getName", "()Ljava/lang/String;", |rt, this, _| {
                let name = rt
                    .objects
                    .with_object(this, |obj| match obj {
                        JObjectData::Class(c) => c.replace('/', "."),
                        _ => "java.lang.Object".to_string(),
                    })
                    .unwrap_or_else(|| "java.lang.Object".to_string());
                Ok(JniRet::Object(rt.new_string(name)))
            })
            .build(),
    );

    // 22. java/lang/ClassLoader
    reg.register(
        ClassBuilder::new("java/lang/ClassLoader")
            .method("findLibrary", "(Ljava/lang/String;)Ljava/lang/String;", |rt, _, args| {
                let name = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                if name.is_empty() {
                    return Ok(JniRet::Object(NULL_HANDLE));
                }
                let fname = if name.starts_with("lib") && name.ends_with(".so") {
                    name.clone()
                } else {
                    format!("lib{name}.so")
                };
                if let Some(lib_dir) = pal::env_var("JNI_FAKE_LIB_DIR") {
                    let cand = pal::path_join(&lib_dir, &fname);
                    if pal::fs_is_file(&cand) {
                        return Ok(JniRet::Object(rt.new_string(cand)));
                    }
                }
                let apk_path = rt.config().apk_path;
                if let Some(app_dir) = pal::path_parent(&apk_path) {
                    for sub in ["lib/arm64", "lib/arm64-v8a", "lib/arm"] {
                        let cand = pal::path_join(&pal::path_join(app_dir, sub), &fname);
                        if pal::fs_is_file(&cand) {
                            return Ok(JniRet::Object(rt.new_string(cand)));
                        }
                    }
                }
                Ok(JniRet::Object(NULL_HANDLE))
            })
            .build(),
    );

    // 23. java/lang/String
    reg.register(
        ClassBuilder::new("java/lang/String")
            .method("<init>", "([BLjava/lang/String;)V", |rt, this, args| {
                let arr_h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                let decoded = rt
                    .objects
                    .with_object(arr_h, |obj| match obj {
                        JObjectData::ByteArray(b) => {
                            let u8s: Vec<u8> = b.iter().map(|&x| x as u8).collect();
                            String::from_utf8_lossy(&u8s).into_owned()
                        }
                        _ => String::new(),
                    })
                    .unwrap_or_default();
                let _ = rt.objects.with_object_mut(this, |obj| {
                    *obj = JObjectData::String(decoded);
                });
                Ok(JniRet::Void)
            })
            .method("equals", "(Ljava/lang/Object;)Z", |rt, this, args| {
                let other = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                if this == other {
                    return Ok(JniRet::Bool(true));
                }
                let eq = match (rt.get_string(this), rt.get_string(other)) {
                    (Some(a), Some(b)) => a == b,
                    _ => false,
                };
                Ok(JniRet::Bool(eq))
            })
            .method("length", "()I", |rt, this, _| {
                let len = rt
                    .get_string(this)
                    .map(|s| s.encode_utf16().count() as i32)
                    .unwrap_or(0);
                Ok(JniRet::Int(len))
            })
            .method("getBytes", "(Ljava/lang/String;)[B", |rt, this, _| {
                let bytes: Vec<i8> = rt
                    .get_string(this)
                    .map(|s| s.into_bytes().into_iter().map(|b| b as i8).collect())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_byte_array(bytes)))
            })
            .method("getBytes", "()[B", |rt, this, _| {
                let bytes: Vec<i8> = rt
                    .get_string(this)
                    .map(|s| s.into_bytes().into_iter().map(|b| b as i8).collect())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_byte_array(bytes)))
            })
            .build(),
    );

    // 24. java/lang/StringBuilder
    reg.register(
        ClassBuilder::new("java/lang/StringBuilder")
            .method("<init>", "()V", |rt, this, _| {
                let _ = rt.objects.with_object_mut(this, |obj| {
                    *obj = JObjectData::Instance {
                        class_name: "java/lang/StringBuilder".to_string(),
                        state: Arc::new(Mutex::new(Box::new(
                            StringBuilderState::default(),
                        ))),
                    };
                });
                Ok(JniRet::Void)
            })
            .method(
                "append",
                "(Ljava/lang/String;)Ljava/lang/StringBuilder;",
                |rt, this, args| {
                    let s = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_else(|| "null".to_string());
                    let _ = rt.with_instance::<StringBuilderState, _>(this, |sb| {
                        sb.buf.push_str(&s);
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method("toString", "()Ljava/lang/String;", |rt, this, _| {
                let s = rt
                    .with_instance::<StringBuilderState, _>(this, |sb| sb.buf.clone())
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_string(s)))
            })
            .build(),
    );

    // 25. java/lang/Integer
    reg.register(
        ClassBuilder::new("java/lang/Integer")
            .static_method("parseInt", "(Ljava/lang/String;)I", |rt, _, args| {
                let v = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .and_then(|s| s.trim().parse::<i32>().ok())
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("intValue", "()I", |rt, this, _| {
                let v = rt.with_instance::<BoxedInt, _>(this, |b| b.0).unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .build(),
    );

    // 26. java/lang/Double
    reg.register(
        ClassBuilder::new("java/lang/Double")
            .method("doubleValue", "()D", |rt, this, _| {
                let v = rt
                    .with_instance::<BoxedDouble, _>(this, |b| b.0)
                    .unwrap_or(0.0);
                Ok(JniRet::Double(v))
            })
            .build(),
    );

    // 27. java/lang/Long
    reg.register(
        ClassBuilder::new("java/lang/Long")
            .method("longValue", "()J", |rt, this, _| {
                let v = rt.with_instance::<BoxedLong, _>(this, |b| b.0).unwrap_or(0);
                Ok(JniRet::Long(v))
            })
            .build(),
    );

    // 28. java/lang/Boolean
    reg.register(
        ClassBuilder::new("java/lang/Boolean")
            .method("<init>", "(Z)V", |rt, this, args| {
                let v = args.first().map(|a| a.as_bool()).unwrap_or(false);
                let _ = rt.objects.with_object_mut(this, |obj| {
                    *obj = JObjectData::Instance {
                        class_name: "java/lang/Boolean".to_string(),
                        state: Arc::new(Mutex::new(Box::new(BoxedBool(v)))),
                    };
                });
                Ok(JniRet::Void)
            })
            .method("booleanValue", "()Z", |rt, this, _| {
                let v = rt
                    .with_instance::<BoxedBool, _>(this, |b| b.0)
                    .unwrap_or(false);
                Ok(JniRet::Bool(v))
            })
            .build(),
    );

    // 29. java/lang/Thread
    reg.register(
        ClassBuilder::new("java/lang/Thread")
            .method("start", "()V", |_, _, _| Ok(JniRet::Void))
            .method("isAlive", "()Z", |_, _, _| Ok(JniRet::Bool(false)))
            .method("join", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 30. java/lang/Runnable
    reg.register(
        ClassBuilder::new("java/lang/Runnable")
            .method("run", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 31. java/lang/System
    reg.register(
        ClassBuilder::new("java/lang/System")
            .static_method("identityHashCode", "(Ljava/lang/Object;)I", |_, _, args| {
                let h = args.first().map(|a| a.as_handle()).unwrap_or(0);
                Ok(JniRet::Int(h as i32))
            })
            .static_method("currentTimeMillis", "()J", |_, _, _| {
                Ok(JniRet::Long(pal::unix_time_millis()))
            })
            // Android's nanoTime is CLOCK_MONOTONIC, not wall time: Unity subtracts native monotonic readings from it
            .static_method("nanoTime", "()J", |_, _, _| {
                Ok(JniRet::Long(pal::monotonic_nanos() as i64))
            })
            .static_method("loadLibrary", "(Ljava/lang/String;)V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 32. java/lang/Throwable
    reg.register(
        ClassBuilder::new("java/lang/Throwable")
            .method("toString", "()Ljava/lang/String;", |rt, this, _| {
                let s = rt
                    .objects
                    .with_object(this, |obj| match obj {
                        JObjectData::Throwable {
                            class_name,
                            message,
                        } => {
                            if message.is_empty() {
                                class_name.replace('/', ".")
                            } else {
                                format!("{}: {message}", class_name.replace('/', "."))
                            }
                        }
                        _ => "java.lang.Throwable".to_string(),
                    })
                    .unwrap_or_else(|| "java.lang.Throwable".to_string());
                Ok(JniRet::Object(rt.new_string(s)))
            })
            .method("getMessage", "()Ljava/lang/String;", |rt, this, _| {
                let msg = rt
                    .objects
                    .with_object(this, |obj| match obj {
                        JObjectData::Throwable { message, .. } => Some(message.clone()),
                        _ => None,
                    })
                    .flatten();
                match msg {
                    Some(m) => Ok(JniRet::Object(rt.new_string(m))),
                    None => Ok(JniRet::Object(NULL_HANDLE)),
                }
            })
            .build(),
    );

    // 33. java/util/Scanner
    reg.register(
        ClassBuilder::new("java/util/Scanner")
            .method(
                "<init>",
                "(Ljava/io/InputStream;Ljava/lang/String;)V",
                |rt, this, args| {
                    let is_h = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let content = rt
                        .with_instance::<InputStreamState, _>(is_h, |s| {
                            String::from_utf8_lossy(&s.data[s.pos..]).into_owned()
                        })
                        .unwrap_or_default();
                    let _ = rt.objects.with_object_mut(this, |obj| {
                        *obj = JObjectData::Instance {
                            class_name: "java/util/Scanner".to_string(),
                            state: Arc::new(Mutex::new(Box::new(
                                ScannerState {
                                    content,
                                    delimiter: String::new(),
                                    pos: 0,
                                },
                            ))),
                        };
                    });
                    Ok(JniRet::Void)
                },
            )
            .method(
                "useDelimiter",
                "(Ljava/lang/String;)Ljava/util/Scanner;",
                |rt, this, args| {
                    let delim = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let _ = rt.with_instance::<ScannerState, _>(this, |s| {
                        s.delimiter = delim;
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method("next", "()Ljava/lang/String;", |rt, this, _| {
                let token = rt
                    .with_instance::<ScannerState, _>(this, |s| {
                        if s.pos >= s.content.len() {
                            return String::new();
                        }
                        let rest = &s.content[s.pos..];
                        if s.delimiter == "\\A" {
                            s.pos = s.content.len();
                            rest.to_string()
                        } else if s.delimiter.is_empty() {
                            let trimmed = rest.trim_start();
                            let skip = rest.len() - trimmed.len();
                            let end = trimmed
                                .find(char::is_whitespace)
                                .unwrap_or(trimmed.len());
                            s.pos += skip + end;
                            trimmed[..end].to_string()
                        } else if let Some(idx) = rest.find(&s.delimiter) {
                            let tok = rest[..idx].to_string();
                            s.pos += idx + s.delimiter.len();
                            tok
                        } else {
                            s.pos = s.content.len();
                            rest.to_string()
                        }
                    })
                    .unwrap_or_default();
                Ok(JniRet::Object(rt.new_string(token)))
            })
            .build(),
    );
}
