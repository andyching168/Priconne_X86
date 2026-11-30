//! Static & dynamic Class/Method/Field Registry with hierarchy resolution.

use crate::types::*;
use alloc::boxed::Box;
use alloc::collections::{BTreeMap, BTreeSet, VecDeque};
use alloc::string::{String, ToString};
use alloc::vec::Vec;

pub struct ClassRegistry {
    classes: BTreeMap<String, &'static ClassDesc>,
}

impl Default for ClassRegistry {
    fn default() -> Self {
        Self::new()
    }
}

impl ClassRegistry {
    pub fn new() -> Self {
        Self {
            classes: BTreeMap::new(),
        }
    }

    pub fn register(&mut self, desc: &'static ClassDesc) {
        self.classes.insert(desc.name.clone(), desc);
    }

    pub fn get_class(&self, name: &str) -> Option<&'static ClassDesc> {
        if let Some(&c) = self.classes.get(name) {
            return Some(c);
        }
        if name.contains('.') {
            let norm = name.replace('.', "/");
            return self.classes.get(&norm).copied();
        }
        None
    }

    pub fn ensure_stub_class(&mut self, name: &str) -> &'static ClassDesc {
        let norm = if name.contains('.') {
            name.replace('.', "/")
        } else {
            name.to_string()
        };
        if let Some(&c) = self.classes.get(&norm) {
            return c;
        }
        let desc = ClassBuilder::new(norm.clone()).build();
        self.classes.insert(norm, desc);
        desc
    }

    pub fn get_superclass(&self, class_name: &str) -> Option<&str> {
        if class_name == "java/lang/Object" {
            return None;
        }
        if let Some(desc) = self.get_class(class_name) {
            desc.super_class.as_deref()
        } else {
            Some("java/lang/Object")
        }
    }

    /// Walk class -> super_class chain -> interfaces (BFS with cycle guard) and
    /// implicitly fall back to `java/lang/Object` for non-constructor methods.
    fn collect_hierarchy(&self, class_name: &str, include_parents: bool) -> Vec<&'static ClassDesc> {
        let mut result = Vec::new();
        let mut visited: BTreeSet<String> = BTreeSet::new();
        let mut queue: VecDeque<String> = VecDeque::new();

        let start = if class_name.contains('.') {
            class_name.replace('.', "/")
        } else {
            class_name.to_string()
        };
        queue.push_back(start);

        while let Some(cur) = queue.pop_front() {
            if !visited.insert(cur.clone()) {
                continue;
            }
            if let Some(desc) = self.classes.get(&cur).copied() {
                result.push(desc);
                if include_parents {
                    if let Some(ref sup) = desc.super_class {
                        if !visited.contains(sup) {
                            queue.push_back(sup.clone());
                        }
                    }
                    for iface in &desc.interfaces {
                        if !visited.contains(iface) {
                            queue.push_back(iface.clone());
                        }
                    }
                }
            } else if include_parents && cur != "java/lang/Object" && !visited.contains("java/lang/Object") {
                queue.push_back("java/lang/Object".to_string());
            }
        }

        if include_parents && !visited.contains("java/lang/Object") {
            if let Some(obj_desc) = self.classes.get("java/lang/Object").copied() {
                result.push(obj_desc);
            }
        }

        result
    }

    pub fn find_method(
        &self,
        class_name: &str,
        name: &str,
        sig: &str,
        is_static: bool,
    ) -> Option<&'static MethodDesc> {
        let include_parents = name != "<init>";
        for desc in self.collect_hierarchy(class_name, include_parents) {
            for &m in &desc.methods {
                if m.name == name && m.is_static == is_static && m.sig == sig {
                    return Some(m);
                }
            }
        }
        None
    }

    /// Fuzzy method lookup for Unity's `ReflectionHelper`, which sometimes passes
    /// empty/partial signatures or `Ljava/lang/Object;` for subclass parameters.
    pub fn find_method_fuzzy(
        &self,
        class_name: &str,
        name: &str,
        sig_hint: &str,
        is_static: bool,
    ) -> Option<&'static MethodDesc> {
        if !sig_hint.is_empty() {
            if let Some(exact) = self.find_method(class_name, name, sig_hint, is_static) {
                return Some(exact);
            }
        }

        let include_parents = name != "<init>";
        let hierarchy = self.collect_hierarchy(class_name, include_parents);

        if sig_hint.is_empty() {
            for desc in &hierarchy {
                for &m in &desc.methods {
                    if m.name == name && m.is_static == is_static {
                        return Some(m);
                    }
                }
            }
            return None;
        }

        let (hint_params, hint_ret) = parse_jni_sig(sig_hint);
        let mut best: Option<(u32, &'static MethodDesc)> = None;

        for (depth, desc) in hierarchy.iter().enumerate() {
            for &m in &desc.methods {
                if m.name != name || m.is_static != is_static {
                    continue;
                }
                let (cand_params, cand_ret) = parse_jni_sig(&m.sig);
                if hint_params.len() != cand_params.len() {
                    continue;
                }

                let mut score: u32 = (depth as u32) * 100;
                let mut compatible = true;

                for (&hp, &cp) in hint_params.iter().zip(cand_params.iter()) {
                    if hp == cp {
                        continue;
                    }
                    if self.types_fuzzy_compatible(hp, cp) {
                        score += 10;
                    } else {
                        compatible = false;
                        break;
                    }
                }

                if !compatible {
                    continue;
                }

                if !hint_ret.is_empty() && hint_ret != cand_ret {
                    if self.types_fuzzy_compatible(hint_ret, cand_ret) {
                        score += 5;
                    } else {
                        continue;
                    }
                }

                if best.map_or(true, |(best_score, _)| score < best_score) {
                    best = Some((score, m));
                }
            }
        }

        best.map(|(_, m)| m)
    }

    pub fn find_field(
        &self,
        class_name: &str,
        name: &str,
        sig: &str,
        is_static: bool,
    ) -> Option<&'static FieldDesc> {
        for desc in self.collect_hierarchy(class_name, true) {
            for &f in &desc.fields {
                if f.name == name && f.is_static == is_static && (sig.is_empty() || f.sig == sig) {
                    return Some(f);
                }
            }
        }
        None
    }

    pub fn find_field_fuzzy(
        &self,
        class_name: &str,
        name: &str,
        sig_hint: &str,
        is_static: bool,
    ) -> Option<&'static FieldDesc> {
        if let Some(exact) = self.find_field(class_name, name, sig_hint, is_static) {
            return Some(exact);
        }
        for desc in self.collect_hierarchy(class_name, true) {
            for &f in &desc.fields {
                if f.name == name && f.is_static == is_static {
                    if sig_hint.is_empty() || self.types_fuzzy_compatible(sig_hint, &f.sig) {
                        return Some(f);
                    }
                }
            }
        }
        None
    }

    pub fn is_assignable_from(&self, sub: &str, sup: &str) -> bool {
        let sub = if sub.contains('.') {
            sub.replace('.', "/")
        } else {
            sub.to_string()
        };
        let sup = if sup.contains('.') {
            sup.replace('.', "/")
        } else {
            sup.to_string()
        };

        if sub == sup {
            return true;
        }
        if sup == "java/lang/Object" {
            return true;
        }

        // Array covariance
        if let Some(sub_elem) = sub.strip_prefix('[') {
            if sup == "java/lang/Cloneable" || sup == "java/io/Serializable" {
                return true;
            }
            if let Some(sup_elem) = sup.strip_prefix('[') {
                if sub_elem == sup_elem {
                    return true;
                }
                if let (Some(sub_cls), Some(sup_cls)) =
                    (strip_object_descriptor(sub_elem), strip_object_descriptor(sup_elem))
                {
                    return self.is_assignable_from(sub_cls, sup_cls);
                }
                if sub_elem.starts_with('[') && sup_elem.starts_with('[') {
                    return self.is_assignable_from(sub_elem, sup_elem);
                }
            }
            return false;
        }

        // Walk superclass and interface graph with cycle guard
        let mut visited: BTreeSet<String> = BTreeSet::new();
        let mut queue: VecDeque<String> = VecDeque::new();
        queue.push_back(sub);

        while let Some(cur) = queue.pop_front() {
            if !visited.insert(cur.clone()) {
                continue;
            }
            if cur == sup {
                return true;
            }
            if let Some(desc) = self.classes.get(&cur) {
                if let Some(ref s) = desc.super_class {
                    if !visited.contains(s) {
                        queue.push_back(s.clone());
                    }
                }
                for iface in &desc.interfaces {
                    if !visited.contains(iface) {
                        queue.push_back(iface.clone());
                    }
                }
            }
        }

        false
    }

    pub fn make_noop_method(
        class_name: &str,
        name: &str,
        sig: &str,
        is_static: bool,
    ) -> &'static MethodDesc {
        make_noop_method(class_name, name, sig, is_static)
    }

    fn types_fuzzy_compatible(&self, a: &str, b: &str) -> bool {
        if a == b {
            return true;
        }
        let a_is_ref = a.starts_with('L') || a.starts_with('[');
        let b_is_ref = b.starts_with('L') || b.starts_with('[');
        if !a_is_ref || !b_is_ref {
            return false;
        }
        if a == "Ljava/lang/Object;" || b == "Ljava/lang/Object;" {
            return true;
        }
        let a_cls = strip_object_descriptor(a).unwrap_or(a);
        let b_cls = strip_object_descriptor(b).unwrap_or(b);
        self.is_assignable_from(a_cls, b_cls) || self.is_assignable_from(b_cls, a_cls)
    }
}

fn strip_object_descriptor(desc: &str) -> Option<&str> {
    desc.strip_prefix('L')?.strip_suffix(';')
}

/// Parse a JNI method signature `(params)ret` into parameter type descriptors and return descriptor.
pub fn parse_jni_sig(sig: &str) -> (Vec<&str>, &str) {
    let mut params = Vec::new();
    let bytes = sig.as_bytes();
    if bytes.is_empty() || bytes[0] != b'(' {
        return (params, "");
    }
    let mut i = 1;
    while i < bytes.len() && bytes[i] != b')' {
        let start = i;
        while i < bytes.len() && bytes[i] == b'[' {
            i += 1;
        }
        if i >= bytes.len() {
            break;
        }
        if bytes[i] == b'L' {
            while i < bytes.len() && bytes[i] != b';' {
                i += 1;
            }
            if i < bytes.len() {
                i += 1; // consume ';'
            }
        } else {
            i += 1;
        }
        params.push(&sig[start..i]);
    }
    let ret = if i < bytes.len() && bytes[i] == b')' {
        &sig[i + 1..]
    } else {
        ""
    };
    (params, ret)
}

fn noop_void(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}
fn noop_bool(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(false))
}
fn noop_byte(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Byte(0))
}
fn noop_char(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Char(0))
}
fn noop_short(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Short(0))
}
fn noop_int(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Int(0))
}
fn noop_long(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Long(0))
}
fn noop_float(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Float(0.0))
}
fn noop_double(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Double(0.0))
}
fn noop_object(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(NULL_HANDLE))
}

/// Create a leaked no-op `MethodDesc` whose handler returns the appropriate
/// zero/false/null/void default for the return type encoded in `sig`.
pub fn make_noop_method(
    class_name: &str,
    name: &str,
    sig: &str,
    is_static: bool,
) -> &'static MethodDesc {
    let (_, ret) = parse_jni_sig(sig);
    let handler: MethodFn = match ret.as_bytes().first().copied() {
        Some(b'Z') => noop_bool,
        Some(b'B') => noop_byte,
        Some(b'C') => noop_char,
        Some(b'S') => noop_short,
        Some(b'I') => noop_int,
        Some(b'J') => noop_long,
        Some(b'F') => noop_float,
        Some(b'D') => noop_double,
        Some(b'L') | Some(b'[') => noop_object,
        _ => noop_void,
    };
    Box::leak(Box::new(MethodDesc {
        class_name: class_name.to_string(),
        name: name.to_string(),
        sig: sig.to_string(),
        is_static,
        handler,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dummy_method(_rt: &crate::JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
        Ok(JniRet::Int(42))
    }

    fn dummy_field_get(_rt: &crate::JniRuntime, _this: JHandle) -> JniResult<JniRet> {
        Ok(JniRet::Int(7))
    }

    #[test]
    fn test_hierarchy_method_and_field_resolution() {
        let mut reg = ClassRegistry::new();

        reg.register(
            ClassBuilder::new("java/lang/Object")
                .method("toString", "()Ljava/lang/String;", noop_object)
                .method("hashCode", "()I", dummy_method)
                .build(),
        );
        reg.register(
            ClassBuilder::new("java/lang/Runnable")
                .method("run", "()V", noop_void)
                .build(),
        );
        reg.register(
            ClassBuilder::new("android/content/Context")
                .method("getAssets", "()Landroid/content/res/AssetManager;", noop_object)
                .static_field("MODE_PRIVATE", "I", dummy_field_get, None)
                .build(),
        );
        reg.register(
            ClassBuilder::new("android/app/Activity")
                .super_class("android/content/Context")
                .interface("java/lang/Runnable")
                .build(),
        );
        reg.register(
            ClassBuilder::new("jp/co/cygames/activity/OverrideUnityActivity")
                .super_class("android/app/Activity")
                .build(),
        );

        // Superclass method resolution
        let m = reg
            .find_method(
                "jp/co/cygames/activity/OverrideUnityActivity",
                "getAssets",
                "()Landroid/content/res/AssetManager;",
                false,
            )
            .expect("should resolve getAssets from Context");
        assert_eq!(m.class_name, "android/content/Context");

        // Object fallback resolution
        let obj_m = reg
            .find_method(
                "jp/co/cygames/activity/OverrideUnityActivity",
                "hashCode",
                "()I",
                false,
            )
            .expect("should resolve hashCode from Object");
        assert_eq!(obj_m.class_name, "java/lang/Object");

        // Interface method resolution
        let iface_m = reg
            .find_method(
                "jp/co/cygames/activity/OverrideUnityActivity",
                "run",
                "()V",
                false,
            )
            .expect("should resolve run from Runnable");
        assert_eq!(iface_m.class_name, "java/lang/Runnable");

        // Field inheritance resolution
        let f = reg
            .find_field(
                "jp/co/cygames/activity/OverrideUnityActivity",
                "MODE_PRIVATE",
                "I",
                true,
            )
            .expect("should resolve MODE_PRIVATE from Context");
        assert_eq!(f.class_name, "android/content/Context");

        // is_assignable_from
        assert!(reg.is_assignable_from(
            "jp/co/cygames/activity/OverrideUnityActivity",
            "android/content/Context"
        ));
        assert!(reg.is_assignable_from(
            "jp/co/cygames/activity/OverrideUnityActivity",
            "java/lang/Runnable"
        ));
        assert!(reg.is_assignable_from(
            "jp/co/cygames/activity/OverrideUnityActivity",
            "java/lang/Object"
        ));
        assert!(!reg.is_assignable_from(
            "android/content/Context",
            "jp/co/cygames/activity/OverrideUnityActivity"
        ));

        // Array covariance
        assert!(reg.is_assignable_from(
            "[Landroid/app/Activity;",
            "[Landroid/content/Context;"
        ));
        assert!(reg.is_assignable_from(
            "[Landroid/app/Activity;",
            "[Ljava/lang/Object;"
        ));
        assert!(!reg.is_assignable_from(
            "[Landroid/content/Context;",
            "[Landroid/app/Activity;"
        ));
    }

    #[test]
    fn test_fuzzy_method_lookup_and_noop() {
        let mut reg = ClassRegistry::new();
        reg.register(
            ClassBuilder::new("android/content/Context").build(),
        );
        reg.register(
            ClassBuilder::new("android/app/Activity")
                .super_class("android/content/Context")
                .build(),
        );
        reg.register(
            ClassBuilder::new("com/example/Helper")
                .static_method("init", "(Landroid/content/Context;I)Z", noop_bool)
                .build(),
        );

        // Passing Object instead of Context
        let m1 = reg
            .find_method_fuzzy(
                "com/example/Helper",
                "init",
                "(Ljava/lang/Object;I)Z",
                true,
            )
            .expect("fuzzy match with Object param");
        assert_eq!(m1.sig, "(Landroid/content/Context;I)Z");

        // Passing subclass Activity instead of Context, omitting return type
        let m2 = reg
            .find_method_fuzzy(
                "com/example/Helper",
                "init",
                "(Landroid/app/Activity;I)",
                true,
            )
            .expect("fuzzy match with subclass param and empty ret");
        assert_eq!(m2.sig, "(Landroid/content/Context;I)Z");

        // Empty signature hint
        let m3 = reg
            .find_method_fuzzy("com/example/Helper", "init", "", true)
            .expect("fuzzy match with empty sig");
        assert_eq!(m3.name, "init");

        // No-op method return types
        let noop_i = make_noop_method("com/foo/Bar", "getInt", "()I", false);
        assert_eq!(noop_i.sig, "()I");
        let noop_v = make_noop_method("com/foo/Bar", "doWork", "(I)V", true);
        assert!(noop_v.is_static);
    }

    #[test]
    fn test_cycle_guard() {
        let mut reg = ClassRegistry::new();
        reg.register(ClassBuilder::new("A").super_class("B").build());
        reg.register(ClassBuilder::new("B").super_class("A").build());

        assert!(reg.find_method("A", "missing", "()V", false).is_none());
        assert!(!reg.is_assignable_from("A", "C"));
    }
}
