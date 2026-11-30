//! Thread-safe handle table for JNI objects (`ObjectTable`).

use alloc::collections::BTreeMap;
use alloc::string::{String, ToString};
use alloc::sync::{Arc, Weak};
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU64, Ordering};

use crate::sync::RwLock;
use crate::types::*;

/// JNI `jobjectRefType` constants (JNI 1.6).
pub const JNI_INVALID_REF_TYPE: i32 = 0;
pub const JNI_LOCAL_REF_TYPE: i32 = 1;
pub const JNI_GLOBAL_REF_TYPE: i32 = 2;
pub const JNI_WEAK_GLOBAL_REF_TYPE: i32 = 3;

static NEXT_TABLE_ID: AtomicU64 = AtomicU64::new(1);

enum HandleRef {
    Local(Arc<RwLock<JObjectData>>),
    Global(Arc<RwLock<JObjectData>>),
    WeakGlobal(Weak<RwLock<JObjectData>>),
}

impl HandleRef {
    fn upgrade(&self) -> Option<Arc<RwLock<JObjectData>>> {
        match self {
            HandleRef::Local(arc) | HandleRef::Global(arc) => Some(Arc::clone(arc)),
            HandleRef::WeakGlobal(weak) => weak.upgrade(),
        }
    }

    fn downgrade(&self) -> Weak<RwLock<JObjectData>> {
        match self {
            HandleRef::Local(arc) | HandleRef::Global(arc) => Arc::downgrade(arc),
            HandleRef::WeakGlobal(weak) => weak.clone(),
        }
    }

    fn ref_type(&self) -> i32 {
        match self {
            HandleRef::Local(_) => JNI_LOCAL_REF_TYPE,
            HandleRef::Global(_) => JNI_GLOBAL_REF_TYPE,
            HandleRef::WeakGlobal(_) => JNI_WEAK_GLOBAL_REF_TYPE,
        }
    }
}

#[cfg(feature = "std")]
mod local_frames {
    use super::*;
    use core::cell::RefCell;

    std::thread_local! {
        /// Per-thread local frame stacks keyed by `ObjectTable::table_id`.
        static LOCAL_FRAMES: RefCell<BTreeMap<u64, Vec<Vec<JHandle>>>> =
            const { RefCell::new(BTreeMap::new()) };
    }

    pub fn record(table_id: u64, h: JHandle) {
        LOCAL_FRAMES.with(|cell| {
            let mut map = cell.borrow_mut();
            if let Some(frames) = map.get_mut(&table_id) {
                if let Some(top) = frames.last_mut() {
                    top.push(h);
                }
            }
        });
    }

    pub fn push(table_id: u64, cap: usize) {
        LOCAL_FRAMES.with(|cell| {
            let mut map = cell.borrow_mut();
            map.entry(table_id).or_default().push(Vec::with_capacity(cap));
        });
    }

    pub fn pop(table_id: u64) -> Option<Vec<JHandle>> {
        LOCAL_FRAMES.with(|cell| {
            let mut map = cell.borrow_mut();
            let frame = map.get_mut(&table_id).and_then(|frames| frames.pop());
            if map.get(&table_id).is_some_and(|frames| frames.is_empty()) {
                map.remove(&table_id);
            }
            frame
        })
    }
}

#[cfg(not(feature = "std"))]
mod local_frames {
    use super::*;
    use crate::sync::{Mutex, OnceLock};

    static LOCAL_FRAMES: OnceLock<Mutex<BTreeMap<(u64, u64), Vec<Vec<JHandle>>>>> = OnceLock::new();

    fn map() -> &'static Mutex<BTreeMap<(u64, u64), Vec<Vec<JHandle>>>> {
        LOCAL_FRAMES.get_or_init(|| Mutex::new(BTreeMap::new()))
    }

    pub fn record(table_id: u64, h: JHandle) {
        let key = (crate::pal::current_thread_id(), table_id);
        let mut guard = map().lock().unwrap();
        if let Some(frames) = guard.get_mut(&key) {
            if let Some(top) = frames.last_mut() {
                top.push(h);
            }
        }
    }

    pub fn push(table_id: u64, cap: usize) {
        let key = (crate::pal::current_thread_id(), table_id);
        let mut guard = map().lock().unwrap();
        guard.entry(key).or_default().push(Vec::with_capacity(cap));
    }

    pub fn pop(table_id: u64) -> Option<Vec<JHandle>> {
        let key = (crate::pal::current_thread_id(), table_id);
        let mut guard = map().lock().unwrap();
        let frame = guard.get_mut(&key).and_then(|frames| frames.pop());
        if guard.get(&key).is_some_and(|frames| frames.is_empty()) {
            guard.remove(&key);
        }
        frame
    }
}

/// Thread-safe handle table managing JNI local, global, and weak global references.
pub struct ObjectTable {
    table_id: u64,
    next_id: AtomicU64,
    handles: RwLock<BTreeMap<JHandle, HandleRef>>,
}

impl Default for ObjectTable {
    fn default() -> Self {
        Self::new()
    }
}

impl ObjectTable {
    pub fn new() -> Self {
        Self {
            table_id: NEXT_TABLE_ID.fetch_add(1, Ordering::Relaxed),
            next_id: AtomicU64::new(1),
            handles: RwLock::new(BTreeMap::new()),
        }
    }

    #[inline]
    fn alloc_id(&self) -> JHandle {
        self.next_id.fetch_add(1, Ordering::Relaxed)
    }

    fn record_local_in_frame(&self, h: JHandle) {
        local_frames::record(self.table_id, h);
    }

    fn alloc_local_arc(&self, arc: Arc<RwLock<JObjectData>>) -> JHandle {
        let id = self.alloc_id();
        self.handles
            .write()
            .unwrap()
            .insert(id, HandleRef::Local(arc));
        self.record_local_in_frame(id);
        id
    }

    fn resolve_arc(&self, h: JHandle) -> Option<Arc<RwLock<JObjectData>>> {
        if h == NULL_HANDLE {
            return None;
        }
        let guard = self.handles.read().unwrap();
        guard.get(&h).and_then(|entry| entry.upgrade())
    }

    pub fn alloc_local(&self, data: JObjectData) -> JHandle {
        let arc = Arc::new(RwLock::new(data));
        self.alloc_local_arc(arc)
    }

    pub fn new_global_ref(&self, h: JHandle) -> JHandle {
        let Some(arc) = self.resolve_arc(h) else {
            return NULL_HANDLE;
        };
        let id = self.alloc_id();
        self.handles
            .write()
            .unwrap()
            .insert(id, HandleRef::Global(arc));
        id
    }

    pub fn new_local_ref(&self, h: JHandle) -> JHandle {
        let Some(arc) = self.resolve_arc(h) else {
            return NULL_HANDLE;
        };
        self.alloc_local_arc(arc)
    }

    pub fn new_weak_global_ref(&self, h: JHandle) -> JHandle {
        if h == NULL_HANDLE {
            return NULL_HANDLE;
        }
        let weak = {
            let guard = self.handles.read().unwrap();
            match guard.get(&h) {
                Some(entry) => entry.downgrade(),
                None => return NULL_HANDLE,
            }
        };
        let id = self.alloc_id();
        self.handles
            .write()
            .unwrap()
            .insert(id, HandleRef::WeakGlobal(weak));
        id
    }

    pub fn delete_local_ref(&self, h: JHandle) {
        if h == NULL_HANDLE {
            return;
        }
        let mut guard = self.handles.write().unwrap();
        if matches!(guard.get(&h), Some(HandleRef::Local(_))) {
            guard.remove(&h);
        }
    }

    pub fn delete_global_ref(&self, h: JHandle) {
        if h == NULL_HANDLE {
            return;
        }
        let mut guard = self.handles.write().unwrap();
        if matches!(guard.get(&h), Some(HandleRef::Global(_))) {
            guard.remove(&h);
        }
    }

    pub fn delete_weak_global_ref(&self, h: JHandle) {
        if h == NULL_HANDLE {
            return;
        }
        let mut guard = self.handles.write().unwrap();
        if matches!(guard.get(&h), Some(HandleRef::WeakGlobal(_))) {
            guard.remove(&h);
        }
    }

    pub fn push_local_frame(&self, capacity: i32) -> i32 {
        let cap = if capacity > 0 {
            (capacity as usize).min(1024)
        } else {
            16
        };
        local_frames::push(self.table_id, cap);
        JNI_OK
    }

    pub fn pop_local_frame(&self, result: JHandle) -> JHandle {
        let popped = local_frames::pop(self.table_id);

        let Some(frame_handles) = popped else {
            return result;
        };

        // Keep `result`'s underlying object alive before cleaning up frame locals.
        let promoted_arc = self.resolve_arc(result);

        if !frame_handles.is_empty() {
            let mut guard = self.handles.write().unwrap();
            for h in frame_handles {
                if matches!(guard.get(&h), Some(HandleRef::Local(_))) {
                    guard.remove(&h);
                }
            }
        }

        match promoted_arc {
            Some(arc) => self.alloc_local_arc(arc),
            None => NULL_HANDLE,
        }
    }

    pub fn with_object<R>(&self, h: JHandle, f: impl FnOnce(&JObjectData) -> R) -> Option<R> {
        let arc = self.resolve_arc(h)?;
        let guard = arc.read().ok()?;
        Some(f(&guard))
    }

    pub fn with_object_mut<R>(
        &self,
        h: JHandle,
        f: impl FnOnce(&mut JObjectData) -> R,
    ) -> Option<R> {
        let arc = self.resolve_arc(h)?;
        let mut guard = arc.write().ok()?;
        Some(f(&mut guard))
    }

    pub fn is_same_object(&self, a: JHandle, b: JHandle) -> bool {
        if a == b {
            return true;
        }
        let arc_a = self.resolve_arc(a);
        let arc_b = self.resolve_arc(b);
        match (arc_a, arc_b) {
            (None, None) => true,
            (Some(x), Some(y)) => {
                if Arc::ptr_eq(&x, &y) {
                    return true;
                }
                // Two `Class` handles naming the same class are identical in JNI.
                if let (Ok(gx), Ok(gy)) = (x.read(), y.read()) {
                    if let (JObjectData::Class(nx), JObjectData::Class(ny)) = (&*gx, &*gy) {
                        return nx == ny;
                    }
                }
                false
            }
            _ => false,
        }
    }

    pub fn class_name_of(&self, h: JHandle) -> Option<String> {
        self.with_object(h, |obj| obj.class_name().to_string())
    }

    pub fn ref_type(&self, h: JHandle) -> i32 {
        if h == NULL_HANDLE {
            return JNI_INVALID_REF_TYPE;
        }
        let guard = self.handles.read().unwrap();
        guard
            .get(&h)
            .map(|entry| entry.ref_type())
            .unwrap_or(JNI_INVALID_REF_TYPE)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_alloc_and_refcounting() {
        let table = ObjectTable::new();
        let local = table.alloc_local(JObjectData::String("hello".into()));
        assert_ne!(local, NULL_HANDLE);
        assert_eq!(table.ref_type(local), JNI_LOCAL_REF_TYPE);
        assert_eq!(
            table.class_name_of(local).as_deref(),
            Some("java/lang/String")
        );

        let global = table.new_global_ref(local);
        assert_ne!(global, NULL_HANDLE);
        assert_ne!(global, local);
        assert_eq!(table.ref_type(global), JNI_GLOBAL_REF_TYPE);
        assert!(table.is_same_object(local, global));

        // Deleting local ref must keep global ref alive.
        table.delete_local_ref(local);
        assert_eq!(table.ref_type(local), JNI_INVALID_REF_TYPE);
        assert!(table.with_object(local, |_| ()).is_none());
        let val = table.with_object(global, |o| match o {
            JObjectData::String(s) => s.clone(),
            _ => String::new(),
        });
        assert_eq!(val.as_deref(), Some("hello"));

        // New local ref from global ref shares the same underlying object.
        let local2 = table.new_local_ref(global);
        assert!(table.is_same_object(local2, global));
        table.delete_global_ref(global);
        assert!(table.with_object(global, |_| ()).is_none());
        assert!(table.with_object(local2, |_| ()).is_some());

        table.delete_local_ref(local2);
        assert!(table.with_object(local2, |_| ()).is_none());
    }

    #[test]
    fn test_weak_global_ref() {
        let table = ObjectTable::new();
        let local = table.alloc_local(JObjectData::IntArray(vec![1, 2, 3]));
        let weak = table.new_weak_global_ref(local);
        assert_eq!(table.ref_type(weak), JNI_WEAK_GLOBAL_REF_TYPE);
        assert!(table.is_same_object(local, weak));
        assert!(!table.is_same_object(weak, NULL_HANDLE));

        // Once the only strong ref is deleted, weak ref resolves to null.
        table.delete_local_ref(local);
        assert!(table.is_same_object(weak, NULL_HANDLE));
        assert!(table.with_object(weak, |_| ()).is_none());

        table.delete_weak_global_ref(weak);
        assert_eq!(table.ref_type(weak), JNI_INVALID_REF_TYPE);
    }

    #[test]
    fn test_push_and_pop_local_frame() {
        let table = ObjectTable::new();
        let outer = table.alloc_local(JObjectData::String("outer".into()));

        assert_eq!(table.push_local_frame(16), JNI_OK);
        let temp = table.alloc_local(JObjectData::String("temp".into()));
        let res = table.alloc_local(JObjectData::String("result".into()));
        assert!(table.with_object(temp, |_| ()).is_some());

        let promoted = table.pop_local_frame(res);
        assert_ne!(promoted, NULL_HANDLE);
        // `temp` and original `res` handle were cleaned up.
        assert!(table.with_object(temp, |_| ()).is_none());
        assert!(table.with_object(res, |_| ()).is_none());
        // `outer` and `promoted` are still alive.
        assert!(table.with_object(outer, |_| ()).is_some());
        let promoted_val = table.with_object(promoted, |o| match o {
            JObjectData::String(s) => s.clone(),
            _ => String::new(),
        });
        assert_eq!(promoted_val.as_deref(), Some("result"));

        // Nested frames: promoted ref belongs to parent frame and is cleaned up when parent pops.
        assert_eq!(table.push_local_frame(8), JNI_OK);
        let parent_local = table.alloc_local(JObjectData::String("parent".into()));
        assert_eq!(table.push_local_frame(8), JNI_OK);
        let child_res = table.alloc_local(JObjectData::String("child".into()));
        let promoted_to_parent = table.pop_local_frame(child_res);
        assert!(table.with_object(promoted_to_parent, |_| ()).is_some());

        let final_res = table.pop_local_frame(NULL_HANDLE);
        assert_eq!(final_res, NULL_HANDLE);
        assert!(table.with_object(parent_local, |_| ()).is_none());
        assert!(table.with_object(promoted_to_parent, |_| ()).is_none());
    }

    #[test]
    fn test_same_class_object_identity() {
        let table = ObjectTable::new();
        let c1 = table.alloc_local(JObjectData::Class("java/lang/String".into()));
        let c2 = table.alloc_local(JObjectData::Class("java/lang/String".into()));
        let c3 = table.alloc_local(JObjectData::Class("java/lang/Object".into()));
        assert!(table.is_same_object(c1, c2));
        assert!(!table.is_same_object(c1, c3));
    }
}
