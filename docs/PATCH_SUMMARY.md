# Patch Summary (`patches/scarletnx-priconne.patch`)

Base upstream commit: `scarletnx/ScarletNX@f105a00ce86a613e1e112bde9ae2fcbd2590915b`

## Compatibility Layer & Android Framework
1. **`Package.java`**: Skip `<queries>...</queries>` blocks when parsing `AndroidManifest.xml` so `<provider>` declarations inside `<queries>` are not mistakenly instantiated as app `ContentProvider`s.
2. **`GameManager.java` / `GameState.java`**: Add Android 12+ stubs required by Unity 6 `UnityMain` initialization.
3. **`hle_posix.c`**: Guard `dup2(oldfd, 1|2)` to prevent `stderr -> pipe -> __android_log_write -> stderr` self-deadlock in native logging plugins.
4. **`hle.h` / `hle_android.c` / `render.c` / `Window.java`**: Lazily initialize thread-local `ALooper` in `ALooper_forThread()`, track `ALooper_addFd` guest callbacks, and dispatch them inside `native_poll()`.
5. **`Environment.java`**: Add `isExternalStorageRemovable(File)` and `isExternalStorageEmulated(File)` overloads.
6. **`jni.c`**: Recover unrecorded `jmethodID` signatures in `jni_variadic` via `ToReflectedMethod`, and safely return `0` on `NULL` `jmethodID` instead of aborting.
7. **`AssetManager.java`**: Resolve built-in `android` framework `string`/`integer`/`color`/`style` resources (such as `android:string/ok`) in `getResourceIdentifier()`, fixing Unity 6 SoftInput dialog creation.
8. **`PixelCopy.java`**: Add `android.view.PixelCopy` and `OnPixelCopyFinishedListener` stub for clean `UnityPlayer.surfaceDestroyed` shutdown.
9. **`hle_libc.c`**: Implement `memrchr` HLE.

## Multimedia (Video, Audio, WebView)
10. **`mediacodec_jni.h` / `mediacodec_jni.c` / `MediaCodec.java` / `MediaCodecInfo.java`**: FFmpeg-backed (`libavcodec` + `libswscale`) H.264/VP8/VP9 decoder outputting 3-plane `YUV_420_888` `Image`s with a 32-frame output FIFO, `thread_count=4`, and NASM x86_64 SIMD assembly (`SNX_FFMPEG_ASM=ON`).
11. **`hle_sles.c`**: OpenSL ES HLE parsing `SLDataFormat_PCM`, outputting real PCM audio via SDL3 Audio (`SDL_OpenAudioDeviceStream`), and pacing `SLAndroidSimpleBufferQueueItf` callbacks with `CLOCK_MONOTONIC` `clock_nanosleep` at the exact buffer duration for accurate A/V sync.
12. **`WebView.java` / `WebSettings.java` / `WebChromeClient.java` / `JsPromptResult.java`**: Complete `CWebViewPlugin` API coverage and pure-Java Unix Domain Socket client connecting to the host-side GTK 4 + WebKitGTK 6.0 helper (`scripts/webview_helper.py`) with `window.Unity.call(msg)` JS bridge and custom URL scheme interception.

## Graphics & Performance
13. **`gles2.c`**: Report `G2_UNITS` (32) consistently for `GL_MAX_TEXTURE_IMAGE_UNITS`, `GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS`, and `GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS`.
14. **`gl_program.c`**: Two-pass uniform location assignment placing all sampler uniforms at low locations (`0, 1, 2, ...`) before non-sampler uniforms, resolving Unity 6 `OpenGL Error: Invalid texture unit!` black textures on large shaders.
15. **`library.c`**: Enable `SNX_USE_ARENA_LOAD` (`arena_load` via `snx_code_loader`, `.x64.objs` cache) on Linux x86_64 to eliminate per-block `snx_link` + `memfd_create` + glibc `dlopen()` $O(N^2)$ stalls and reduce JIT cache size by ~16–20×.

## Desktop Integration
16. **`main.c` / `render.c`**: Auto-detect host primary display aspect ratio on startup, map Maximize (`SDL_EVENT_WINDOW_MAXIMIZED`) and `F11` / `Alt+Enter` to fullscreen toggle, scale mouse & touchscreen (`SDL_EVENT_FINGER_*`) coordinates to the active Android `ANativeWindow`, and handle `SDL_EVENT_WINDOW_DISPLAY_CHANGED` / `SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED` across multi-monitor setups.
