//! Synchronization primitives (`Mutex`, `RwLock`, `OnceLock`) for `std` and `no_std`.

#[cfg(feature = "std")]
pub use std::sync::{
    Mutex, MutexGuard, OnceLock, RwLock, RwLockReadGuard, RwLockWriteGuard,
};

#[cfg(not(feature = "std"))]
mod imp {
    use core::cell::UnsafeCell;
    use core::fmt;
    use core::mem::MaybeUninit;
    use core::ops::{Deref, DerefMut};
    use core::sync::atomic::{AtomicU32, Ordering};

    use crate::pal;

    // -----------------------------------------------------------------------
    // Mutex<T> — 3-state futex mutex (0 = unlocked, 1 = locked, 2 = contended)
    // -----------------------------------------------------------------------

    pub struct Mutex<T> {
        state: AtomicU32,
        data: UnsafeCell<T>,
    }

    unsafe impl<T: Send> Send for Mutex<T> {}
    unsafe impl<T: Send> Sync for Mutex<T> {}

    impl<T: fmt::Debug> fmt::Debug for Mutex<T> {
        fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
            f.debug_struct("Mutex").finish_non_exhaustive()
        }
    }

    pub struct MutexGuard<'a, T> {
        lock: &'a Mutex<T>,
    }

    impl<T> Mutex<T> {
        pub const fn new(data: T) -> Self {
            Self {
                state: AtomicU32::new(0),
                data: UnsafeCell::new(data),
            }
        }

        #[inline]
        pub fn lock(&self) -> Result<MutexGuard<'_, T>, ()> {
            if self
                .state
                .compare_exchange(0, 1, Ordering::Acquire, Ordering::Relaxed)
                .is_err()
            {
                self.lock_contended();
            }
            Ok(MutexGuard { lock: self })
        }

        #[cold]
        fn lock_contended(&self) {
            let mut spin = 0u32;
            while self.state.load(Ordering::Relaxed) == 1 && spin < 100 {
                core::hint::spin_loop();
                spin += 1;
            }
            if self
                .state
                .compare_exchange(0, 1, Ordering::Acquire, Ordering::Relaxed)
                .is_ok()
            {
                return;
            }
            while self.state.swap(2, Ordering::Acquire) != 0 {
                pal::futex_wait(&self.state, 2);
            }
        }
    }

    impl<T> Deref for MutexGuard<'_, T> {
        type Target = T;
        #[inline]
        fn deref(&self) -> &T {
            unsafe { &*self.lock.data.get() }
        }
    }

    impl<T> DerefMut for MutexGuard<'_, T> {
        #[inline]
        fn deref_mut(&mut self) -> &mut T {
            unsafe { &mut *self.lock.data.get() }
        }
    }

    impl<T> Drop for MutexGuard<'_, T> {
        #[inline]
        fn drop(&mut self) {
            if self.lock.state.swap(0, Ordering::Release) == 2 {
                pal::futex_wake_one(&self.lock.state);
            }
        }
    }

    // -----------------------------------------------------------------------
    // RwLock<T> — futex reader-writer lock avoiding writer starvation
    //   state == u32::MAX     : write-locked
    //   state == 2 * n        : n readers, no writer waiting
    //   state == 2 * n + 1    : n readers, at least one writer waiting
    // -----------------------------------------------------------------------

    pub struct RwLock<T> {
        state: AtomicU32,
        writer_wake_counter: AtomicU32,
        data: UnsafeCell<T>,
    }

    unsafe impl<T: Send> Send for RwLock<T> {}
    unsafe impl<T: Send + Sync> Sync for RwLock<T> {}

    impl<T: fmt::Debug> fmt::Debug for RwLock<T> {
        fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
            f.debug_struct("RwLock").finish_non_exhaustive()
        }
    }

    pub struct RwLockReadGuard<'a, T> {
        lock: &'a RwLock<T>,
    }

    pub struct RwLockWriteGuard<'a, T> {
        lock: &'a RwLock<T>,
    }

    impl<T> RwLock<T> {
        pub const fn new(data: T) -> Self {
            Self {
                state: AtomicU32::new(0),
                writer_wake_counter: AtomicU32::new(0),
                data: UnsafeCell::new(data),
            }
        }

        pub fn read(&self) -> Result<RwLockReadGuard<'_, T>, ()> {
            let mut s = self.state.load(Ordering::Relaxed);
            loop {
                if s % 2 == 0 {
                    debug_assert!(s < u32::MAX - 2, "too many readers");
                    match self.state.compare_exchange_weak(
                        s,
                        s + 2,
                        Ordering::Acquire,
                        Ordering::Relaxed,
                    ) {
                        Ok(_) => return Ok(RwLockReadGuard { lock: self }),
                        Err(e) => s = e,
                    }
                } else {
                    pal::futex_wait(&self.state, s);
                    s = self.state.load(Ordering::Relaxed);
                }
            }
        }

        pub fn write(&self) -> Result<RwLockWriteGuard<'_, T>, ()> {
            let mut s = self.state.load(Ordering::Relaxed);
            loop {
                if s <= 1 {
                    match self.state.compare_exchange(
                        s,
                        u32::MAX,
                        Ordering::Acquire,
                        Ordering::Relaxed,
                    ) {
                        Ok(_) => return Ok(RwLockWriteGuard { lock: self }),
                        Err(e) => {
                            s = e;
                            continue;
                        }
                    }
                }
                if s % 2 == 0 {
                    match self.state.compare_exchange(
                        s,
                        s + 1,
                        Ordering::Relaxed,
                        Ordering::Relaxed,
                    ) {
                        Ok(_) => {}
                        Err(e) => {
                            s = e;
                            continue;
                        }
                    }
                }
                let w = self.writer_wake_counter.load(Ordering::Acquire);
                s = self.state.load(Ordering::Relaxed);
                if s >= 2 {
                    pal::futex_wait(&self.writer_wake_counter, w);
                    s = self.state.load(Ordering::Relaxed);
                }
            }
        }
    }

    impl<T> Deref for RwLockReadGuard<'_, T> {
        type Target = T;
        #[inline]
        fn deref(&self) -> &T {
            unsafe { &*self.lock.data.get() }
        }
    }

    impl<T> Drop for RwLockReadGuard<'_, T> {
        #[inline]
        fn drop(&mut self) {
            if self.lock.state.fetch_sub(2, Ordering::Release) == 3 {
                self.lock.writer_wake_counter.fetch_add(1, Ordering::Release);
                pal::futex_wake_one(&self.lock.writer_wake_counter);
            }
        }
    }

    impl<T> Deref for RwLockWriteGuard<'_, T> {
        type Target = T;
        #[inline]
        fn deref(&self) -> &T {
            unsafe { &*self.lock.data.get() }
        }
    }

    impl<T> DerefMut for RwLockWriteGuard<'_, T> {
        #[inline]
        fn deref_mut(&mut self) -> &mut T {
            unsafe { &mut *self.lock.data.get() }
        }
    }

    impl<T> Drop for RwLockWriteGuard<'_, T> {
        #[inline]
        fn drop(&mut self) {
            self.lock.state.store(0, Ordering::Release);
            self.lock.writer_wake_counter.fetch_add(1, Ordering::Release);
            pal::futex_wake_one(&self.lock.writer_wake_counter);
            pal::futex_wake_all(&self.lock.state);
        }
    }

    // -----------------------------------------------------------------------
    // OnceLock<T> — 0 = uninit, 1 = initializing, 2 = initialized
    // -----------------------------------------------------------------------

    pub struct OnceLock<T> {
        state: AtomicU32,
        value: UnsafeCell<MaybeUninit<T>>,
    }

    unsafe impl<T: Send + Sync> Sync for OnceLock<T> {}
    unsafe impl<T: Send> Send for OnceLock<T> {}

    impl<T> OnceLock<T> {
        pub const fn new() -> Self {
            Self {
                state: AtomicU32::new(0),
                value: UnsafeCell::new(MaybeUninit::uninit()),
            }
        }

        #[inline]
        pub fn get(&self) -> Option<&T> {
            if self.state.load(Ordering::Acquire) == 2 {
                Some(unsafe { (*self.value.get()).assume_init_ref() })
            } else {
                None
            }
        }

        pub fn get_or_init<F: FnOnce() -> T>(&self, f: F) -> &T {
            if let Some(v) = self.get() {
                return v;
            }
            self.init_slow(f)
        }

        #[cold]
        fn init_slow<F: FnOnce() -> T>(&self, f: F) -> &T {
            let mut f = Some(f);
            loop {
                match self.state.compare_exchange(
                    0,
                    1,
                    Ordering::Acquire,
                    Ordering::Acquire,
                ) {
                    Ok(_) => {
                        let val = (f.take().unwrap())();
                        unsafe {
                            (*self.value.get()).write(val);
                        }
                        self.state.store(2, Ordering::Release);
                        pal::futex_wake_all(&self.state);
                        return unsafe { (*self.value.get()).assume_init_ref() };
                    }
                    Err(1) => {
                        pal::futex_wait(&self.state, 1);
                    }
                    Err(_) => {
                        return unsafe { (*self.value.get()).assume_init_ref() };
                    }
                }
            }
        }

        pub fn set(&self, val: T) -> Result<(), T> {
            match self
                .state
                .compare_exchange(0, 1, Ordering::Acquire, Ordering::Acquire)
            {
                Ok(_) => {
                    unsafe {
                        (*self.value.get()).write(val);
                    }
                    self.state.store(2, Ordering::Release);
                    pal::futex_wake_all(&self.state);
                    Ok(())
                }
                Err(_) => Err(val),
            }
        }
    }

    impl<T> Drop for OnceLock<T> {
        fn drop(&mut self) {
            if *self.state.get_mut() == 2 {
                unsafe {
                    (*self.value.get()).assume_init_drop();
                }
            }
        }
    }
}

#[cfg(not(feature = "std"))]
pub use imp::{Mutex, MutexGuard, OnceLock, RwLock, RwLockReadGuard, RwLockWriteGuard};
