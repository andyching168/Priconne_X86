//! Persistent `android/content/SharedPreferences` & `$Editor` backed by a simple `.kv` file.

use alloc::collections::BTreeMap;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec::Vec;

use crate::pal;
use crate::registry::ClassRegistry;
use crate::sync::Mutex;
use crate::types::*;
use crate::JniRuntime;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PrefValue {
    String(String),
    Int(i32),
    Bool(bool),
}

/// Persistent key-value store for a single SharedPreferences file.
#[derive(Debug)]
pub struct PrefsStore {
    path: String,
    entries: BTreeMap<String, PrefValue>,
}

impl PrefsStore {
    pub fn open(data_dir: &str, name: &str) -> Self {
        let safe_name: String = name
            .chars()
            .map(|c| {
                if c.is_ascii_alphanumeric() || c == '_' || c == '-' || c == '.' {
                    c
                } else {
                    '_'
                }
            })
            .collect();
        let file_name = if safe_name.is_empty() {
            "default.xml".to_string()
        } else {
            format!("{safe_name}.xml")
        };
        // Standard Android layout: <app_data>/shared_prefs/<name>.xml (sibling of <app_data>/files)
        let base_dir = if pal::path_file_name(data_dir) == Some("files") {
            pal::path_parent(data_dir).unwrap_or(data_dir)
        } else {
            data_dir
        };
        let path = pal::path_join(&pal::path_join(base_dir, "shared_prefs"), &file_name);
        let mut store = Self {
            path,
            entries: BTreeMap::new(),
        };
        store.load();
        store
    }

    pub fn load(&mut self) {
        let Some(contents) = pal::fs_read_to_string(&self.path) else {
            return;
        };
        self.entries.clear();
        for line in contents.lines() {
            let trimmed = line.trim();
            if let Some(rest) = trimmed.strip_prefix("<string ") {
                if let Some((key, after_key)) = parse_xml_attr(rest, "name") {
                    if let Some(gt) = after_key.find('>') {
                        let body = &after_key[gt + 1..];
                        if let Some(end) = body.rfind("</string>") {
                            let val = xml_unescape(&body[..end]);
                            self.entries.insert(xml_unescape(&key), PrefValue::String(val));
                        }
                    }
                }
            } else if let Some(rest) = trimmed.strip_prefix("<int ") {
                if let (Some((key, _)), Some((val, _))) = (
                    parse_xml_attr(rest, "name"),
                    parse_xml_attr(rest, "value"),
                ) {
                    if let Ok(v) = val.parse::<i32>() {
                        self.entries.insert(xml_unescape(&key), PrefValue::Int(v));
                    }
                }
            } else if let Some(rest) = trimmed.strip_prefix("<boolean ") {
                if let (Some((key, _)), Some((val, _))) = (
                    parse_xml_attr(rest, "name"),
                    parse_xml_attr(rest, "value"),
                ) {
                    let b = val == "true" || val == "1";
                    self.entries.insert(xml_unescape(&key), PrefValue::Bool(b));
                }
            }
        }
    }

    pub fn save(&self) -> Result<(), ()> {
        if let Some(parent) = pal::path_parent(&self.path) {
            pal::fs_create_dir_all(parent)?;
        }
        let mut keys: Vec<&String> = self.entries.keys().collect();
        keys.sort();
        let mut out = String::from("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n");
        for k in keys {
            let ek = xml_escape(k);
            match &self.entries[k] {
                PrefValue::String(s) => {
                    out.push_str("    <string name=\"");
                    out.push_str(&ek);
                    out.push_str("\">");
                    out.push_str(&xml_escape(s));
                    out.push_str("</string>\n");
                }
                PrefValue::Int(i) => {
                    out.push_str("    <int name=\"");
                    out.push_str(&ek);
                    out.push_str("\" value=\"");
                    out.push_str(&i.to_string());
                    out.push_str("\" />\n");
                }
                PrefValue::Bool(b) => {
                    out.push_str("    <boolean name=\"");
                    out.push_str(&ek);
                    out.push_str("\" value=\"");
                    out.push_str(if *b { "true" } else { "false" });
                    out.push_str("\" />\n");
                }
            }
        }
        out.push_str("</map>\n");
        pal::fs_write(&self.path, out.as_bytes())
    }

    pub fn contains(&self, key: &str) -> bool {
        self.entries.contains_key(key)
    }

    pub fn get_string(&self, key: &str) -> Option<&str> {
        match self.entries.get(key) {
            Some(PrefValue::String(s)) => Some(s.as_str()),
            _ => None,
        }
    }

    pub fn get_int(&self, key: &str) -> Option<i32> {
        match self.entries.get(key) {
            Some(PrefValue::Int(v)) => Some(*v),
            _ => None,
        }
    }

    pub fn get_bool(&self, key: &str) -> Option<bool> {
        match self.entries.get(key) {
            Some(PrefValue::Bool(v)) => Some(*v),
            _ => None,
        }
    }

    pub fn apply_edits(&mut self, edits: &BTreeMap<String, Option<PrefValue>>) -> bool {
        for (k, v) in edits {
            match v {
                Some(val) => {
                    self.entries.insert(k.clone(), val.clone());
                }
                None => {
                    self.entries.remove(k);
                }
            }
        }
        self.save().is_ok()
    }
}

fn parse_xml_attr<'a>(s: &'a str, attr: &str) -> Option<(String, &'a str)> {
    let pat = format!("{attr}=\"");
    let start = s.find(&pat)? + pat.len();
    let rest = &s[start..];
    let end = rest.find('"')?;
    Some((rest[..end].to_string(), &rest[end + 1..]))
}

fn xml_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for ch in s.chars() {
        match ch {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&apos;"),
            '\n' => out.push_str("&#10;"),
            '\r' => out.push_str("&#13;"),
            c => out.push(c),
        }
    }
    out
}

fn xml_unescape(s: &str) -> String {
    s.replace("&#10;", "\n")
        .replace("&#13;", "\r")
        .replace("&quot;", "\"")
        .replace("&apos;", "'")
        .replace("&lt;", "<")
        .replace("&gt;", ">")
        .replace("&amp;", "&")
}

struct SharedPrefsState {
    store: Arc<Mutex<PrefsStore>>,
}

struct EditorState {
    store: Arc<Mutex<PrefsStore>>,
    pending: BTreeMap<String, Option<PrefValue>>,
}

/// Open or retrieve a cached `android/content/SharedPreferences` handle.
pub fn open_shared_preferences(rt: &JniRuntime, name: &str) -> JHandle {
    let key = format!("prefs:{name}");
    rt.get_or_init_singleton(&key, |r| {
        let data_dir = r.config().data_dir;
        let store = Arc::new(Mutex::new(PrefsStore::open(&data_dir, name)));
        r.new_instance("android/content/SharedPreferences", SharedPrefsState { store })
    })
}

pub fn register_classes(reg: &mut ClassRegistry) {
    // 1. android/content/SharedPreferences
    reg.register(
        ClassBuilder::new("android/content/SharedPreferences")
            .method("getAll", "()Ljava/util/Map;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/HashMap")))
            })
            .method("contains", "(Ljava/lang/String;)Z", |rt, this, args| {
                let key = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let found = rt
                    .with_instance::<SharedPrefsState, _>(this, |s| {
                        s.store.lock().map(|st| st.contains(&key)).unwrap_or(false)
                    })
                    .unwrap_or(false);
                Ok(JniRet::Bool(found))
            })
            .method(
                "getString",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                |rt, this, args| {
                    let key = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let def_handle = args.get(1).map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let val = rt
                        .with_instance::<SharedPrefsState, _>(this, |s| {
                            s.store
                                .lock()
                                .ok()
                                .and_then(|st| st.get_string(&key).map(|v| v.to_string()))
                        })
                        .flatten();
                    match val {
                        Some(v) => Ok(JniRet::Object(rt.new_string(v))),
                        None => Ok(JniRet::Object(def_handle)),
                    }
                },
            )
            .method("getInt", "(Ljava/lang/String;I)I", |rt, this, args| {
                let key = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let def_val = args.get(1).map(|a| a.as_int()).unwrap_or(0);
                let val = rt
                    .with_instance::<SharedPrefsState, _>(this, |s| {
                        s.store.lock().ok().and_then(|st| st.get_int(&key))
                    })
                    .flatten()
                    .unwrap_or(def_val);
                Ok(JniRet::Int(val))
            })
            .method("getBoolean", "(Ljava/lang/String;Z)Z", |rt, this, args| {
                let key = args
                    .first()
                    .and_then(|a| rt.get_string(a.as_handle()))
                    .unwrap_or_default();
                let def_val = args.get(1).map(|a| a.as_bool()).unwrap_or(false);
                let val = rt
                    .with_instance::<SharedPrefsState, _>(this, |s| {
                        s.store.lock().ok().and_then(|st| st.get_bool(&key))
                    })
                    .flatten()
                    .unwrap_or(def_val);
                Ok(JniRet::Bool(val))
            })
            .method("edit", "()Landroid/content/SharedPreferences$Editor;", |rt, this, _| {
                let store = rt
                    .with_instance::<SharedPrefsState, _>(this, |s| Arc::clone(&s.store))
                    .unwrap_or_else(|| {
                        let data_dir = rt.config().data_dir;
                        Arc::new(Mutex::new(PrefsStore::open(&data_dir, "default")))
                    });
                let editor = rt.new_instance(
                    "android/content/SharedPreferences$Editor",
                    EditorState {
                        store,
                        pending: BTreeMap::new(),
                    },
                );
                Ok(JniRet::Object(editor))
            })
            .build(),
    );

    // 2. android/content/SharedPreferences$Editor
    reg.register(
        ClassBuilder::new("java/util/Map")
            .method("entrySet", "()Ljava/util/Set;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/Set")))
            })
            .method("keySet", "()Ljava/util/Set;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/Set")))
            })
            .method("size", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("isEmpty", "()Z", |_, _, _| Ok(JniRet::Bool(true)))
            .build(),
    );
    reg.register(
        ClassBuilder::new("java/util/HashMap")
            .interface("java/util/Map")
            .method("entrySet", "()Ljava/util/Set;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/Set")))
            })
            .method("keySet", "()Ljava/util/Set;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/Set")))
            })
            .method("size", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("isEmpty", "()Z", |_, _, _| Ok(JniRet::Bool(true)))
            .build(),
    );
    reg.register(
        ClassBuilder::new("java/util/Set")
            .method("iterator", "()Ljava/util/Iterator;", |rt, _, _| {
                Ok(JniRet::Object(rt.new_empty_instance("java/util/Iterator")))
            })
            .method("size", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("isEmpty", "()Z", |_, _, _| Ok(JniRet::Bool(true)))
            .build(),
    );
    reg.register(
        ClassBuilder::new("java/util/Iterator")
            .method("hasNext", "()Z", |_, _, _| Ok(JniRet::Bool(false)))
            .method("next", "()Ljava/lang/Object;", |_, _, _| {
                Ok(JniRet::Object(NULL_HANDLE))
            })
            .build(),
    );
    reg.register(
        ClassBuilder::new("android/content/SharedPreferences$Editor")
            .method(
                "putString",
                "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;",
                |rt, this, args| {
                    let key = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let val = args.get(1).and_then(|a| rt.get_string(a.as_handle()));
                    let _ = rt.with_instance::<EditorState, _>(this, |e| {
                        e.pending.insert(key, val.map(PrefValue::String));
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method(
                "putInt",
                "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;",
                |rt, this, args| {
                    let key = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let val = args.get(1).map(|a| a.as_int()).unwrap_or(0);
                    let _ = rt.with_instance::<EditorState, _>(this, |e| {
                        e.pending.insert(key, Some(PrefValue::Int(val)));
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method(
                "putBoolean",
                "(Ljava/lang/String;Z)Landroid/content/SharedPreferences$Editor;",
                |rt, this, args| {
                    let key = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let val = args.get(1).map(|a| a.as_bool()).unwrap_or(false);
                    let _ = rt.with_instance::<EditorState, _>(this, |e| {
                        e.pending.insert(key, Some(PrefValue::Bool(val)));
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method(
                "remove",
                "(Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;",
                |rt, this, args| {
                    let key = args
                        .first()
                        .and_then(|a| rt.get_string(a.as_handle()))
                        .unwrap_or_default();
                    let _ = rt.with_instance::<EditorState, _>(this, |e| {
                        e.pending.insert(key, None);
                    });
                    Ok(JniRet::Object(this))
                },
            )
            .method("apply", "()V", |rt, this, _| {
                let _ = rt.with_instance::<EditorState, _>(this, |e| {
                    if let Ok(mut st) = e.store.lock() {
                        st.apply_edits(&e.pending);
                    }
                    e.pending.clear();
                });
                Ok(JniRet::Void)
            })
            .method("commit", "()Z", |rt, this, _| {
                let ok = rt
                    .with_instance::<EditorState, _>(this, |e| {
                        let res = e
                            .store
                            .lock()
                            .map(|mut st| st.apply_edits(&e.pending))
                            .unwrap_or(false);
                        e.pending.clear();
                        res
                    })
                    .unwrap_or(true);
                Ok(JniRet::Bool(ok))
            })
            .build(),
    );
}
