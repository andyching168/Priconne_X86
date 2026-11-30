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
   **M1b**（尚未開始）：import 經 thunk 接到 ScarletNX 的 `hle_*`，處理 ABI 不同的函式（FILE*、pthread、stat 等）。
3. **M2 – GLES 三角形**：NDK 編的 GLES3 小程式，走 `gles2*.c` → NVK。
4. **M3 – jni_fake no_std**：先在 Linux 上以 `no_std` 編譯通過，再交叉編到 Switch。
5. **M4 – Unity 6 開機**，畫面到 Cygames splash。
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
- [ ] HLE adapter 有沒有依賴 `CPU` 結構裡 x0–x7/v0–v7 以外的狀態（例如 stack 參數的讀法、`x30`）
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
