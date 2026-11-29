# Priconne_X86

Containerless ARM64-to-x86_64 static/on-demand recompilation compatibility layer, Bubblewrap (`bwrap`) Android VFS sandbox, and desktop integration patchset built on top of [ScarletNX](https://github.com/scarletnx/ScarletNX) to run Android Unity 6 ARM64 apps (verified with *Princess Connect! Re:Dive* TW v6.0.1) natively on Linux x86_64 — without Waydroid, Android containers, or virtual machines.

> **繁體中文簡介**：無容器 Linux x86_64 靜態／即時 ARM64 轉譯相容層與沙盒整合框架，基於 ScarletNX 補齊 Unity 6／CRIWARE／OpenSL ES／FFmpeg MediaCodec／WebKitGTK WebView／x86_64 Arena JIT 載入器與多螢幕全螢幕支援，不需 Waydroid 或安卓模擬器即可在桌面 Linux 原生運行。

---

## Features / 核心功能

- **Containerless Android VFS Sandbox (`scripts/run_sandboxed.sh`)**:
  - Uses `bubblewrap` (`bwrap`) to provide a clean virtual Android rootfs (`/system`, `/vendor`, `/product`, `/apex`, `/data`, `/sdcard`) and sanitized Android `PATH`, preventing Linux host binaries from leaking into the guest environment.
  - Passes through hardware Vulkan GPU (`/dev/dri`, `/sys/dev/char`, `/sys/devices`, `/sys/bus/pci`), Wayland/X11, PipeWire/PulseAudio, and pure-Cairo `libdecor-cairo` window decorations.
- **Hardware-Accelerated Rendering & GLES 3.1 Compatibility**:
  - GLES 3.1 over Vulkan with sampler-first uniform location assignment (`gl_program.c`), fixing Unity 6 `OpenGL Error: Invalid texture unit!` black textures on shaders with >32 uniforms.
  - Bumps per-stage `GL_MAX_TEXTURE_IMAGE_UNITS` to 32 (`G2_UNITS`).
- **Real FFmpeg H.264 / VP8 / VP9 `MediaCodec` (`mediacodec_jni.c`)**:
  - Software-decoded YUV420P frames backed by FFmpeg (`libavcodec` + `libswscale`) with a 32-frame output FIFO (no dropped keyframes on `AVERROR(EAGAIN)`, exact EOS draining), `thread_count=4`, and x86_64 SIMD assembly (`SNX_FFMPEG_ASM=ON`, runtime `cpuid` dispatch — works on non-AVX2 CPUs such as Pentium Gold 4425Y / Surface Go 2).
- **Real SDL3 Audio OpenSL ES & Exact A/V Sync (`hle_sles.c`)**:
  - Parses `SLDataFormat_PCM` from `CreateAudioPlayer`, streams PCM audio directly to PipeWire/PulseAudio via SDL3 Audio (`SDL_OpenAudioDeviceStream`), and paces `SLAndroidSimpleBufferQueueItf` callbacks with `CLOCK_MONOTONIC` `clock_nanosleep` for smooth CRIWARE A/V synchronization.
- **Host-Side WebKitGTK 6.0 `WebView` Bridge (`scripts/webview_helper.py` + `WebView.java`)**:
  - Runs GTK 4 + WebKitGTK 6.0 on the host over a single Unix Domain Socket mounted into `bwrap`, keeping the sandbox clean with zero cross-distro ABI coupling.
  - Supports custom HTTP headers, User-Agent, `evaluateJavascript`, custom URL scheme interception (`unity:`), and `window.Unity.call(msg)` (`net.gree.unitywebview.CWebViewPlugin`).
- **x86_64 In-Memory Arena JIT Loader (`library.c`)**:
  - Enables `arena_load` (`snx_code_loader`) on Linux x86_64, eliminating per-block `snx_link` + `memfd_create` + glibc `dlopen()` $O(N^2)$ stalls and shrinking disk JIT cache size by ~16–20× (single shared `rtlib` instead of duplicating it into every 64 KB `.so` block).
- **Desktop UX & Multi-Monitor / Touch Support (`main.c`, `render.c`)**:
  - Automatically matches the host primary monitor's aspect ratio on startup (16:9, 16:10, 3:2, etc.).
  - Clicking Maximize enters fullscreen; `F11` or `Alt+Enter` toggles fullscreen/windowed mode.
  - Maps mouse and touchscreen (`SDL_EVENT_FINGER_*`) coordinates dynamically to the active Android `ANativeWindow` across mixed-DPI multi-monitor setups.

---

## Requirements / 環境需求

- **OS**: Linux x86_64 (tested on Fedora 45 Workstation & Ubuntu 25.10)
- **Runtime**:
  - `bubblewrap` (`bwrap`)
  - OpenJDK 21+ (`java` / `javac`)
  - Vulkan-capable GPU driver (Intel ANV, AMD RADV, NVIDIA)
  - Python 3 + `PyGObject` + `GTK 4` + `WebKitGTK 6.0` (optional, for in-game WebView announcements/comics)
- **Build**:
  - `cmake`, `ninja`, `clang`/`clang++`, `llvm-config` (LLVM 20–22), Rust toolchain (`cargo`), `nasm` (recommended for FFmpeg SIMD), `git`

---

## Quick Start / 快速開始

1. **Clone this repository**:
   ```bash
   git clone https://github.com/andyching168/Priconne_X86.git
   cd Priconne_X86
   ```

2. **Fetch upstream ScarletNX, apply patches, and build `scarletnx-android`**:
   ```bash
   ./scripts/setup_and_build.sh
   ```

3. **Run with the native Rust GUI Launcher (recommended)**:
   ```bash
   cd launcher && cargo build --release
   ./target/release/priconne-x86-launcher
   ```
   Or launch directly from the command line with your own legally obtained APK / XAPK:
   ```bash
   ./scripts/run_sandboxed.sh /path/to/your_app.xapk --jit-opt=0
   ```
   - JVM-free (experimental): pick 「全原生」 in the launcher, or run with `SNX_JNI_FAKE=1`. `setup_and_build.sh` builds the required `libjni_fake.so`; the build itself still needs a JDK.
   - Use `--jit-opt=0` for fast on-demand compilation when exploring new screens, or `--jit-opt=1` for higher steady-state throughput once cached.
   - Press `F11` or `Alt+Enter` (or click Maximize) to toggle fullscreen.

---

## Repository Structure / 專案結構

- `launcher/` — Native Rust GUI launcher (`eframe` / `egui`, Wayland + X11, CJK font support, JIT cache manager, live log viewer, one-click `.desktop` shortcut).

- `patches/scarletnx-priconne.patch` — Unified patchset against upstream ScarletNX commit `f105a00ce86a613e1e112bde9ae2fcbd2590915b`.
- `scripts/setup_and_build.sh` — Reproducible build script (clones upstream ScarletNX, applies patch, builds Android runtime).
- `scripts/run_sandboxed.sh` — Bubblewrap Android VFS sandbox launcher + WebView helper lifecycle manager.
- `scripts/webview_helper.py` — Host-side GTK 4 + WebKitGTK 6.0 Unix socket helper for `android.webkit.WebView`.
- `docs/PATCH_SUMMARY.md` — Technical summary of all compatibility-layer and performance patches.

---

## License & Legal Notice / 授權與免責聲明

- All original files in this repository (scripts, WebView helper, documentation, and patch files) are licensed under the **MIT License** — see [LICENSE](LICENSE).
- Upstream **ScarletNX** is fetched separately by `scripts/setup_and_build.sh` and is licensed under **GPL-3.0-or-later**. When patches are applied to ScarletNX and compiled into binaries, the resulting combined binaries are subject to ScarletNX's GPL-3.0-or-later license.
- **No proprietary assets included**: This repository contains **zero** game binaries, APKs, XAPKs, textures, audio, or copyrighted game data. Users must provide their own legally obtained APK/XAPK files. This project is an independent open-source interoperability research project and is not affiliated with Cygames, So-net, or Unity Technologies.
