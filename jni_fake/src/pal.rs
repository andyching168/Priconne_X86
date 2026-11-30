//! Platform Abstraction Layer (`pal`) for `std` and `no_std` targets.
//!
//! Under `feature = "std"`, delegates directly to `std::*`.
//! Under `not(feature = "std")`, delegates to C host hooks (`jf_pal_*`) implemented
//! by the embedding platform (e.g. `switch/jni_fake_nx/pal_nx.c` on Nintendo Switch).

use alloc::boxed::Box;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::fmt;

// ---------------------------------------------------------------------------
// Pure-Rust POSIX / Switch path helpers (no std::path needed)
// ---------------------------------------------------------------------------

pub fn path_join(base: &str, child: &str) -> String {
    if child.is_empty() {
        return base.to_string();
    }
    if child.starts_with('/') || base.is_empty() {
        return child.to_string();
    }
    let trimmed = base.trim_end_matches('/');
    if trimmed.is_empty() {
        let mut s = String::with_capacity(1 + child.len());
        s.push('/');
        s.push_str(child);
        s
    } else {
        let mut s = String::with_capacity(trimmed.len() + 1 + child.len());
        s.push_str(trimmed);
        s.push('/');
        s.push_str(child);
        s
    }
}

pub fn path_parent(path: &str) -> Option<&str> {
    if path.is_empty() {
        return None;
    }
    let trimmed = path.trim_end_matches('/');
    if trimmed.is_empty() {
        // Root "/" has no parent
        return None;
    }
    match trimmed.rfind('/') {
        Some(0) => Some("/"),
        Some(idx) => {
            // Preserve scheme prefix like "sdmc:/"
            if trimmed[..idx].ends_with(':') {
                Some(&trimmed[..=idx])
            } else {
                Some(&trimmed[..idx])
            }
        }
        None => None,
    }
}

pub fn path_file_name(path: &str) -> Option<&str> {
    let trimmed = path.trim_end_matches('/');
    if trimmed.is_empty() {
        return None;
    }
    match trimmed.rfind('/') {
        Some(idx) => {
            let name = &trimmed[idx + 1..];
            if name.is_empty() { None } else { Some(name) }
        }
        None => Some(trimmed),
    }
}

// ---------------------------------------------------------------------------
// std implementation
// ---------------------------------------------------------------------------

#[cfg(feature = "std")]
mod imp {
    use super::*;
    use std::path::Path;
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    pub fn log_stderr(s: &str) {
        eprint!("{s}");
    }

    pub fn env_var(name: &str) -> Option<String> {
        std::env::var(name).ok()
    }

    /// The host's CLOCK_MONOTONIC, the clock Android's System.nanoTime() and Choreographer frame times use: the
    /// guest's native code reads the same clock with clock_gettime and mixes the two (Unity's Time does).
    #[cfg(target_os = "linux")]
    pub fn monotonic_nanos() -> u64 {
        #[repr(C)]
        struct Timespec {
            tv_sec: i64,
            tv_nsec: i64,
        }
        extern "C" {
            fn clock_gettime(clk_id: i32, tp: *mut Timespec) -> i32;
        }
        let mut ts = Timespec { tv_sec: 0, tv_nsec: 0 };
        unsafe { clock_gettime(1 /* CLOCK_MONOTONIC */, &mut ts) };
        (ts.tv_sec as u64).saturating_mul(1_000_000_000).saturating_add(ts.tv_nsec as u64)
    }

    #[cfg(not(target_os = "linux"))]
    pub fn monotonic_nanos() -> u64 {
        static EPOCH: std::sync::OnceLock<std::time::Instant> = std::sync::OnceLock::new();
        let epoch = *EPOCH.get_or_init(std::time::Instant::now);
        epoch.elapsed().as_nanos() as u64
    }

    pub fn unix_time_nanos() -> u64 {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_nanos() as u64)
            .unwrap_or(0)
    }

    pub fn fs_read(path: &str) -> Option<Vec<u8>> {
        std::fs::read(path).ok()
    }

    pub fn fs_write(path: &str, data: &[u8]) -> Result<(), ()> {
        std::fs::write(path, data).map_err(|_| ())
    }

    pub fn fs_create_dir_all(path: &str) -> Result<(), ()> {
        std::fs::create_dir_all(path).map_err(|_| ())
    }

    pub fn fs_is_file(path: &str) -> bool {
        Path::new(path).is_file()
    }

    pub fn fs_list_dir(path: &str) -> Option<Vec<String>> {
        let rd = std::fs::read_dir(path).ok()?;
        let mut out = Vec::new();
        for entry in rd.flatten() {
            if let Some(name) = entry.file_name().to_str() {
                out.push(name.to_string());
            }
        }
        Some(out)
    }

    pub fn sleep_ms(ms: u64) {
        std::thread::sleep(Duration::from_millis(ms));
    }

    pub fn spawn_thread(
        name: &str,
        stack_size: usize,
        f: Box<dyn FnOnce() + Send + 'static>,
    ) -> bool {
        let mut builder = std::thread::Builder::new().name(name.to_string());
        if stack_size > 0 {
            builder = builder.stack_size(stack_size);
        }
        builder.spawn(move || f()).is_ok()
    }
}

// ---------------------------------------------------------------------------
// no_std implementation (C host hooks: jf_pal_*)
// ---------------------------------------------------------------------------

#[cfg(not(feature = "std"))]
mod imp {
    use super::*;
    use alloc::ffi::CString;
    use core::ffi::{c_char, c_void, CStr};
    use core::sync::atomic::AtomicU32;

    extern "C" {
        fn jf_pal_log(ptr: *const u8, len: usize);
        fn jf_pal_getenv(name: *const c_char, buf: *mut u8, buf_len: usize) -> isize;
        fn jf_pal_monotonic_ns() -> u64;
        fn jf_pal_realtime_ns() -> u64;
        fn jf_pal_sleep_ms(ms: u64);
        fn jf_pal_thread_id() -> u64;
        fn jf_pal_futex_wait(addr: *const u32, expected: u32);
        fn jf_pal_futex_wake(addr: *const u32, count: u32);
        fn jf_pal_spawn_thread(
            name: *const c_char,
            stack_size: usize,
            entry: extern "C" fn(*mut c_void),
            arg: *mut c_void,
        ) -> i32;
        fn jf_pal_fs_read(path: *const c_char, out_len: *mut usize) -> *mut u8;
        fn jf_pal_fs_free(ptr: *mut u8);
        fn jf_pal_fs_write(path: *const c_char, data: *const u8, len: usize) -> i32;
        fn jf_pal_fs_mkdir_all(path: *const c_char) -> i32;
        fn jf_pal_fs_is_file(path: *const c_char) -> i32;
        fn jf_pal_fs_list_dir(
            path: *const c_char,
            cb: extern "C" fn(*mut c_void, *const c_char),
            ctx: *mut c_void,
        ) -> i32;
        #[cfg(not(test))]
        fn jf_pal_alloc(size: usize, align: usize) -> *mut u8;
        #[cfg(not(test))]
        fn jf_pal_dealloc(ptr: *mut u8, size: usize, align: usize);
        #[cfg(not(test))]
        fn jf_pal_realloc(ptr: *mut u8, old_size: usize, align: usize, new_size: usize) -> *mut u8;
        #[cfg(not(test))]
        fn jf_pal_abort() -> !;
    }

    pub fn log_stderr(s: &str) {
        if !s.is_empty() {
            unsafe { jf_pal_log(s.as_ptr(), s.len()) };
        }
    }

    pub fn env_var(name: &str) -> Option<String> {
        let cname = CString::new(name).ok()?;
        let mut buf = [0u8; 256];
        let n = unsafe { jf_pal_getenv(cname.as_ptr(), buf.as_mut_ptr(), buf.len()) };
        if n < 0 {
            return None;
        }
        let len = (n as usize).min(buf.len());
        core::str::from_utf8(&buf[..len]).ok().map(|s| s.to_string())
    }

    pub fn monotonic_nanos() -> u64 {
        unsafe { jf_pal_monotonic_ns() }
    }

    pub fn unix_time_nanos() -> u64 {
        unsafe { jf_pal_realtime_ns() }
    }

    pub fn current_thread_id() -> u64 {
        unsafe { jf_pal_thread_id() }
    }

    pub fn futex_wait(addr: &AtomicU32, expected: u32) {
        unsafe { jf_pal_futex_wait(addr.as_ptr() as *const u32, expected) };
    }

    pub fn futex_wake_one(addr: &AtomicU32) {
        unsafe { jf_pal_futex_wake(addr.as_ptr() as *const u32, 1) };
    }

    pub fn futex_wake_all(addr: &AtomicU32) {
        unsafe { jf_pal_futex_wake(addr.as_ptr() as *const u32, u32::MAX) };
    }

    pub fn fs_read(path: &str) -> Option<Vec<u8>> {
        let cpath = CString::new(path).ok()?;
        let mut len: usize = 0;
        let ptr = unsafe { jf_pal_fs_read(cpath.as_ptr(), &mut len) };
        if ptr.is_null() {
            return None;
        }
        let out = if len == 0 {
            Vec::new()
        } else {
            unsafe { core::slice::from_raw_parts(ptr, len) }.to_vec()
        };
        unsafe { jf_pal_fs_free(ptr) };
        Some(out)
    }

    pub fn fs_write(path: &str, data: &[u8]) -> Result<(), ()> {
        let cpath = CString::new(path).map_err(|_| ())?;
        let rc = unsafe { jf_pal_fs_write(cpath.as_ptr(), data.as_ptr(), data.len()) };
        if rc == 0 { Ok(()) } else { Err(()) }
    }

    pub fn fs_create_dir_all(path: &str) -> Result<(), ()> {
        let cpath = CString::new(path).map_err(|_| ())?;
        let rc = unsafe { jf_pal_fs_mkdir_all(cpath.as_ptr()) };
        if rc == 0 { Ok(()) } else { Err(()) }
    }

    pub fn fs_is_file(path: &str) -> bool {
        let Ok(cpath) = CString::new(path) else {
            return false;
        };
        unsafe { jf_pal_fs_is_file(cpath.as_ptr()) != 0 }
    }

    pub fn fs_list_dir(path: &str) -> Option<Vec<String>> {
        extern "C" fn on_entry(ctx: *mut c_void, name: *const c_char) {
            if ctx.is_null() || name.is_null() {
                return;
            }
            let out = unsafe { &mut *(ctx as *mut Vec<String>) };
            if let Ok(s) = unsafe { CStr::from_ptr(name) }.to_str() {
                if s != "." && s != ".." {
                    out.push(s.to_string());
                }
            }
        }
        let cpath = CString::new(path).ok()?;
        let mut out: Vec<String> = Vec::new();
        let rc = unsafe {
            jf_pal_fs_list_dir(
                cpath.as_ptr(),
                on_entry,
                (&mut out as *mut Vec<String>) as *mut c_void,
            )
        };
        if rc == 0 { Some(out) } else { None }
    }

    pub fn sleep_ms(ms: u64) {
        unsafe { jf_pal_sleep_ms(ms) };
    }

    pub fn spawn_thread(
        name: &str,
        stack_size: usize,
        f: Box<dyn FnOnce() + Send + 'static>,
    ) -> bool {
        extern "C" fn trampoline(arg: *mut c_void) {
            if arg.is_null() {
                return;
            }
            let boxed: Box<Box<dyn FnOnce() + Send + 'static>> =
                unsafe { Box::from_raw(arg as *mut Box<dyn FnOnce() + Send + 'static>) };
            (*boxed)();
        }
        let Ok(cname) = CString::new(name) else {
            return false;
        };
        let raw = Box::into_raw(Box::new(f)) as *mut c_void;
        let rc = unsafe { jf_pal_spawn_thread(cname.as_ptr(), stack_size, trampoline, raw) };
        if rc != 0 {
            // Reclaim closure on spawn failure
            unsafe {
                let _ = Box::from_raw(raw as *mut Box<dyn FnOnce() + Send + 'static>);
            }
            false
        } else {
            true
        }
    }

    // -----------------------------------------------------------------------
    // Global allocator & panic handler for standalone no_std builds
    // -----------------------------------------------------------------------

    #[cfg(not(test))]
    struct PalAllocator;

    #[cfg(not(test))]
    unsafe impl core::alloc::GlobalAlloc for PalAllocator {
        unsafe fn alloc(&self, layout: core::alloc::Layout) -> *mut u8 {
            jf_pal_alloc(layout.size(), layout.align())
        }

        unsafe fn dealloc(&self, ptr: *mut u8, layout: core::alloc::Layout) {
            jf_pal_dealloc(ptr, layout.size(), layout.align())
        }

        unsafe fn realloc(
            &self,
            ptr: *mut u8,
            layout: core::alloc::Layout,
            new_size: usize,
        ) -> *mut u8 {
            jf_pal_realloc(ptr, layout.size(), layout.align(), new_size)
        }
    }

    #[cfg(not(test))]
    #[global_allocator]
    static GLOBAL_ALLOC: PalAllocator = PalAllocator;

    #[cfg(not(test))]
    struct StackBuf {
        buf: [u8; 512],
        len: usize,
    }

    #[cfg(not(test))]
    impl fmt::Write for StackBuf {
        fn write_str(&mut self, s: &str) -> fmt::Result {
            let bytes = s.as_bytes();
            let avail = self.buf.len().saturating_sub(self.len);
            let n = bytes.len().min(avail);
            self.buf[self.len..self.len + n].copy_from_slice(&bytes[..n]);
            self.len += n;
            Ok(())
        }
    }

    #[cfg(not(test))]
    #[panic_handler]
    fn panic_handler(info: &core::panic::PanicInfo<'_>) -> ! {
        use core::fmt::Write;
        let mut sb = StackBuf {
            buf: [0u8; 512],
            len: 0,
        };
        let _ = writeln!(sb, "[jni_fake] PANIC: {info}");
        unsafe {
            jf_pal_log(sb.buf.as_ptr(), sb.len);
            jf_pal_abort();
        }
    }
}

pub use imp::{
    env_var, fs_create_dir_all, fs_is_file, fs_list_dir, fs_read, fs_write, log_stderr,
    monotonic_nanos, sleep_ms, spawn_thread, unix_time_nanos,
};

#[cfg(not(feature = "std"))]
pub use imp::{current_thread_id, futex_wait, futex_wake_all, futex_wake_one};

pub fn fs_read_to_string(path: &str) -> Option<String> {
    let bytes = fs_read(path)?;
    String::from_utf8(bytes).ok()
}

pub fn unix_time_millis() -> i64 {
    (unix_time_nanos() / 1_000_000) as i64
}

pub fn unix_time_secs() -> i64 {
    (unix_time_nanos() / 1_000_000_000) as i64
}

pub fn log_fmt(args: fmt::Arguments<'_>) {
    let mut s = alloc::format!("{args}\n");
    if s.ends_with("\n\n") {
        s.pop();
    }
    log_stderr(&s);
}

#[macro_export]
macro_rules! jf_eprintln {
    ($($arg:tt)*) => {
        $crate::pal::log_fmt(core::format_args!($($arg)*))
    };
}
