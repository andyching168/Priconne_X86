//! Persistent `android/content/SharedPreferences` & `$Editor` backed by a simple `.kv` file.

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use crate::registry::ClassRegistry;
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
    path: PathBuf,
    entries: HashMap<String, PrefValue>,
}

impl PrefsStore {
    pub fn open(data_dir: &Path, name: &str) -> Self {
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
            "default.kv".to_string()
        } else {
            format!("{safe_name}.kv")
        };
        let path = data_dir.join("shared_prefs").join(file_name);
        let mut store = Self {
            path,
            entries: HashMap::new(),
        };
        store.load();
        store
    }

    pub fn load(&mut self) {
        let Ok(contents) = fs::read_to_string(&self.path) else {
            return;
        };
        self.entries.clear();
        for line in contents.lines() {
            if line.is_empty() {
                continue;
            }
            let mut parts = line.splitn(3, '\t');
            let Some(tag) = parts.next() else { continue };
            let Some(raw_key) = parts.next() else { continue };
            let Some(raw_val) = parts.next() else { continue };
            let key = unescape(raw_key);
            let val_str = unescape(raw_val);
            match tag {
                "S" => {
                    self.entries.insert(key, PrefValue::String(val_str));
                }
                "I" => {
                    if let Ok(v) = val_str.parse::<i32>() {
                        self.entries.insert(key, PrefValue::Int(v));
                    }
                }
                "B" => {
                    let b = val_str == "1" || val_str == "true";
                    self.entries.insert(key, PrefValue::Bool(b));
                }
                _ => {}
            }
        }
    }

    pub fn save(&self) -> std::io::Result<()> {
        if let Some(parent) = self.path.parent() {
            fs::create_dir_all(parent)?;
        }
        let mut keys: Vec<&String> = self.entries.keys().collect();
        keys.sort();
        let mut out = String::new();
        for k in keys {
            let ek = escape(k);
            match &self.entries[k] {
                PrefValue::String(s) => {
                    out.push_str("S\t");
                    out.push_str(&ek);
                    out.push('\t');
                    out.push_str(&escape(s));
                    out.push('\n');
                }
                PrefValue::Int(i) => {
                    out.push_str("I\t");
                    out.push_str(&ek);
                    out.push('\t');
                    out.push_str(&i.to_string());
                    out.push('\n');
                }
                PrefValue::Bool(b) => {
                    out.push_str("B\t");
                    out.push_str(&ek);
                    out.push('\t');
                    out.push_str(if *b { "1" } else { "0" });
                    out.push('\n');
                }
            }
        }
        fs::write(&self.path, out)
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

    pub fn apply_edits(&mut self, edits: &HashMap<String, Option<PrefValue>>) -> bool {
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

fn escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for ch in s.chars() {
        match ch {
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c => out.push(c),
        }
    }
    out
}

fn unescape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut chars = s.chars();
    while let Some(ch) = chars.next() {
        if ch == '\\' {
            match chars.next() {
                Some('\\') => out.push('\\'),
                Some('n') => out.push('\n'),
                Some('r') => out.push('\r'),
                Some('t') => out.push('\t'),
                Some(other) => {
                    out.push('\\');
                    out.push(other);
                }
                None => out.push('\\'),
            }
        } else {
            out.push(ch);
        }
    }
    out
}

struct SharedPrefsState {
    store: Arc<Mutex<PrefsStore>>,
}

struct EditorState {
    store: Arc<Mutex<PrefsStore>>,
    pending: HashMap<String, Option<PrefValue>>,
}

/// Open or retrieve a cached `android/content/SharedPreferences` handle.
pub fn open_shared_preferences(rt: &JniRuntime, name: &str) -> JHandle {
    let key = format!("prefs:{name}");
    rt.get_or_init_singleton(&key, |r| {
        let data_dir = r.config().data_dir;
        let store = Arc::new(Mutex::new(PrefsStore::open(Path::new(&data_dir), name)));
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
                        Arc::new(Mutex::new(PrefsStore::open(Path::new(&data_dir), "default")))
                    });
                let editor = rt.new_instance(
                    "android/content/SharedPreferences$Editor",
                    EditorState {
                        store,
                        pending: HashMap::new(),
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
