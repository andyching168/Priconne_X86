# `jni_fake` Architecture & Implementation Spec (JVM-Free Native Runtime)

> **Goal**: Replace OpenJDK 21 + DEX→JVM translation with a pure Rust (with thin C ABI boundary) `jni_fake` layer on top of ScarletNX's ARM64→x86_64 recompiler (`sail_x64` + `arena_load`), GLES3→Vulkan backend (`gles2`), and POSIX/OpenSL ES HLE (`hle_*`), enabling Unity 6 IL2CPP Android games to run in **Java-free environments** with ~300–500 MB lower RAM usage and faster startup.

---

## 1. Empirical Scope (Live Gameplay Trace)

Measured from a full gameplay session (`SNX_JNI_TRACE=1`: cold boot → Cygames splash → Title animation → server login → home screen → announcements WebView → world map → guildhouse → text input):

| Kind | Count | Notes |
| --- | ---: | --- |
| `CLASS` (`FindClass`) | 63 | 116 total unique classes touched across all calls |
| `METHOD` (`Get[Static]MethodID`) | 230 | ~180 effectively needed (rest are ARCore/Camera2/Accessibility no-ops) |
| `FIELD` (`Get[Static]FieldID`) | 64 | Mostly `Configuration`, `Build`, `MediaCodec$BufferInfo`, `UnityPlayer.currentActivity` |
| `REG` (`RegisterNatives`) | 63 | **100% Unity 6 engine built-ins** (0 custom game `.so` native registrations) |
| **Total unique entries** | **420** | Compact, bounded, and feasible for a ~3,000–4,500 LOC Rust implementation |

---

## 2. Target Architecture

```text
┌────────────────────────────────────────────────────────────────────┐
│  Native Host Binary (Rust + ScarletNX C Core, ZERO JVM)            │
├────────────────────────────────────────────────────────────────────┤
│  jni_fake (Rust crate, cdylib/staticlib with C ABI)                │
│   ├── vm.rs        JavaVM + JNIEnv vtables (~60 core JNI fns)      │
│   ├── object.rs    Arena/Arc handle table (JObject, JClass,        │
│   │                JString, JArray, JDirectBuffer, JReflectMethod) │
│   ├── registry.rs  Static Class/Method/Field lookup + dispatch     │
│   ├── reflect.rs   ReflectionHelper + JNIBridge (C# AndroidJava*)  │
│   ├── unity.rs     Unity 6 lifecycle driver (replaces UnityPlayer) │
│   ├── android/     Context, Activity, AssetManager, Display,       │
│   │                Configuration, SharedPreferences, MotionEvent,  │
│   │                KeyEvent, Handler, Build, Locale                │
│   ├── media.rs     MediaCodec/MediaFormat -> direct FFmpeg C API   │
│   ├── webview.rs   CWebViewPlugin -> Unix socket webview_helper.py │
│   └── stubs.rs     No-op stubs (Adjust, FB, GMS, IAB, ARCore, ...) │
├────────────────────────────────────────────────────────────────────┤
│  ScarletNX Native Core (reused as-is)                              │
│   ├── bridge/      sail_x64 + arena_load (x86_64), linker, fault   │
│   ├── bridge/hle_* POSIX, bionic, OpenSL ES (SDL3 Audio), ALooper  │
│   └── bridge/gles2 GLES 3.1 -> Vulkan + SDL3 Window / Input        │
└────────────────────────────────────────────────────────────────────┘
```

### Key Architectural Wins
- **Zero JVM / Zero DEX translation**: Removes ~200 MB OpenJDK 21 dependency and ~300–500 MB JVM heap/metaspace overhead.
- **Direct native multimedia**:
  - `MediaCodec` calls `mediacodec_jni.c` (FFmpeg) directly with zero Java `ByteBuffer` bounce.
  - `CWebViewPlugin` talks directly to `scripts/webview_helper.py` over Rust `std::os::unix::net::UnixStream`.
  - `SoftInput` uses `SDL_StartTextInput` directly and feeds text back via `nativeSetInputString` + `nativeSoftInputClosed`.
- **Single-source reflection**: `ReflectionHelper.getMethodID` / `getFieldID` and `JNIEnv::GetMethodID` / `GetFieldID` share the exact same Rust `ClassRegistry`.

---

## 3. Core `jni_fake` Object & ABI Model

### 3.1 Handle Table (`object.rs`)
- `jobject` / `jclass` / `jstring` / `jarray` are opaque `u64` (pointer-sized) handles stored in a thread-safe `RwLock<SlotMap<JValue>>` (local vs global ref tracking; local refs can be frame-scoped with `PushLocalFrame`/`PopLocalFrame` or simple generation-based cleanup).
- `jmethodID` / `jfieldID` are direct `&'static MethodDesc` / `&'static FieldDesc` pointers (immortal, zero allocation, $O(1)$ dispatch).
- `JValue` enum:
  ```rust
  pub enum JValue {
      Null,
      Class(&'static ClassDesc),
      String(String),
      ByteArray(Vec<i8>),
      IntArray(Vec<i32>),
      LongArray(Vec<i64>),
      FloatArray(Vec<f32>),
      ObjectArray(Vec<JObject>),
      DirectBuffer { ptr: *mut u8, cap: usize },
      ReflectMethod(&'static MethodDesc),
      ReflectField(&'static FieldDesc),
      Proxy { gc_handle: i64, ifaces: Vec<&'static ClassDesc> },
      Instance { class: &'static ClassDesc, data: Arc<Mutex<Box<dyn Any + Send>>> },
  }
  ```

### 3.2 Variadic & `va_list` Bridge (`vm.rs`)
- Reuse ScarletNX's existing ARM64 `jni_variadic` argument unpacker (`GuestArgs` from ARM64 register/stack `va_list` and `jvalue*` array `Call*MethodA`), passing a flat `&[JniArg]` slice into Rust `MethodDesc::invoke(env, this, args) -> JniRet`.
- Support per-thread `ExceptionOccurred` / `ExceptionCheck` / `ExceptionClear` via `thread_local!`.
- Support `AttachCurrentThread` / `DetachCurrentThread` / `GetEnv` returning the same per-thread `*mut JNIEnv`.

### 3.3 Core `JNIEnv` Functions Required (~60 functions)
- **Version / Class**: `GetVersion`, `FindClass`, `GetSuperclass`, `IsAssignableFrom`, `GetObjectClass`, `IsInstanceOf`, `IsSameObject`
- **Exceptions**: `Throw`, `ThrowNew`, `ExceptionOccurred`, `ExceptionDescribe`, `ExceptionClear`, `ExceptionCheck`
- **Refs**: `PushLocalFrame`, `PopLocalFrame`, `NewGlobalRef`, `DeleteGlobalRef`, `NewLocalRef`, `DeleteLocalRef`, `NewWeakGlobalRef`, `DeleteWeakGlobalRef`, `EnsureLocalCapacity`
- **Objects & Calls**: `AllocObject`, `NewObject[V/A]`, `GetMethodID`, `GetStaticMethodID`, `Call{Object,Boolean,Byte,Char,Short,Int,Long,Float,Double,Void}Method[V/A]`, `CallStatic*Method[V/A]`, `CallNonvirtual*Method[V/A]`
- **Fields**: `GetFieldID`, `GetStaticFieldID`, `Get/Set*Field`, `Get/SetStatic*Field`
- **Strings**: `NewString`, `GetStringLength`, `GetStringChars`, `ReleaseStringChars`, `NewStringUTF`, `GetStringUTFLength`, `GetStringUTFChars`, `ReleaseStringUTFChars`, `GetStringRegion`, `GetStringUTFRegion`
- **Arrays**: `GetArrayLength`, `NewObjectArray`, `Get/SetObjectArrayElement`, `New{Boolean,Byte,Char,Short,Int,Long,Float,Double}Array`, `Get/Release*ArrayElements`, `Get/Set*ArrayRegion`, `GetPrimitiveArrayCritical`, `ReleasePrimitiveArrayCritical`
- **Direct Buffers & Natives**: `NewDirectByteBuffer`, `GetDirectBufferAddress`, `GetDirectBufferCapacity`, `RegisterNatives`, `UnregisterNatives`, `GetJavaVM`, `FromReflectedMethod`, `ToReflectedMethod`, `FromReflectedField`, `ToReflectedField`

---

## 4. Unity 6 Native Lifecycle Driver (`unity.rs`)

Instead of executing `com.unity3d.player.UnityPlayerForActivityOrService` from `classes2.dex`, `unity.rs` drives `libmain.so` → `libunity.so` directly using the exact `RegisterNatives` functions captured in `jni_trace.tsv`:

### 4.1 Boot Sequence
1. Load `libmain.so`, `libunity.so`, `libil2cpp.so` via ScarletNX `linker_load()`.
2. Call `JNI_OnLoad(vm, NULL)` on `libmain.so` / `libunity.so` / `libil2cpp.so` (which triggers `RegisterNatives` for all 63 Unity native methods and stores their ARM64 function pointers in `NativeTable`).
3. Call `NativeLoader.load(lib_dir)` (or Unity's `initJni(context, 0)` on `com/unity3d/player/UnityPlayer`).
4. Create SDL3 Vulkan window → wrap `ANativeWindow` in a fake `android/view/Surface` object.
5. Call `UnityPlayerForActivityOrService.nativeRecreateGfxState(0, surface)` + `nativeSendSurfaceChangedEvent()`.
6. Call `UnityPlayerForActivityOrService.nativeResume()` and `nativeFocusChanged(true)`.

### 4.2 Main Loop
- Poll SDL3 events (`mouse` / `touch` / `key` / `resize` / `maximize-fullscreen` / `text_input`):
  - Wrap pointer/key events in `android/view/MotionEvent` / `android/view/KeyEvent` and call `UnityPlayer.nativeInjectEvent(event)`.
  - On resize/display change: update `Display`/`Configuration`, call `nativeConfigurationChanged(cfg)` and `nativeRecreateGfxState(0, surface)`.
  - On `SDL_EVENT_TEXT_INPUT`: call `nativeSetInputString(text)` (and `nativeSoftInputClosed()` on Enter).
- Drive frame ticks via `UnityPlayerForActivityOrService.nativeRender()` (or let Unity's own `UnityMain` thread loop while the host main thread services `executeMainThreadJobs()` and `ALooper`).
- On shutdown: `nativePause()` → `nativeDone()` → `nativeApplicationUnload()`.

### 4.3 Captured `RegisterNatives` Surface (63 methods across 14 classes)
- **`com/unity3d/player/UnityPlayerForActivityOrService` (20)**: `nativeConfigurationChanged`, `nativeRender`, `nativePause`, `nativeResume`, `nativeDone`, `nativeMemoryUsageChanged`, `nativeFocusChanged`, `nativeOrientationChanged`, `nativeRecreateGfxState`, `nativeSendSurfaceChangedEvent`, `nativeOnApplyWindowInsets`, `nativeReportKeyboardConfigChanged`, `nativeSetInputArea`, `nativeSetKeyboardIsVisible`, `nativeSetInputString`, `nativeSetInputSelection`, `nativeSoftInputClosed`, `nativeSoftInputCanceled`, `nativeSoftInputLostFocus`, `nativeGetNoWindowMode`
- **`com/unity3d/player/UnityPlayer` (9)**: `initJni`, `nativeApplicationUnload`, `nativeInjectEvent`, `nativeUnitySendMessage`, `nativeIsAutorotationOn`, `nativeMuteMasterAudio`, `nativeSetLaunchURL`, `permissionResponseToNative`, `nativeHidePreservedContent`
- **`com/unity3d/player/ReflectionHelper` (4)**: `nativeProxyInvoke`, `nativeProxyFinalize`, `nativeProxyLogJNIInvokeException`, `nativeProxyJNIFreeGCHandle`
- **`bitter/jnibridge/JNIBridge` (1)**: `invoke`
- **No-op / auxiliary (29)**: `UnityAccessibilityDelegate` (13), `Camera2Wrapper` (3), `GoogleARCoreApi` (3), `HFPStatus` (2), `NativeLoader` (2), `UnityPlayerForGameActivity` (2), `AudioVolumeHandler` (1), `OrientationLockListener` (1), `SoftInputProvider` (1), `UnityCoreAssetPacksStatusCallbacks` (1)

---

## 5. Class Implementation Priority Matrix

### Tier 1 — Mandatory Core (Must Implement Real Logic)
| Class | Key Methods / Fields | Backing Implementation |
| --- | --- | --- |
| `com/unity3d/player/UnityPlayer` & `UnityPlayerForActivityOrService` | `currentActivity`, `loadLibrary`, `executeMainThreadJobs`, `getNetworkConnectivity`, `showSoftInput`, `hideSoftInput`, `setSoftInputStr`, `getLaunchURL` | Rust `unity.rs` + SDL3 text input |
| `com/unity3d/player/ReflectionHelper` & `bitter/jnibridge/JNIBridge` | `getConstructorID`, `getMethodID`, `getFieldID`, `getFieldSignature`, `newProxyInstance`, `newInterfaceProxy` | Rust `ClassRegistry` + `Proxy` dispatch |
| `android/content/Context` & `android/app/Activity` & `OverrideUnityActivity` | `getPackageName`, `getFilesDir`, `getCacheDir`, `getExternalFilesDir`, `getAssets`, `getResources`, `getSharedPreferences`, `getSystemService`, `getWindowManager`, `getApplicationInfo`, `getPackageCodePath` | Host data dir + APK zip `AssetManager` |
| `android/content/res/AssetManager` | `open`, `list` (native `AAssetManager_fromJava` returns our existing ScarletNX `AAssetManager*`) | Reuse `hle_assets.c` |
| `android/content/SharedPreferences` & `$Editor` | `getString`, `getInt`, `getBoolean`, `put*`, `apply`, `commit` | JSON/KV file in data dir |
| `android/view/Display` & `android/content/res/Configuration` & `android/view/View` | `getRealMetrics`, `getRotation`, `getRefreshRate`, `orientation`, `screenWidthDp`, `screenHeightDp`, `densityDpi` | Live SDL3 window metrics |
| `android/view/MotionEvent` & `android/view/KeyEvent` | `getAction`, `getActionMasked`, `getPointerCount`, `getPointerId`, `getX`, `getY`, `getSource`, `getKeyCode`, `getUnicodeChar` | Direct struct fields from SDL3 events |
| `android/media/MediaCodec` & `MediaFormat` & `BufferInfo` & `Image` & `MediaCodecInfo$VideoCapabilities` | `createDecoderByType`, `configure`, `start`, `dequeueInputBuffer`, `queueInputBuffer`, `dequeueOutputBuffer`, `getInputBuffer`, `getOutputImage`, `releaseOutputBuffer`, `stop`, `release` | Direct call into existing FFmpeg `mediacodec_jni.c` |
| `android/media/AudioManager` | `getProperty("PROPERTY_OUTPUT_SAMPLE_RATE" / "FRAMES_PER_BUFFER")`, `getStreamVolume`, `getStreamMaxVolume` | Return `"48000"` / `"256"` |
| `android/os/Build` & `Build$VERSION` & `java/util/Locale` & `java/lang/String` | `MODEL`, `MANUFACTURER`, `SDK_INT=36`, `SUPPORTED_ABIS=["arm64-v8a"]`, `Locale.getDefault()` | Static constants |
| `net/gree/unitywebview/CWebViewPlugin` | `Init`, `Destroy`, `LoadURL`, `SetVisibility`, `SetMargins`, `EvaluateJS`, `AddCustomHeader`, `forceBringToFront` | Direct Unix socket to `scripts/webview_helper.py` + callback via `UnityPlayer.nativeUnitySendMessage` |
| `jp/co/cygames/sdpathgetter/SDPathGetter` & `TimeNativePlugin` & `CloseApp` | Storage path queries, monotonic/wall time, clean exit | Direct Rust stdlib |

### Tier 2 — Safe No-Op / Default Return Stubs
- `com/unity3d/player/UnityAccessibilityDelegate`, `GoogleARCoreApi`, `Camera2Wrapper`, `HFPStatus`, `OrientationLockListener`
- `com/adjust/sdk/*`, `com/facebook/*`, `com/google/android/gms/*`, `jp/co/cygames/iabplugin/*`
- `jp/co/cygames/androidroot/CheckApp`, `jp/co/cygames/emulatordetector/*` (return clean non-root / normal device defaults, or run under `bwrap` sandbox)

---

## 6. Phased Implementation Plan

1. **Phase 1 — `jni_fake` Core Crate (`jni_fake/`)**:
   - Build `JavaVM` / `JNIEnv` C ABI vtables, handle table, `JString`/`JArray`/`JDirectBuffer`, and `ClassRegistry`.
   - Unit-test calling `JNIEnv` functions from C.
2. **Phase 2 — Boot `libil2cpp.so` + `libunity.so` `JNI_OnLoad` without JVM**:
   - Wire `jni_fake` into ScarletNX's `bridge/jni.c` behind a compile/runtime flag (`--no-jvm` or `SNX_JNI_FAKE=1`).
   - Verify all 63 `RegisterNatives` bind cleanly and `UnityMain` initializes GLES3 over Vulkan.
3. **Phase 3 — MediaCodec + Input + C# `ReflectionHelper` + WebView**:
   - Connect `MediaCodec` directly to FFmpeg, `MotionEvent`/`KeyEvent` to `nativeInjectEvent`, `ReflectionHelper` to `ClassRegistry`, and `CWebViewPlugin` to `webview_helper.py` + `nativeUnitySendMessage`.
   - Verify full boot → Cygames splash → Title Screen → Login → World Map → Battle with **zero OpenJDK**.
4. **Phase 4 — Portability & Packaging**:
   - Package single-binary Linux x86_64 release (no JDK 21 required) and test on Surface Go 2 (8 GB RAM).
