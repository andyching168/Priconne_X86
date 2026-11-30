# Switch Homebrew 移植可行性研究

> 狀態：研究筆記（2026-11-30 更新：加入社群現況調研），尚未動工。
> 目標：把 Unity 6 IL2CPP Android 遊戲（Priconne TW v6.0.1）做成 Atmosphère 下的 `.nro`，跑在 Switch 上（Tegra X1，4× Cortex-A57，4 GB）。

## 結論先講

**做得到，而且社群在 2026 年已經把兩大風險都解掉了：**

1. **GPU**：NVK（Mesa 的 Vulkan driver）已經移植到 libnx（[mesa-switch]、[nxvk]），Vulkan 1.3／1.4，有 `VK_NN_vi_surface` swapchain。換句話說，**ScarletNX bridge 的「GLES over Vulkan」那條路可以原封不動搬過去**，不用重寫 GPU 後端。
2. **CPU**：已經有人把 **arm64 Unity IL2CPP 的 Android 版直接在 Switch 上原生執行**，不翻譯也不 JIT。例如 [theroom4_nx]（Unity 2021/2022 IL2CPP）和 [aota_nx]，都屬於 fgsfds／TheOfficialFloW 的 so-loader 系譜，而且裡面還有一個叫 `jni_fake` 的模組。

所以先前的難度評估要大幅下修：

| 項目 | 舊評估 | 新評估 | 原因 |
| --- | --- | --- | --- |
| GLES → Switch GPU | 🔴 高 | 🟡 中 | NVK on libnx 已存在；剩下的風險是 X1 上 NVK 不符合規範造成的 bug |
| 可執行記憶體 | 🟠 中高 | 🟢 低 | so-loader 已經示範 `svcMapProcessCodeMemory` + `svcSetProcessMemoryPermission` 的做法 |
| CPU 執行方式 | 先走 recompiler | **改成原生直跑** | 原生直跑已被證明可行，而且 A57 很弱，JIT 負擔不起 |
| GC / signal | 🟠 中 | 🟡 中低 | theroom4_nx 讓 Boehm GC 照常跑，配合合成的 `/proc/self/maps` 和 futex 模擬 |
| 其餘子系統 | – | 不變 | 見下文 |

## 1. 社群現況（2026-11 調研）

### GPU driver

| 專案 | 內容 | 重點 |
| --- | --- | --- |
| [mesa-switch] (etonedemid) | Mesa 26.2.3，NVK Vulkan 1.3 + nouveau GL/EGL | 透過 libnx nvservices 操作 GPU（沒有 DRM）。Sascha Willems 的 sample 過了 79/84。**已知問題：compute shader 的 storage image 寫入會 fault**，所以 image copy 改走 copy engine。nouveau GL 在 Mesa 26 上測試時畫面全黑 |
| [nxvk] (PalindromicBreadLoaf / nx-mod) | Mesa 26.2.2，NVK Vulkan 1.4，加上 **Zink** 提供 GL 4.5 / **GLES 3.2** | 有[預編 portlib][nxvk-rel]，用 `pkg-config nxvk` 連結。**必須 `setenv("NVK_I_WANT_A_BROKEN_VULKAN_DRIVER","1")`**，否則不肯建立 device。swapchain 是 zero-copy scanout，建議 `minImageCount=3`。新增的檔案是 GPL-2.0-or-later 並靜態連結（與 GPL-3 相容） |
| devkitPro switch-mesa | 舊版 Mesa（20.x）nouveau，GL 4.3 / GLES 3.x | 官方 portlib，最穩定，也是 so-loader 系列 port 在用的 |
| [deko3d] | devkitPro 的低階 API（從 NVN 反推而來） | 效能最好，但要自己寫後端，shader 也得經過 SPIR-V → GLSL → DKSH 轉換 |

實際效能數據：
- [vpnx]（Visual Pinball）：NVK 約 28 fps，GLES（switch-mesa）約 21 fps，載入時間 7 秒對 45 秒。
- [gow-collection-nx]：deko3d 和 NVK 兩種 renderer 都有，NVK 在 720p 約 45–60 fps。

結論：**NVK 已經是實用等級，而且比 switch-mesa 的 GL 快。**

### Android .so → Switch 原生 loader

| 專案 | 遊戲 | 做法 |
| --- | --- | --- |
| [theroom4_nx] (MIT，已封存) | The Room: Old Sins，Unity IL2CPP arm64 | 見下方說明 |
| [aota_nx] | Tyrion Cuthbert，Unity IL2CPP | 同一系譜；`-mtp=soft`；SDL2 + GLES，**可選用 NVK**；有 AAudio/OpenSL shim、FFmpeg。沒有授權條款 |
| [lswtfa_nx]、[sonic_runners_adventure_nx] | 非 Unity 的 arm64 遊戲 | 以 fgsfds 的 max_nx 為基礎，都是 MIT |

theroom4_nx 的做法：
- **載入**：`virtmemFindCodeMemory` 加上 reservation，把 segment 複製進去後用 `svcMapProcessCodeMemory` 映射，再用 `svcSetProcessMemoryPermission` 先設 RX、再設 RW（kernel 禁止頁面從 W 直接轉成 X）。沒有用 libnx `jit`。
- **改 code**：`svcMapProcessMemory` 建一個暫時的別名映射再寫入。
- **TLS**：每條執行緒呼叫 `install_bionic_tls()`。
- **GC**：Boehm 照常跑，靠合成的 `/proc/self/maps`，futex 則用 libnx Mutex/CondVar 模擬（無限等待被限制在 16 ms）。
- **記憶體**：mmap 由一個 256 MB 對齊的 arena 模擬，`sysconf(_SC_PHYS_PAGES)` 對 Unity 回報 512 MB，並預留一段 heap 給 Mesa。另外發現 `svcMapPhysicalMemory` 在沒有 system resource 時會失敗。
- **檔案**：第一次啟動時把 `assets/` 打包成單一 pack，因為 FAT 上讀大量小檔太慢。
- **時間**：Unity 的 `TimeManager::Update` 需要 hook 掉時間凍結的問題，而且 patch 只適用特定 libunity build。

這些都是「一款遊戲一個 wrapper」的做法，裡面有大量寫死的 offset。**我們的優勢在於 ScarletNX bridge 和 `jni_fake` 是通用的，而且已經讓 Unity 6 跑起來了。**

### 其他

- **SDL3**：官方的 Switch port 只給有 Nintendo NDA 的開發者，**homebrew 只有 switch-sdl2 能用**。mesa-switch 也提到 SDL3 的 SDL_GPU 跑在 NVK 上會掛掉。
- [scct-nx]：Xbox 遊戲 static recompile 後用 NVK 繪圖；著色器第一次執行時編譯，之後快取在 `shaders.vkb`。
- 以上所有 port 都**要求 title takeover**，applet 模式記憶體不夠。

## 2. CPU：遊戲的 .so 能不能在 A57 上跑？

用 `llvm-objdump` 掃過 `work/apk_arm64/lib/arm64-v8a/*.so`（TW v6.0.1）：

| 檔案 | LSE atomics | RDM/DotProd/RCPC | PAC/BTI | 直接 `svc` | `mrs ID_AA64*` | `TPIDR_EL0` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| libunity.so | 32 | 0 | 2276 | 0 | 6 | 4745 |
| libil2cpp.so | 19 | 0 | 3867 | 0 | 6 | 3444 |
| libcri_ware_unity.so | 0 | 0 | 0 | 0 | 0 | 1820 |
| libsigner.so | 2 | 0 | 14 | 0 | 5 | 123 |
| libunienc_c.so | 12 | 0 | 189 | 0 | – | – |

- **LSE**：全部是 outline atomics，由 `getauxval(AT_HWCAP)` 設定的 flag 控制。HLE 回報不支援就會走 LL/SC，**ARMv8.0 可以跑**。
- **PAC/BTI**：屬於 hint 空間，在 v8.0 上就是 NOP。
- **沒有直接 `svc`**：系統呼叫全部經過 bionic。
- **`mrs ID_AA64ISAR0_EL1` 等**：原生直跑時，**EL0 讀這些暫存器在 Horizon 上會觸發例外**，必須在載入時 patch 掉（改成 `mov xN, #0` 之類），或者確保它們只在 `HWCAP_CPUID` 為真時才會執行。
- **`TPIDR_EL0`**：bionic TLS。theroom4_nx 的實作證明它可以直接使用，每條執行緒自己安裝 bionic TLS 區塊就行。

### 路線：原生直跑 + 重用 ScarletNX HLE（混合式）

ScarletNX 的 HLE 函式簽名是 `void fn(CPU* c, void* host_fn)`，例如 `hle_pass` 從 `X(0..7)` 讀參數。原生直跑時，**每個 import 配一段小 asm thunk**：
1. 把 x0–x7、v0–v7、sp 存進一個 thread-local 的 `CPU` 結構；
2. 呼叫原本的 adapter；
3. 把 `X(0)`、`V(0)` 寫回暫存器後 `ret`。

這樣 `hle_*.c`（libc/posix/EGL/OpenSL/zlib/ICU/…）和 `gles2*.c`（GLES over Vulkan，這次跑在 NVK 上）都能整包重用。host → guest 的呼叫（`JNI_OnLoad`、native method、thread start）原本要經過 dispatch loop，在這裡直接當成 C 函式指標呼叫即可。

recompiler 留作 fallback，用在除錯（單步、trace）或真的需要模擬的指令上，但先不移植。

## 3. GPU：沿用 GLES over Vulkan，底層換成 NVK

- `gles2*.c` → `gles_vk.c` → **nxvk／mesa-switch 的 NVK**，WSI 用 `vkCreateViSurfaceNN(nwindowGetDefault())`，取代 SDL3 視窗。
- **compute shader 的風險（已查）**：`gles_expand.comp` 是 buffer → buffer，之後再用 transfer 複製進 image，沒有問題。`gles_rgb.comp` 則用 `imageStore` 寫 `rgba8 image2D`。mesa-switch 回報的 fault 出在 **driver 內部**用 compute 做的 image copy，並說明「app 自己的 storage image 可以用」，所以風險偏低。萬一真的出事，`gles_rgb` 可以改成跟 `gles_expand` 一樣先寫 buffer、再 transfer。
- **Plan B**：guest 的 GLES 直接 passthrough 給 nxvk 的 Zink GLES 3.2，或 switch-mesa 的 nouveau。so-loader 系列 port 都是這樣做的。
- shader 編譯造成的卡頓：NVK 的 pipeline cache 要寫到 SD 卡上。

## 4. `jni_fake`

- 沒有任何 crate 依賴，很好移植。
- Rust 在 Switch 只有 `aarch64-nintendo-switch-freestanding`（tier 3，`no_std`）。
- `std` 用到的地方：`sync`（22 處）、`collections`、`fs`、`thread::sleep`、`env`、`os::unix::net`（WebView socket）、`process::id`。
- 做法：改成 `no_std + alloc`，鎖用 spin lock 或 libnx mutex 的 FFI，`fs`/`env`/`time` 抽成一層由 C 側（newlib）實作；WebView 改用 libnx web applet，或者直接停用。

## 5. 其他子系統

- **host.c**：加一個 `__SWITCH__` 分支。code window 用 `virtmemFindCodeMemory` + reservation；記憶體檢查改用 `svcQueryMemory`；epoll 改成 `poll()`。mmap 參考 theroom4_nx 的 arena 做法。
- **執行緒**：用 libnx pthread，每條執行緒建立時安裝 bionic TLS。application 能用 3 個核心。
- **記憶體**：一定要 title takeover，並預留一段 heap 給 NVK。Priconne 在 Android 上大約用 1.5–2.5 GB；`_SC_PHYS_PAGES` 回報多少要實測。
- **檔案**：路徑重寫到 `sdmc:/switch/priconne/...`。下載的資料有十幾 GB 的小檔，**SD 卡小檔 I/O 很可能成為瓶頸**，可以參考 asset pack 的做法，但遊戲的下載快取是動態寫入的，不能直接套用。
- **網路**：UnityWebRequest 用的是 libunity 自帶的 curl + mbedtls，只需要 socket HLE。
- **音訊**：`hle_sles.c` 從 SDL3 改成 switch-sdl2，或直接用 `audout`。
- **影片**：switch-ffmpeg 軟解。
- **輸入**：hid touch → `MotionEvent`。

## 6. 建議里程碑（修訂版）

1. **M0 – NVK smoke test** ✅（2026-11-30，實機，title takeover 模式，`switch/nvk_smoke`）：結果見下方。
2. **M1 – 原生 loader** ✅（2026-11-30，實機，`switch/m1_loader`）：通用的 Horizon .so loader 加上 bionic TLS。結果見下方。
   **M1b** ✅（2026-11-30，實機）：原生 bionic 相容層 `switch/bionic/`。結果見下方「M1b 實測結果」。
3. **M2 – GLES 三角形** ✅（2026-11-30，實機，`switch/m2_gles`）：NDK 風格的 GLES3 小程式，走 ScarletNX 的 `hle_egl.c`／`gles2*.c` → NVK。結果見下方「M2 實測結果」。
4. **M3 – jni_fake no_std** ✅（2026-11-30，實機，`switch/m3_jni_fake`）：`jni_fake` 改成零外部依賴的 `no_std + alloc`，交叉編譯至 `aarch64-nintendo-switch-freestanding` 並在實機驗證。結果見下方「M3 實測結果」。
5. **M4 – Unity 6 開機** ✅（2026-11-30，實機，`switch/m4_unity`）：Unity 6 + IL2CPP + Boehm GC + GLES3/NVK + 觸控輸入全部跑起來，已進入遊戲 UI（通知設定視窗與觸控光環特效），`trap_hits=0`。結果見下方「M4 實測結果」。
6. **M5 – 音訊、影片、網路、登入**。

### M0 實測結果

nxvk 26.2.2 portlib，在實機上以 title takeover 模式執行，經 nxlink 傳送（`switch/deploy.sh`）：

- **裝置**：`NVIDIA Tegra X1 (NVK gm20b)`，回報 Vulkan 1.4，只有 1 個 queue family（graphics + compute + transfer，可 present）。
- **記憶體**：process 總共 3189 MiB，但 libnx 一開始就把 heap 全拿走了（used 3185 MiB）。GPU heap 回報 2391 MiB。**這兩者來自同一個實體記憶體池**，之後要用 `__nx_heap_size`／預留的方式切出 GPU 的份。
- **兩個 compute 測試都 PASS**：`imageStore` 寫入 rgba8 storage image（`gles_rgb.comp` 的路徑），以及 buffer → buffer（`gles_expand.comp` 的路徑），讀回後全部正確。
- **畫面**：dynamic rendering 輸出到 `VK_NN_vi_surface` 的 swapchain，1280×720，3 張 image，zero-copy，FIFO 模式穩定 **60.0 fps**。
- **pipeline 編譯**：簡單 shader 約 3–7 ms。Mesa 的 shader cache 會寫到 `sdmc:/switch/mesa_shader_cache/`。
- **ScarletNX 用到的 extension**：`depth_clip_control`、`index_type_uint8`、`extended_dynamic_state3`、`vertex_input_dynamic_state`、`custom_border_color`、`robustness2`、`graphics_pipeline_library`、`shader_object` 都有。缺 `fragment_shader_interlock`，但它是可選的。
- **貼圖格式**：
  - ASTC_LDR=1 且 BC=1，是硬體支援。
  - **`textureCompressionETC2=0`**，但格式查詢卻回報 ETC2 可以 sampled。ScarletNX 沒有 ETC2 的 CPU 解碼備援，所以如果遊戲的貼圖是 ETC2，就要補解碼，或者實測看看不開 feature 直接用行不行。
  - `R8G8B8_UNORM` 不支援，這正是 `gles_rgb.comp` 存在的原因，而且已經測試通過。

### M1 實測結果

先查了遊戲本身的 .so（TW v6.0.1）：全部只用 RELA relocation，類型只有 `RELATIVE`、`ABS64`、`GLOB_DAT`、`JUMP_SLOT` 四種；沒有 `PT_TLS`，沒有 RELR 或 Android 的 APS2 壓縮格式；全部是 `BIND_NOW`，segment 對齊 16 KB。libil2cpp.so 約有 97.5 萬筆 relocation。

loader（`switch/m1_loader/source/so_loader.c`）的做法：
1. 把 segment 排進 heap buffer，套用 relocation。
2. 用 `svcMapProcessCodeMemory` 移到 `virtmemFindCodeMemory` 找到的位址。
3. 依 segment 逐頁設定權限，順序是先 RX，再 R，最後 RW。
4. 找不到的 import 導到該 module 自己的 trap stub（`movz w17,#i; b common`），它會記下名字並回傳 0。
5. 卸載時用 `svcUnmapProcessCodeMemory` 歸還記憶體。

實機上 20/20 PASS：
- **`TPIDR_EL0` 會被保存**：6 條執行緒分在核心 0–2，各做 3000 次 yield 或 sleep，沒有任何一次遺失。這代表 bionic TLS 可以直接用 `TPIDR_EL0`，不需要 `-mtp=soft` 這類變通。
- **bionic 的 stack protector 可以運作**：它讀 `[tp+0x28]`，主執行緒和第二條執行緒都正常。
- **呼叫與 relocation**：PLT import、varargs（`snprintf` 帶 int、字串、double、long long）、double 參數與回傳值、host 的 `qsort` 回呼 guest 的比較函式、guest 呼叫 host 傳來的函式指標、`GLOB_DAT` 指向 host 的資料、`RELATIVE` 的函式表和字串表、`DT_INIT_ARRAY`、trap stub，全部正確。
- **errno**：bionic 的 `__errno` 和 newlib 的 `__errno` 簽名相同，可以直接共用。
- **速度**：libguest.so 從載入到可以呼叫約 3 ms，其中 relocation 只占 107 µs。

**遊戲本身的 .so（只載入，不執行）**：七個檔案全部載入成功。

| 檔案 | 大小 | 總耗時（含 SD 讀取） | relocation 耗時 | relocation 數 | import 數 | 已用 host shim 解決 | 未解析 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| libil2cpp.so | 138 MiB | 1900 ms | 154 ms | 978,278 | 283 | 36 | 247 |
| libunity.so | 26 MiB | 476 ms | 65 ms | 52,266 | 427 | 36（另有 31 個 weak 留空） | 360 |
| libcri_ware_unity.so | 2 MiB | 74 ms | 35 ms | 6,997 | 171 | 27 | 144 |
| libnative.so | 2 MiB | 44 ms | 12 ms | 3,544 | 182 | 33 | 149 |

把全部 .so 合起來，不重複的未解析 symbol 共 **475 個**，清單在 `docs/switch_unresolved_imports.tsv`。

- **依類別**：
  - string/locale 69
  - pthread 52
  - stdio（`FILE*`）45
  - libandroid 40
  - libm 38
  - POSIX 檔案／記憶體 37
  - EGL/GLES 35
  - mediandk 31
  - process/signal/env 29
  - network 29
  - 其他
- **ScarletNX 的 bridge 原始碼裡已經有其中 365 個（77%）的名字**，這些就是 M1b 要接 thunk 的對象。
- **剩下 110 個**以這幾類為主：mediandk（`AMediaCodec`/`AMediaExtractor`）、`AHardwareBuffer`、`ASensor`、`*_l` 系列的 locale 函式、`wcsto*`、`timer_create`、`getifaddrs`。

### M1b 實測結果：原生 bionic 相容層

**方向調整**：原本打算用 thunk 接 ScarletNX 的 `hle_*`，但沒有這樣做，改成自己寫一層原生的 bionic 相容層（`switch/bionic/`，MIT）。原因有兩個：

- ScarletNX 的 HLE handler 簽名是 `(CPU*, data)`。只要遇到需要回頭呼叫 guest 的地方（`qsort` 的比較函式、執行緒入口、`pthread_once`、各種 callback），都要經過 recompiler 的 dispatch loop。原生直跑時 guest 的函式指標本身就能直接呼叫，用 thunk 等於把這些路徑全部重寫一次。
- 它還會一併拖進 gnuabi kernel、網路堆疊、volk 這些依賴。

ScarletNX 處理的各種 ABI 差異（結構佈局、errno、flag、`rand` 序列等）仍然拿來當參考。

這一層共 **675 個 symbol**，分成三類：

- **直接用 newlib 的**：ABI 本來就一致的函式，像字串、ctype、寬字元、libm、setjmp、zlib。
- **自己寫的 shim**，處理 ABI 不同的地方：
  - **errno**：guest 有自己的 errno slot，數值用 Linux 的編號（newlib 從 35 開始就不一樣）。
  - **pthread**：mutex、cond、rwlock、sem 直接放在 bionic 原本的大小裡，用 libnx 的物件實作，所以 bionic 的靜態初始化（全 0、`0x4000`）可以直接用。執行緒用 libnx thread，依序分配到三個核心。futex 用 `svcWaitForAddress`／`svcSignalToAddress` 實作。
  - **stdio**：處理 `__sF` 和 `stdout`／`stderr` 這幾個資料 symbol。
  - **檔案**：
    - 路徑對應到 root 目錄。
    - open 和 fcntl 的 flag 從 Linux 的值轉成 newlib 的值。
    - `struct stat`、`dirent`、`statfs` 改用 bionic 的佈局。
    - `/proc/self/{cmdline,status,maps}`、`/proc/cpuinfo`、`/sys/.../cpu*` 這些檔案由這一層自己產生內容。
  - **時間**：clock id 轉成 Linux 的編號，`struct tm` 用 56 bytes 的版本，時區從主機的位置設定取得。
  - **mmap**：用 heap 模擬。
  - **dl\***：建在 so_loader 上，包含 `dladdr` 和 `dl_iterate_phdr`。
  - **auxv**：回報沒有 LSE、沒有 CPUID。
  - **其他**：Linux 編號的 sysconf、system property、liblog、`__cxa_atexit`、locale、FORTIFY 的 `_chk` 系列、`process_vm_readv`。
  - **`rand`**：照 bionic（NetBSD）的序列實作。
- **明確失敗的 stub**：網路、pipe、timer、fork 等目前還不支援的功能，直接回傳錯誤，不會回傳 0 讓 guest 以為成功。

**實機 42/42 PASS**。M1 原有的項目全部通過，另外新增的 17 項 bionic 測試如下：

| 測試項目 | 內容 | 結果 |
| --- | --- | --- |
| guest_threads | 4 條執行緒 × 2 萬次加鎖累加，加上 key destructor 和 once | 251 ms |
| guest_recursive | bionic 靜態遞迴 mutex 的初始化值 | — |
| guest_sem | sem 的等待與喚醒 | — |
| guest_tids | gettid 和 pthread_self | — |
| guest_files | 建檔、`stat`、`readdir`、`read`、`unlink`；`ENOTEMPTY`（39）和 `ENOENT`（2）轉換正確 | — |
| guest_streams | `stdout`／`stderr` | — |
| guest_mmap | 含 `MAP_FIXED`、`MADV_DONTNEED` | — |
| guest_dl | `dlopen`／`dlsym`／`dladdr`／`dl_iterate_phdr`；`libvulkan.so` 刻意找不到 | — |
| guest_system | auxv、sysconf、property、`strerror(110)`、fnmatch | — |
| guest_rand | `srand(1)` 後的序列和 bionic／glibc 一致（1804289383、846930886、1681692777） | — |
| guest_futex | 值不符時回 `EAGAIN`、逾時回 `ETIMEDOUT` | — |
| guest_setjmp | setjmp／longjmp | — |
| guest_proc | `/proc/self/cmdline`、`/proc/cpuinfo` | — |
| guest_cond_timeout | `pthread_cond_timedwait` 逾時回 110 | 實際等了 50 ms |
| guest_time | `usleep` 和 `localtime` | localtime 顯示 CST +8 |
| imports resolved | 所有 import 都有解析到 | — |
| guest errno | guest 有自己的 errno | — |

**遊戲的 .so 還剩多少未解析 import**（括號內是加上這層之前的數字）：

| 檔案 | 現在 | 之前 |
| --- | ---: | ---: |
| libmain | **0** | 7 |
| libil2cpp | **3** | 247 |
| libnative | **2** | 149 |
| libsigner | **1** | 56 |
| libunienc_c | 4 | 60 |
| libcri_ware_unity | 45 | 144 |
| libunity | 94 | 360 |

全部 .so 合計，原本 475 個不重複的未解析 symbol，這一層解決了 **363 個**。剩下 **112 個全部屬於後面已排定的里程碑**：

- M2（EGL/GLES）：35 個
- M4（libandroid：`ANativeWindow`、`AAsset`、`ALooper`、`AInput` 等）：40 個
- M5（mediandk、OpenSL、網路）：37 個

逐一的對照在 `docs/switch_unresolved_imports.tsv` 的 `after_m1b` 欄。

**已知的限制**，留到 M4 處理：

- **GC 的 stop-the-world**：`pthread_kill` 只會記錄，signal 不會真的送出去。il2cpp 的 Boehm GC 要暫停其他執行緒時需要 signal，到時要改用 `svcSetThreadActivity` 加上 `svcGetThreadContext3` 來做。
- **mmap 會直接佔用實體記憶體**：Horizon 沒有 lazy commit，大塊的 `PROT_NONE` 預留會真的吃掉記憶體。
- **time zone**：目前只算出固定的時差，沒有處理日光節約時間。

### M2 實測結果：EGL／GLES 3 跑在 NVK 上

ScarletNX 的 EGL 和 GLES 2/3 over Vulkan 整包重用，原始碼一行都沒改。`switch/scarletnx_sync.sh` 把已套 patch 的 ScarletNX 原始碼複製到 `switch/third_party/`（gitignored，不進版控）。銜接的部分在 `switch/gles_nx/`（GPL-3.0-or-later，因為會和 ScarletNX 一起連結）：

- **`adapter/`**：原生呼叫轉 ScarletNX HLE handler。`.text` 裡預先組好 2048 個 trampoline，每個 8 bytes（`mov x16,#i; b stub`），共用的 stub 把 x0–x8、呼叫端 SP（stack 參數從這裡讀）、q0–q7 和 TPIDR_EL0 填進 stack 上的 `CPU` 結構，呼叫 `handler(&cpu, data)`，再把 x0/x1/q0 帶回去。不需要在執行期產生程式碼。`hle_f`／`hle_d`／`hle_call` 這些輔助函式也改成原生實作。實機測試 `m2_adapter_test` **32/32 PASS**（0–12 個整數參數、浮點混合、callee-saved 暫存器、6 條執行緒並行、pool 用盡）。
- **`vk/`**：`hle_vulkan_host.h` 的 NVK 實作。**nxvk 的 `libnvk.a` 沒有匯出任何 `vk*` 函式，只有 ICD 的 `vk_icdGetInstanceProcAddr`**；ScarletNX 的 GLES 程式碼只有 `vkGetInstanceProcAddr` 是直接呼叫，其餘都經過自己的函式表，所以只要用 ICD 入口定義這一個函式就夠了。`VK_KHR_android_surface` 換成 `VK_NN_vi_surface`；同一個視窗只建一個 VI surface 並用 refcount 共用。實機測試 `m2_vkhost_smoke` 兩輪建立／拆除都 PASS，60.5 fps。
- **`port/`**：用 devkitA64 編 ScarletNX 的 `hle_egl.c`、`hle_gles.c`、`gles2*.c`、`gles_vk.c`、`common/gpu/gl/`、`glslc/`，產生 SPIR-V header 和 glslc 的 keyword 表，並補上 `hle.h` 需要的函式（`hle_symbol`／`hle_find` 給 `eglGetProcAddress` 用，回傳的函式指標和 loader 拿到的是同一批）。名稱重複時照 ScarletNX `hle.c` 的規則處理（GLES 1.1 和 2/3 都有的名稱依目前的 context 分派）。ScarletNX 缺的 `eglSurfaceAttrib` 在 `nx_egl_extra.c` 補上。總共 **441 個 EGL/GLES 名稱**。

實機結果（`switch/deploy.sh m2_gles`）：

- guest `.so` 直接匯入遊戲用到的那 35 個 EGL/GL 名稱，其餘 31 個 `gl*` 透過 `eglGetProcAddress` 取得，跟 Unity 的用法一樣。**36 個 import 全部解析，0 unresolved。**
- **55/55 PASS**：
  - EGL：config（RGBA8888 D24 S8 ES3）、window surface、ES 3 context、MakeCurrent、SwapInterval、QuerySurface。
  - GL：字串回報 `OpenGL ES 3.1`，限制值也都查過。
  - 繪圖：GLSL ES 3.00 shader 編譯與連結、VBO 和 VAO、rotating triangle、貼圖 quad，加上 `glTexSubImage2D`。
  - 讀回：`glReadPixels` 驗證背景色、三角形顏色和貼圖方向。
  - pbuffer：繪圖和讀回，再切回視窗。
  - 拆除：Destroy 和 Terminate 都成功。
- **60.2 fps**（598 幀約 9.9 s，FIFO），`eglSwapBuffers` 0 次失敗。
- 遊戲 .so 直接匯入的 35 個 M2 名稱現在都有了（`docs/switch_unresolved_imports.tsv` 的 `after_m2` 欄）。剩下的 77 個屬於 M4（40）和 M5（37）。

**還沒驗證的**：

- 只測了單一執行緒的 context。Unity 會在 render thread 上 MakeCurrent，也可能有 shared context。
- 每次 GL 呼叫的 trampoline 要清空約 900 bytes 的 `CPU` 結構，draw call 很多時可能要只清 handler 會讀的欄位。
- ETC2 貼圖仍然沒有解碼的備援（見 M0）。

### M3 實測結果：`jni_fake` `no_std` 跑在 Switch 上

`jni_fake` 保持零外部 crate 依賴，透過 `default = ["std"]` feature 同時支援 Linux 桌面版（`std`）與 Switch（`--no-default-features`，`#![no_std]` + `extern crate alloc`）：

- **`jni_fake/src/sync.rs`**：`no_std` 下以 `AtomicU32` 加上 futex PAL（`svcWaitForAddress`／`svcSignalToAddress`）實作 `Mutex`、`RwLock`、`OnceLock`。
- **`jni_fake/src/pal.rs`**：抽離平台層（log、env、monotonic/wall clock、檔案讀寫與列目錄、建執行緒、sleep、futex、`GlobalAlloc`、`#[panic_handler]`），以及純 Rust 路徑處理。`HashMap`／`HashSet` 全面改用 `alloc::collections::BTreeMap`／`BTreeSet`；`thread_local!`（local frame 堆疊與 pending exception）在 `no_std` 下改以 `threadGetCurHandle()` 作為 key；`webview.rs` 在 `no_std` 下停用 Unix domain socket 連線但保留所有 JNI class 與方法註冊。
- **`switch/jni_fake_nx/`**：
  - `pal_nx.c`：用 libnx + newlib 實作 19 個 `jf_pal_*` C hook。
  - `build_rust.sh`：用 `RUSTC_BOOTSTRAP=1 cargo rustc --release --no-default-features --target aarch64-nintendo-switch-freestanding -Z build-std=core,alloc --lib --crate-type=staticlib` 產出 `libjni_fake.a`（3.3 MiB），由 `switch/build.sh` 在 host 端自動呼叫。
  - `jni_abi.h`：標準 233-slot JNI 1.6 C ABI header（附 `_Static_assert` 驗證 slot offset），給 host 和 guest `.so` 共用。
  - `jni_fake_nx.mk`：可重用的 Makefile 片段，供 M3 與後續 M4 直接 include。

驗證結果：

- **Linux**：`cargo test` **36/36 PASS**、`cargo build --release --locked` 與 `cargo check --no-default-features`（`-C panic=abort`）皆 0 warning 通過。
- **Switch 實機**（`switch/deploy.sh m3_jni_fake`，1.13 MiB `.nro`）：**33/33 PASS**：
  - 核心 JavaVM／JNIEnv ABI：`GetEnv(1.6)`、`AttachCurrentThread`、`GetVersion`、UTF-8 字串（含日文）、`IntArray` region/elements、`DirectByteBuffer`、Local/Global/WeakGlobal ref 與 `Push/PopLocalFrame` promote、`ThrowNew`／`ExceptionCheck`／`ExceptionOccurred`／`ExceptionClear`。
  - 內建類別與實機 SD 卡：9 個核心 Android／Unity／Cygames／Media／WebView 類別查表、`TimeNativePlugin` monotonic（`svcSleepThread(25ms)` 實測 25 ms）與 wall clock、`SDPathGetter`、`SharedPreferences` 寫入 `sdmc:/switch/m3_jni_fake/shared_prefs/m3_prefs.xml`（159 bytes）並讀回、`jni_fake_update_display`。
  - 多執行緒並發：4 條 Horizon 執行緒各跑 250 輪 local frame + 字串 + per-thread exception 隔離測試，**0 errors（41 ms）**。
  - Android AArch64 guest `.so`（`libjni_guest.so`，經 `so_loader` 載入，0 unresolved）：呼叫 `JNI_OnLoad(vm, NULL)` 回傳 `JNI_VERSION_1_6`，完成 `RegisterNatives(UnityPlayerForActivityOrService.nativeRender)`，並由 host 端 `jni_fake_unity_render_frame()` 經 `invoke_guest_native` 回呼進 guest 函式成功。

### M4 實測結果：Unity 6（Priconne TW v6.0.1）原生開機

整合 `switch/bionic`（M1/M1b）、`switch/gles_nx`（M2）、`switch/jni_fake_nx`（M3）與新增的 `switch/libandroid_nx`（M4），在 Switch 實機（title takeover 模式）直接載入並執行遊戲本體：

- **`switch/libandroid_nx/`**：實作 `apk_zip.c`（索引 `base.apk` 3,062 筆 ZIP 條目，二分搜尋 + `switch-zlib` 解壓）與全部 40 個 M4 `libandroid` 符號（`AAssetManager`/`AAsset`、`ANativeWindow`、`ALooper`、`ASensor*`、`AHardwareBuffer`）。
- **三個關鍵底層突破**：
  1. **零實體記憶體 `PROT_NONE` 虛擬預留**（`switch/bionic/b_mem.c`）：Unity 的 `Dynamic Heap` Allocator 會一次預留 10+ 塊 511 MiB 的 `PROT_NONE` 區段。改用 500 GiB 的 `virtmemFindCodeMemory` + `virtmemAddReservation` 預留虛擬位址（0 MiB RAM），僅在 `mprotect`/`MAP_FIXED` 啟用子區間時才透過 `svcMapProcessCodeMemory` + `svcSetProcessMemoryPermission(Perm_Rw)` 按需提交實體頁。
  2. **Horizon 原生 Boehm GC stop-the-world**（`switch/bionic/b_thread.c`、`b_misc.c`）：實作 bionic LP64 `sigaction` 表、`sigsuspend` 與 `pthread_kill`。收到 `SIGPWR (30)` 時以 `svcSetThreadActivity(Paused)` 暫停目標執行緒、`svcGetThreadContext3` 擷取暫存器壓入目標堆疊，由輔助執行緒切至目標堆疊執行 `GC_suspend_handler`；收到 `SIGXCPU (24)` 時喚醒並 `svcSetThreadActivity(Runnable)` 恢復目標執行緒，零寫死 offset。
  3. **原生 AArch64 JNI variadic／`va_list` 與 guest 呼叫轉發**（`switch/jni_fake_nx/jni_varargs_nx.c`、`switch/m4_unity/source/jni_invoke_a64.S`）：解包所有 `Call*Method(...)`/`V`、`CallStatic*Method(...)`/`V`、`NewObject(...)`/`V`，並透過 AAPCS64 asm 轉發任意簽章的 guest native 函式。
- **其他整合**：`switch/sdtool.sh push` 補上 TCP 直傳（56.7 MB `base.apk` 以 1.49 MiB/s 寫入 `sdmc:/switch/priconne/base.apk`）；`bionic_host_path` 將 `/switch/` 對應至 `sdmc:/switch/`，避免 Unity 把 `sdmc:` 當成 URL scheme；`sles_stub.c` 提供 OpenSL ES null-sink stub 讓 `libcri_ware_unity.so` 順利初始化。

實機結果（`switch/deploy.sh m4_unity`）：

- 載入並執行 `libmain.so`、`libunity.so`、`libil2cpp.so`、`libunienc_c.so`、`libcri_ware_unity.so`、`libnative.so`；完整印出 Unity `6000.0.75f1`（`ARM64, Cores = 3, Memory = 3189mb`、`Company Name: So-net`、`Product Name: PrincessConnect`、`Locale zh-TW`）。
- GLES 3 over NVK（`NVIDIA Tegra X1 (NVK gm20b)`，zero-copy WSI）穩定渲染 **420–665 幀**，**`total trap_hits=0`**。
- 畫面實機截圖確認：繁體中文「通知設定」對話框完整繪製無破圖；Switch 觸控輸入（`hidGetTouchScreenStates` → `MotionEvent` → `UnityPlayer.nativeInjectEvent`）實測有回應（`handled=1`），點擊後正確繪製公主連結點擊光環特效。
- 後續畫面停在片頭影片（`view_splash_h264.usm`）與網路連線前，正好銜接 **M5（音訊、影片、網路、登入）**。

### M5 實測結果：音訊、H.264 影片、網路與伺服器登入

在 M4 的基礎上補齊三大子系統，實機完整進入遊戲標題畫面、播放片頭動畫與 BGM/語音，並成功連線 So-net 正式伺服器取得玩家 ID：

- **M5a 網路與 TLS（`switch/bionic/b_net.c`、`b_fs.c`、`jni_fake/src/android/system.rs`、`switch/jni_fake_nx/pal_nx.c`）**：
  - 實作完整 BSD socket / DNS / `poll` / `select` / `inet_*` 轉譯層（轉換 Linux AArch64 `sockaddr`、`AF_INET6`、`SOL_SOCKET`/`SO_*`、`MSG_*`、Android bionic BSD 順序 `struct addrinfo`，並以 `poll()` 實作 1024-bit `b_select()` 突破 newlib `FD_SETSIZE=64` 限制）；同時以本機 loopback TCP 實作 `pipe()`/`pipe2()`/`socketpair()`、於 `b_ioctl` 補上 `FIONBIO`、於 `b_dup2` 保護 fd 1/2 不被 guest logcat 重導向。
  - `libcri_ware_unity.so`（171/171）與 `libnative.so`（182/182）所有網路符號 **0 unresolved**。
  - 推送 CA 憑證至 `sdmc:/switch/priconne/ca-bundle.crt`（182 KiB），並在 `pal_nx.c` 支援 `/switch/` → `sdmc:/switch/` 映射，讓 `jni_fake` 正常載入系統 CA 憑證與持久化 `SharedPreferences`。
  - 實機驗證：`Touch To Start` 成功解析並以 HTTPS 連線 `api5-pc.so-net.tw:443`（`193.123.161.130:443`），完成 TLS 憑證驗證、取得伺服器配發玩家 ID，並進入帳號引繼／綁定流程。
- **M5b 音訊（`switch/m4_unity/source/sles_stub.c`）**：
  - 將 OpenSL ES stub 升級為真實 libnx `audout` 後端（`SLAndroidSimpleBufferQueueItf` + `SLPlayItf`，自動解析 `SLDataFormat_PCM`／`SLAndroidDataFormat_PCM_EX`）。
  - CRIWARE 每次送出 1024 bytes（256 samples = 5.33 ms），直接送給 Horizon 5 ms（240 samples）硬體混音會造成跨 tick 拖慢與雜訊；改用 **32 KiB 環形緩衝區 + 固定 3840 bytes（960 samples = 精準 20.000 ms，剛好 4 個硬體 tick）× 4 槽預緩衝**後，實機喇叭 BGM 與語音 1.0x 原速、音質清晰無雜訊。
- **M5c 視訊（`switch/m4_unity/source/mediacodec_nx.c`、`main.c`、`Makefile`）**：
  - 連結 `switch-ffmpeg 7.1-5`（`-lavcodec -ldav1d -lswresample -lswscale -lavutil`），透過 `JniFakeCallbacks.mc_*` 實作 H.264/VP8/VP9 → YUV420P 軟體解碼（`thread_count = 2`）。
  - 實機驗證：依序解碼並播放 Cygames 開場影片（`912x640`，45 幀含 EOS）與標題全螢幕片頭動畫（`1024x576`），於 Switch 上以 **60 FPS 穩定運行超過 4,800 幀，`total trap_hits=0`**。

### 開發迴圈（實際用起來的樣子）

- **`switch/deploy.sh <target>`**：完全自動。
  1. 在編譯伺服器上編譯。
  2. 透過 **usb-botbase** 按 Y 開啟 netloader。
  3. 用 nxlink 送出並執行。
  4. 收集 stdout。

  另外有 `--shot` 可以截圖、`--exit-plus` 可以自動按 + 結束。
- **usb-botbase**：裝在 `430000000000000B`，目前用 **Wi-Fi 模式**（TCP 6000）。筆電的 Type-C 埠是 device 角色，而 Switch 拒絕交換資料角色，所以 C-to-C 線走不通 USB。改回 USB 模式要換 A-to-C 線。
- **`switch/sdtool.sh`**：透過 nxlink 對 SD 卡做 `ls`、`cat`、`write`、`rm`、`mkdir`，也能 `reboot`，不必再把 SD 卡拔下來。
- **Atmosphère standalone gdbstub**：開在 TCP 22225（設定在 `system_settings.ini`，原檔備份為 `.bak-20261130`）。Fedora 內建的 `gdb` 可以直接用 `target extended-remote 172.16.0.68:22225` 連上。

## 待驗證問題

- [x] Horizon 切換執行緒時是否保存 `TPIDR_EL0`（會，M1 實測）

- [x] ScarletNX 的 compute shader 有沒有用到 storage image（有：`gles_rgb.comp`，實機 PASS）
- [ ] Priconne 的貼圖是 ASTC 還是 ETC2（NVK 在 X1 上沒有開 `textureCompressionETC2`）
- [ ] CPU heap 和 NVK 該怎麼分配這 3.2 GB
- [x] HLE adapter 有沒有依賴 `CPU` 結構裡 x0–x7/v0–v7 以外的狀態：GLES/EGL 只讀 x0–x7、stack 參數（`x[31]`）和 v0–v7，adapter 全部有填（M2）
- [ ] Unity 6 的 libunity 有沒有跟時間凍結類似、需要 hook 的問題
- [ ] SD 卡小檔 I/O 對下載快取的影響
- [ ] 遊戲伺服器是否檢查裝置／root 特徵

[mesa-switch]: https://github.com/etonedemid/mesa-switch
[nxvk]: https://github.com/PalindromicBreadLoaf/nxvk/blob/switch/switch/README.md
[nxvk-rel]: https://github.com/nx-mod/nxvk/releases/tag/v26.2.2-nx-mod-v1
[deko3d]: https://github.com/devkitPro/deko3d
[vpnx]: https://github.com/RumaTeam/vpnx
[gow-collection-nx]: https://github.com/gerisson1996/gow-collection-nx
[scct-nx]: https://github.com/itouchdennis/scct-nx
[theroom4_nx]: https://github.com/ChanseyIsTheBest/theroom4_nx
[aota_nx]: https://github.com/sukalibur9/aota_nx
[lswtfa_nx]: https://github.com/NaGaa95/lswtfa_nx
[sonic_runners_adventure_nx]: https://github.com/boraeskicioglu/sonic_runners_adventure_nx
