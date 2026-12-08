// SPDX-License-Identifier: MIT
// Native Rust GUI Launcher for Priconne_X86 (ScarletNX Android x86_64 Runtime)

use eframe::egui;
use serde::{Deserialize, Serialize};
use std::collections::VecDeque;
use std::fs;
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

const MAX_LOG_LINES: usize = 600;
const JNI_FAKE_LIB: &str = "work/build-android/libjni_fake.so";
const LOW_MEM_MALLOC_CONF: &str = "dirty_decay_ms:1000,muzzy_decay_ms:1000,narenas:4";

#[derive(Serialize, Deserialize, Clone)]
#[serde(default)] // keep older config files loadable when fields are added
struct LauncherConfig {
    xapk_path: String,
    jit_opt: String,
    native_mode: bool,
    host_gles: bool,
    low_mem_mode: bool,
    enable_network: bool,
    enable_webview: bool,
    extra_args: String,
    show_logs: bool,
}

impl Default for LauncherConfig {
    fn default() -> Self {
        Self {
            xapk_path: String::new(),
            jit_opt: "0".to_string(),
            native_mode: false,
            host_gles: false,
            low_mem_mode: false,
            enable_network: true,
            enable_webview: true,
            extra_args: String::new(),
            show_logs: true,
        }
    }
}

#[derive(Clone, Default)]
struct CacheStats {
    total_bytes: u64,
    x64_objs_count: usize,
    legacy_so_count: usize,
    legacy_so_bytes: u64,
}

struct SharedState {
    logs: VecDeque<String>,
    running: bool,
    status_text: String,
    child: Option<Child>,
    mem_pss_bytes: Option<u64>,
    cache: CacheStats,
}

struct LauncherApp {
    project_root: PathBuf,
    config_path: PathBuf,
    config: LauncherConfig,
    state: Arc<Mutex<SharedState>>,
    has_runtime: bool,
    has_bwrap: bool,
    has_jdk: bool,
    has_jni_fake: bool,
    last_mem_poll: Instant,
    toast: Option<String>,
}

impl LauncherApp {
    fn new(cc: &eframe::CreationContext<'_>) -> Self {
        setup_cjk_fonts(&cc.egui_ctx);
        setup_theme(&cc.egui_ctx);

        let project_root = detect_project_root();
        let config_path = config_file_path();
        let mut config = load_config(&config_path).unwrap_or_default();

        // Auto-detect an .xapk / .apk in project_root if none configured yet
        if config.xapk_path.is_empty() || !Path::new(&config.xapk_path).exists() {
            if let Some(found) = find_first_package(&project_root) {
                config.xapk_path = found.to_string_lossy().into_owned();
            }
        }

        let has_runtime = project_root.join("work/build-android/scarletnx-android").exists();
        let has_bwrap = command_exists("bwrap");
        let has_jdk = detect_jdk(&project_root).is_some();
        let has_jni_fake = project_root.join(JNI_FAKE_LIB).exists();

        let state = Arc::new(Mutex::new(SharedState {
            logs: VecDeque::with_capacity(MAX_LOG_LINES),
            running: false,
            status_text: "就緒".to_string(),
            child: None,
            mem_pss_bytes: None,
            cache: CacheStats::default(),
        }));

        let app = Self {
            project_root,
            config_path,
            config,
            state,
            has_runtime,
            has_bwrap,
            has_jdk,
            has_jni_fake,
            last_mem_poll: Instant::now() - Duration::from_secs(10),
            toast: None,
        };
        app.refresh_cache_stats();
        app
    }

    fn save_config(&self) {
        if let Some(parent) = self.config_path.parent() {
            let _ = fs::create_dir_all(parent);
        }
        if let Ok(json) = serde_json::to_string_pretty(&self.config) {
            let _ = fs::write(&self.config_path, json);
        }
    }

    fn sync_scarletnx_network(&self) {
        if let Some(home) = std::env::var_os("HOME") {
            let dir = PathBuf::from(home).join(".config/scarletnx");
            let _ = fs::create_dir_all(&dir);
            let ini = dir.join("settings.ini");
            let val = if self.config.enable_network { "1" } else { "0" };
            let _ = fs::write(ini, format!("[Network]\nnetwork = {val}\n"));
        }
    }

    fn refresh_env(&mut self) {
        self.has_runtime = self.project_root.join("work/build-android/scarletnx-android").exists();
        self.has_bwrap = command_exists("bwrap");
        self.has_jdk = detect_jdk(&self.project_root).is_some();
        self.has_jni_fake = self.project_root.join(JNI_FAKE_LIB).exists();
        self.refresh_cache_stats();
    }

    fn refresh_cache_stats(&self) {
        let state = Arc::clone(&self.state);
        thread::spawn(move || {
            let stats = scan_jit_cache();
            if let Ok(mut s) = state.lock() {
                s.cache = stats;
            }
        });
    }

    fn append_log(&self, line: String) {
        if let Ok(mut s) = self.state.lock() {
            if s.logs.len() >= MAX_LOG_LINES {
                s.logs.pop_front();
            }
            s.logs.push_back(line);
        }
    }

    fn launch_game(&mut self, ctx: &egui::Context) {
        self.save_config();
        self.sync_scarletnx_network();

        let xapk = self.config.xapk_path.trim().to_string();
        if xapk.is_empty() || !Path::new(&xapk).exists() {
            self.toast = Some("請先選擇有效的 .xapk 或 .apk 檔案".to_string());
            return;
        }
        let script = self.project_root.join("scripts/run_sandboxed.sh");
        if !script.exists() {
            self.toast = Some(format!("找不到啟動腳本：{}", script.display()));
            return;
        }

        let mut cmd = Command::new("bash");
        cmd.arg(&script)
            .arg(&xapk)
            .arg(format!("--jit-opt={}", self.config.jit_opt));

        // Set explicitly either way so inherited env vars can't override the UI selection.
        cmd.env("SNX_JNI_FAKE", if self.config.native_mode { "1" } else { "0" });
        cmd.env("SNX_GLES_BACKEND", if self.config.host_gles { "host" } else { "vulkan" });
        if self.config.low_mem_mode {
            cmd.env("MALLOC_CONF", LOW_MEM_MALLOC_CONF);
        } else {
            cmd.env_remove("MALLOC_CONF");
        }
        if !self.config.enable_webview {
            cmd.env("SNX_DISABLE_WEBVIEW", "1");
        }
        for tok in self.config.extra_args.split_whitespace() {
            cmd.arg(tok);
        }
        cmd.current_dir(&self.project_root)
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());

        self.spawn_managed_process(cmd, "遊戲執行中...", ctx);
    }

    fn run_setup_build(&mut self, ctx: &egui::Context) {
        let script = self.project_root.join("scripts/setup_and_build.sh");
        if !script.exists() {
            self.toast = Some(format!("找不到建置腳本：{}", script.display()));
            return;
        }
        let mut cmd = Command::new("bash");
        cmd.arg(&script)
            .current_dir(&self.project_root)
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        self.spawn_managed_process(cmd, "正在建置 ScarletNX Runtime...", ctx);
    }

    fn spawn_managed_process(&mut self, mut cmd: Command, status: &str, ctx: &egui::Context) {
        {
            let s = self.state.lock().unwrap();
            if s.running {
                self.toast = Some("目前已有行程正在執行".to_string());
                return;
            }
        }

        match cmd.spawn() {
            Ok(mut child) => {
                let stdout = child.stdout.take();
                let stderr = child.stderr.take();
                {
                    let mut s = self.state.lock().unwrap();
                    s.logs.clear();
                    s.running = true;
                    s.status_text = status.to_string();
                    s.child = Some(child);
                    s.mem_pss_bytes = None;
                }
                self.toast = None;

                if let Some(out) = stdout {
                    let st = Arc::clone(&self.state);
                    let c = ctx.clone();
                    thread::spawn(move || {
                        for line in BufReader::new(out).lines().map_while(Result::ok) {
                            if let Ok(mut s) = st.lock() {
                                if s.logs.len() >= MAX_LOG_LINES {
                                    s.logs.pop_front();
                                }
                                s.logs.push_back(line);
                            }
                            c.request_repaint();
                        }
                    });
                }
                if let Some(err) = stderr {
                    let st = Arc::clone(&self.state);
                    let c = ctx.clone();
                    thread::spawn(move || {
                        for line in BufReader::new(err).lines().map_while(Result::ok) {
                            if let Ok(mut s) = st.lock() {
                                if s.logs.len() >= MAX_LOG_LINES {
                                    s.logs.pop_front();
                                }
                                s.logs.push_back(line);
                            }
                            c.request_repaint();
                        }
                    });
                }
            }
            Err(e) => {
                self.toast = Some(format!("啟動失敗：{e}"));
            }
        }
    }

    fn stop_process(&mut self) {
        if let Ok(mut s) = self.state.lock() {
            if let Some(ref mut child) = s.child {
                let _ = child.kill();
                let _ = child.wait();
            }
            s.child = None;
            s.running = false;
            s.mem_pss_bytes = None;
            s.status_text = "已停止".to_string();
        }
        self.refresh_cache_stats();
    }

    fn poll_process(&mut self) {
        let mut finished_code = None;
        let mut active_root_pid = None;
        if let Ok(mut s) = self.state.lock() {
            if let Some(ref mut child) = s.child {
                if let Ok(Some(status)) = child.try_wait() {
                    finished_code = Some(status.code().unwrap_or(-1));
                    s.child = None;
                    s.running = false;
                    s.mem_pss_bytes = None;
                    s.status_text = format!("已結束 (exit={})", status.code().unwrap_or(-1));
                } else {
                    active_root_pid = Some(child.id());
                }
            }
        }
        if let Some(root_pid) = active_root_pid {
            if self.last_mem_poll.elapsed() >= Duration::from_millis(1500) {
                self.last_mem_poll = Instant::now();
                let state = Arc::clone(&self.state);
                thread::spawn(move || {
                    let pss = find_descendant_pss(root_pid);
                    if let Ok(mut s) = state.lock() {
                        if s.running {
                            s.mem_pss_bytes = pss;
                        }
                    }
                });
            }
        }
        if finished_code.is_some() {
            self.refresh_env();
        }
    }

    fn pick_xapk_file(&mut self) {
        // Use system native file dialog (zenity / kdialog) to avoid heavy GTK/portal compile-time deps
        let initial_dir = Path::new(&self.config.xapk_path)
            .parent()
            .filter(|p| p.exists())
            .unwrap_or(&self.project_root)
            .to_path_buf();

        let chosen = if command_exists("zenity") {
            Command::new("zenity")
                .args([
                    "--file-selection",
                    "--title=選擇 APK / XAPK 檔案",
                    "--file-filter=Android Packages (*.xapk *.apk) | *.xapk *.apk",
                    "--file-filter=All files | *",
                ])
                .current_dir(&initial_dir)
                .output()
                .ok()
                .filter(|o| o.status.success())
                .map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string())
        } else if command_exists("kdialog") {
            Command::new("kdialog")
                .args([
                    "--getopenfilename",
                    &initial_dir.to_string_lossy(),
                    "*.xapk *.apk | Android Packages",
                ])
                .output()
                .ok()
                .filter(|o| o.status.success())
                .map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string())
        } else {
            self.toast = Some("系統未安裝 zenity 或 kdialog，請直接貼上檔案路徑".to_string());
            None
        };

        if let Some(path) = chosen {
            if !path.is_empty() {
                self.config.xapk_path = path;
                self.save_config();
            }
        }
    }

    fn clean_cache(&mut self, legacy_so_only: bool) {
        let Some(cache_dir) = jit_cache_dir() else {
            return;
        };
        let state = Arc::clone(&self.state);
        self.toast = Some(if legacy_so_only {
            "正在清除舊版 .so 快取...".to_string()
        } else {
            "正在清空全部 JIT 快取...".to_string()
        });
        thread::spawn(move || {
            let mut removed = 0usize;
            if let Ok(entries) = fs::read_dir(&cache_dir) {
                for entry in entries.flatten() {
                    let path = entry.path();
                    if !path.is_file() {
                        continue;
                    }
                    let is_so = path.extension().and_then(|e| e.to_str()) == Some("so");
                    if !legacy_so_only || is_so {
                        if fs::remove_file(&path).is_ok() {
                            removed += 1;
                        }
                    }
                }
            }
            let stats = scan_jit_cache();
            if let Ok(mut s) = state.lock() {
                s.cache = stats;
                s.logs.push_back(format!("[Launcher] 已刪除 {removed} 個快取檔案"));
            }
        });
    }

    fn create_desktop_entry(&mut self) {
        let Ok(exe) = std::env::current_exe() else {
            self.toast = Some("無法取得執行檔路徑".to_string());
            return;
        };
        let Some(home) = std::env::var_os("HOME") else {
            return;
        };
        let apps_dir = PathBuf::from(home).join(".local/share/applications");
        let _ = fs::create_dir_all(&apps_dir);
        let desktop_file = apps_dir.join("priconne-x86-launcher.desktop");
        let content = format!(
            "[Desktop Entry]\n\
             Type=Application\n\
             Name=Priconne X86 Launcher\n\
             Comment=Containerless Android x86_64 Runtime Launcher (ScarletNX)\n\
             Exec=\"{}\"\n\
             Path={}\n\
             Terminal=false\n\
             Categories=Game;\n",
            exe.display(),
            self.project_root.display()
        );
        match fs::write(&desktop_file, content) {
            Ok(_) => {
                self.toast = Some(format!("已建立捷徑：{}", desktop_file.display()));
                self.append_log(format!("[Launcher] 已建立桌面捷徑：{}", desktop_file.display()));
            }
            Err(e) => self.toast = Some(format!("建立捷徑失敗：{e}")),
        }
    }
}

impl Drop for LauncherApp {
    fn drop(&mut self) {
        self.save_config();
    }
}

impl eframe::App for LauncherApp {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.poll_process();

        let (running, status_text, mem_pss_bytes, cache, logs_snapshot) = {
            let s = self.state.lock().unwrap();
            (
                s.running,
                s.status_text.clone(),
                s.mem_pss_bytes,
                s.cache.clone(),
                s.logs.iter().cloned().collect::<Vec<_>>(),
            )
        };

        if running {
            ctx.request_repaint_after(std::time::Duration::from_millis(120));
        }

        egui::TopBottomPanel::top("header").show(ctx, |ui| {
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                ui.heading(
                    egui::RichText::new("Priconne X86 原生啟動器")
                        .size(22.0)
                        .strong()
                        .color(egui::Color32::from_rgb(130, 200, 255)),
                );
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    let badge_color = if running {
                        egui::Color32::from_rgb(76, 175, 80)
                    } else {
                        egui::Color32::from_rgb(130, 140, 155)
                    };
                    ui.label(
                        egui::RichText::new(format!("● {status_text}"))
                            .color(badge_color)
                            .strong(),
                    );
                    if running {
                        if let Some(pss) = mem_pss_bytes {
                            ui.add_space(10.0);
                            ui.label(
                                egui::RichText::new(format!("RAM: {}", format_bytes(pss)))
                                    .color(egui::Color32::from_rgb(180, 210, 255))
                                    .monospace()
                                    .strong(),
                            )
                            .on_hover_text("遊戲實際實體記憶體用量（PSS，不重複計算 JIT W^X 雙重映射）");
                        }
                    }
                });
            });
            ui.label(
                egui::RichText::new("ScarletNX 無容器 ARM64→x86_64 靜態／即時轉譯框架 · bwrap 沙盒 · Vulkan / SDL3 / WebKitGTK")
                    .size(12.0)
                    .color(egui::Color32::from_rgb(155, 165, 180)),
            );
            ui.add_space(4.0);
        });

        egui::CentralPanel::default().show(ctx, |ui| {
            // 1. Environment status bar
            egui::Frame::group(ui.style())
                .inner_margin(egui::Margin::same(10))
                .show(ui, |ui| {
                    ui.horizontal_wrapped(|ui| {
                        status_pill(ui, "ScarletNX Runtime", self.has_runtime);
                        status_pill(ui, "bwrap 沙盒", self.has_bwrap);
                        if self.config.native_mode {
                            status_pill(ui, "jni_fake", self.has_jni_fake);
                        } else {
                            status_pill(ui, "JDK 21+", self.has_jdk);
                        }
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            if ui.button("重新檢查").clicked() {
                                self.refresh_env();
                            }
                            if !self.has_runtime && !running && ui.button("一鍵建置 Runtime").clicked() {
                                self.run_setup_build(ctx);
                            }
                        });
                    });
                });

            ui.add_space(8.0);

            // 2. Package & Options
            egui::Frame::group(ui.style())
                .inner_margin(egui::Margin::same(12))
                .show(ui, |ui| {
                    ui.label(egui::RichText::new("遊戲封裝檔（APK / XAPK）").strong());
                    ui.add_space(4.0);
                    ui.horizontal(|ui| {
                        let resp = ui.add(
                            egui::TextEdit::singleline(&mut self.config.xapk_path)
                                .desired_width(ui.available_width() - 105.0)
                                .hint_text("選擇或貼上 .xapk / .apk 檔案路徑..."),
                        );
                        if resp.changed() {
                            self.save_config();
                        }
                        if ui.button("選擇檔案...").clicked() {
                            self.pick_xapk_file();
                        }
                    });

                    ui.add_space(10.0);
                    ui.horizontal(|ui| {
                        ui.label(egui::RichText::new("快速預設：").strong());
                        ui.add_enabled_ui(!running, |ui| {
                            if ui
                                .small_button("低配／Surface Go 2")
                                .on_hover_text("全原生（jni_fake）+ 主機 Mesa 直通 + 省記憶體模式 + JIT opt=0")
                                .clicked()
                            {
                                self.config.native_mode = true;
                                self.config.host_gles = true;
                                self.config.low_mem_mode = true;
                                self.config.jit_opt = "0".to_string();
                                self.save_config();
                                self.toast = Some(
                                    "已套用：低配／Surface Go 2（全原生 + 主機 Mesa + 省記憶體）".to_string(),
                                );
                            }
                            if ui
                                .small_button("標準相容")
                                .on_hover_text("OpenJDK + GLES over Vulkan（最保守的相容模式）")
                                .clicked()
                            {
                                self.config.native_mode = false;
                                self.config.host_gles = false;
                                self.config.low_mem_mode = false;
                                self.config.jit_opt = "0".to_string();
                                self.save_config();
                                self.toast =
                                    Some("已套用：標準相容（OpenJDK + GLES over Vulkan）".to_string());
                            }
                        });
                    });

                    ui.add_space(6.0);
                    ui.horizontal(|ui| {
                        ui.label(egui::RichText::new("執行模式：").strong());
                        // Locked while running: the mode only applies to the next launch.
                        ui.add_enabled_ui(!running, |ui| {
                            let changed = ui
                                .radio_value(&mut self.config.native_mode, false, "標準（OpenJDK）")
                                .changed()
                                | ui.radio_value(
                                    &mut self.config.native_mode,
                                    true,
                                    "全原生（無 Java／JVM，實驗性）",
                                )
                                .on_hover_text("以 Rust 版 jni_fake 取代 OpenJDK，不需要安裝 Java")
                                .changed();
                            if changed {
                                self.save_config();
                            }
                        });
                    });

                    ui.add_space(6.0);
                    ui.horizontal(|ui| {
                        ui.label(egui::RichText::new("GLES 後端：").strong());
                        ui.add_enabled_ui(!running, |ui| {
                            let changed = ui
                                .radio_value(&mut self.config.host_gles, false, "預設（GLES over Vulkan）")
                                .changed()
                                | ui.radio_value(
                                    &mut self.config.host_gles,
                                    true,
                                    "主機 Mesa 直通（實驗性）",
                                )
                                .on_hover_text(
                                    "設定 SNX_GLES_BACKEND=host，略過內建 Vulkan 轉譯層，直接交由主機 Mesa / NVIDIA EGL+GLES 驅動執行，可降低 CPU 開銷",
                                )
                                .changed();
                            if changed {
                                self.save_config();
                            }
                        });
                    });

                    ui.add_space(6.0);
                    ui.horizontal(|ui| {
                        ui.label(egui::RichText::new("JIT 優化等級：").strong());
                        egui::ComboBox::from_id_salt("jit_opt_combo")
                            .selected_text(match self.config.jit_opt.as_str() {
                                "0" => "0 — 快速編譯（推薦探索新畫面 / Surface Go 2）",
                                "1" => "1 — 平衡優化（推薦固定刷日常 / 預熱快取）",
                                "2" => "2 — 高度優化（初次編譯較久）",
                                other => other,
                            })
                            .width(340.0)
                            .show_ui(ui, |ui| {
                                let changed = ui
                                    .selectable_value(
                                        &mut self.config.jit_opt,
                                        "0".to_string(),
                                        "0 — 快速編譯（推薦探索新畫面 / Surface Go 2）",
                                    )
                                    .changed()
                                    | ui.selectable_value(
                                        &mut self.config.jit_opt,
                                        "1".to_string(),
                                        "1 — 平衡優化（推薦固定刷日常 / 預熱快取）",
                                    )
                                    .changed()
                                    | ui.selectable_value(
                                        &mut self.config.jit_opt,
                                        "2".to_string(),
                                        "2 — 高度優化（初次編譯較久）",
                                    )
                                    .changed();
                                if changed {
                                    self.save_config();
                                }
                            });
                    });

                    ui.add_space(6.0);
                    ui.horizontal_wrapped(|ui| {
                        if ui.checkbox(&mut self.config.enable_network, "啟用網路連線").changed() {
                            self.save_config();
                            self.sync_scarletnx_network();
                        }
                        if ui.checkbox(&mut self.config.enable_webview, "啟用 WebKitGTK 公告／漫畫視窗").changed() {
                            self.save_config();
                        }
                        ui.add_enabled_ui(!running, |ui| {
                            if ui
                                .checkbox(&mut self.config.low_mem_mode, "省記憶體模式")
                                .on_hover_text(
                                    "啟用 jemalloc 快速回收（MALLOC_CONF=dirty_decay_ms:1000,muzzy_decay_ms:1000,narenas:4），JIT 編譯後自動將空閒頁還給系統",
                                )
                                .changed()
                            {
                                self.save_config();
                            }
                        });
                        if ui.checkbox(&mut self.config.show_logs, "顯示即時日誌").changed() {
                            self.save_config();
                        }
                    });

                    ui.add_space(6.0);
                    ui.horizontal(|ui| {
                        ui.label("額外參數：");
                        let resp = ui.add(
                            egui::TextEdit::singleline(&mut self.config.extra_args)
                                .desired_width(ui.available_width())
                                .hint_text("選填，例如 --sample 或 --log-level=I"),
                        );
                        if resp.changed() {
                            self.save_config();
                        }
                    });
                });

            ui.add_space(8.0);

            // 3. JIT Cache & Utilities
            egui::Frame::group(ui.style())
                .inner_margin(egui::Margin::same(10))
                .show(ui, |ui| {
                    ui.horizontal_wrapped(|ui| {
                        ui.label(
                            egui::RichText::new(format!(
                                "JIT 快取：{}（.x64.objs: {} 檔 / 舊 .so: {} 檔 {}）",
                                format_bytes(cache.total_bytes),
                                cache.x64_objs_count,
                                cache.legacy_so_count,
                                format_bytes(cache.legacy_so_bytes),
                            ))
                            .size(12.5),
                        );
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            if ui.button("建立桌面捷徑").clicked() {
                                self.create_desktop_entry();
                            }
                            if !running && ui.button("清空全部快取").clicked() {
                                self.clean_cache(false);
                            }
                            if !running && cache.legacy_so_count > 0 && ui.button("清除舊 .so 快取").clicked() {
                                self.clean_cache(true);
                            }
                        });
                    });
                });

            ui.add_space(10.0);

            // 4. Primary Action Buttons
            ui.horizontal(|ui| {
                let btn_size = egui::vec2(170.0, 42.0);
                if !running {
                    let has_java_layer = if self.config.native_mode {
                        self.has_jni_fake
                    } else {
                        self.has_jdk
                    };
                    let can_launch = self.has_runtime && self.has_bwrap && has_java_layer;
                    let btn = egui::Button::new(
                        egui::RichText::new("▶  啟動遊戲")
                            .size(17.0)
                            .strong()
                            .color(egui::Color32::WHITE),
                    )
                    .fill(if can_launch {
                        egui::Color32::from_rgb(38, 128, 235)
                    } else {
                        egui::Color32::from_rgb(80, 85, 95)
                    });
                    if ui.add_enabled(can_launch, btn.min_size(btn_size)).clicked() {
                        self.launch_game(ctx);
                    }
                } else {
                    let btn = egui::Button::new(
                        egui::RichText::new("■  停止執行")
                            .size(17.0)
                            .strong()
                            .color(egui::Color32::WHITE),
                    )
                    .fill(egui::Color32::from_rgb(205, 58, 58));
                    if ui.add(btn.min_size(btn_size)).clicked() {
                        self.stop_process();
                    }
                }

                ui.add_space(8.0);
                ui.vertical(|ui| {
                    ui.label(
                        egui::RichText::new("快捷鍵：點視窗「最大化」或按 F11 / Alt+Enter 切換全螢幕")
                            .size(12.0)
                            .color(egui::Color32::from_rgb(165, 175, 190)),
                    );
                    if let Some(ref msg) = self.toast {
                        ui.label(
                            egui::RichText::new(msg)
                                .size(12.5)
                                .color(egui::Color32::from_rgb(255, 200, 90)),
                        );
                    }
                });
            });

            // 5. Live Log Panel
            if self.config.show_logs {
                ui.add_space(10.0);
                ui.horizontal(|ui| {
                    ui.label(egui::RichText::new("即時日誌").strong());
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if ui.small_button("清除").clicked() {
                            if let Ok(mut s) = self.state.lock() {
                                s.logs.clear();
                            }
                        }
                        if ui.small_button("複製全部").clicked() {
                            ctx.copy_text(logs_snapshot.join("\n"));
                            self.toast = Some("已複製日誌到剪貼簿".to_string());
                        }
                    });
                });
                egui::Frame::dark_canvas(ui.style())
                    .inner_margin(egui::Margin::same(8))
                    .show(ui, |ui| {
                        egui::ScrollArea::vertical()
                            .stick_to_bottom(true)
                            .auto_shrink([false, false])
                            .show(ui, |ui| {
                                for line in &logs_snapshot {
                                    let color = if line.contains("FATAL") || line.contains("E/Unity") || line.contains("Error") {
                                        egui::Color32::from_rgb(255, 120, 120)
                                    } else if line.contains("W/") {
                                        egui::Color32::from_rgb(245, 205, 110)
                                    } else if line.contains("snx-") || line.contains("scarletnx-android:") {
                                        egui::Color32::from_rgb(130, 210, 255)
                                    } else {
                                        egui::Color32::from_rgb(210, 215, 225)
                                    };
                                    ui.label(
                                        egui::RichText::new(line)
                                            .monospace()
                                            .size(11.5)
                                            .color(color),
                                    );
                                }
                            });
                    });
            }
        });
    }
}

fn status_pill(ui: &mut egui::Ui, label: &str, ok: bool) {
    let (icon, color) = if ok {
        ("✔", egui::Color32::from_rgb(95, 210, 120))
    } else {
        ("✖", egui::Color32::from_rgb(240, 100, 100))
    };
    ui.label(egui::RichText::new(format!("{icon} {label}")).color(color).strong());
    ui.add_space(6.0);
}

fn setup_theme(ctx: &egui::Context) {
    let mut visuals = egui::Visuals::dark();
    visuals.window_corner_radius = egui::CornerRadius::same(8);
    visuals.panel_fill = egui::Color32::from_rgb(22, 25, 32);
    ctx.set_visuals(visuals);
}

fn setup_cjk_fonts(ctx: &egui::Context) {
    let mut candidates: Vec<PathBuf> = vec![
        PathBuf::from("/usr/share/fonts/google-droid-sans-fonts/DroidSansFallbackFull.ttf"),
        PathBuf::from("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"),
        PathBuf::from("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
        PathBuf::from("/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc"),
    ];
    // Ask fontconfig for best zh-TW sans-serif font as well
    if let Ok(out) = Command::new("fc-match")
        .args(["-f", "%{file}", "sans-serif:lang=zh-tw"])
        .output()
    {
        if out.status.success() {
            let p = String::from_utf8_lossy(&out.stdout).trim().to_string();
            if !p.is_empty() {
                candidates.insert(0, PathBuf::from(p));
            }
        }
    }

    for path in candidates {
        if let Ok(bytes) = fs::read(&path) {
            let mut fonts = egui::FontDefinitions::default();
            fonts.font_data.insert(
                "cjk".to_owned(),
                Arc::new(egui::FontData::from_owned(bytes)),
            );
            fonts
                .families
                .entry(egui::FontFamily::Proportional)
                .or_default()
                .push("cjk".to_owned());
            fonts
                .families
                .entry(egui::FontFamily::Monospace)
                .or_default()
                .push("cjk".to_owned());
            ctx.set_fonts(fonts);
            return;
        }
    }
}

fn detect_project_root() -> PathBuf {
    if let Ok(cwd) = std::env::current_dir() {
        if cwd.join("scripts/run_sandboxed.sh").exists() {
            return cwd;
        }
    }
    if let Ok(exe) = std::env::current_exe() {
        for anc in exe.ancestors() {
            if anc.join("scripts/run_sandboxed.sh").exists() {
                return anc.to_path_buf();
            }
        }
    }
    std::env::current_dir().unwrap_or_else(|_| PathBuf::from("."))
}

fn config_file_path() -> PathBuf {
    if let Some(home) = std::env::var_os("HOME") {
        PathBuf::from(home).join(".config/priconne-x86/launcher.json")
    } else {
        PathBuf::from("launcher.json")
    }
}

fn load_config(path: &Path) -> Option<LauncherConfig> {
    let text = fs::read_to_string(path).ok()?;
    serde_json::from_str(&text).ok()
}

fn find_first_package(dir: &Path) -> Option<PathBuf> {
    let entries = fs::read_dir(dir).ok()?;
    for entry in entries.flatten() {
        let p = entry.path();
        if p.is_file() {
            if let Some(ext) = p.extension().and_then(|e| e.to_str()) {
                if ext.eq_ignore_ascii_case("xapk") || ext.eq_ignore_ascii_case("apk") {
                    return Some(p);
                }
            }
        }
    }
    None
}

fn command_exists(name: &str) -> bool {
    Command::new("sh")
        .args(["-c", &format!("command -v {name} >/dev/null 2>&1")])
        .status()
        .map(|s| s.success())
        .unwrap_or(false)
}

fn detect_jdk(project_root: &Path) -> Option<PathBuf> {
    if let Some(jh) = std::env::var_os("JAVA_HOME") {
        let p = PathBuf::from(jh);
        if p.join("bin/java").exists() {
            return Some(p);
        }
    }
    let bundled = project_root.join("work/tools/jdk-21");
    if bundled.join("bin/java").exists() {
        return Some(bundled);
    }
    None
}

fn jit_cache_dir() -> Option<PathBuf> {
    std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".cache/scarletnx/android-jit"))
}

fn scan_jit_cache() -> CacheStats {
    let mut st = CacheStats::default();
    let Some(dir) = jit_cache_dir() else {
        return st;
    };
    let Ok(entries) = fs::read_dir(dir) else {
        return st;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let Ok(meta) = entry.metadata() else {
            continue;
        };
        if !meta.is_file() {
            continue;
        }
        let len = meta.len();
        st.total_bytes += len;
        let name = path.file_name().and_then(|n| n.to_str()).unwrap_or("");
        if name.ends_with(".x64.objs") {
            st.x64_objs_count += 1;
        } else if name.ends_with(".so") {
            st.legacy_so_count += 1;
            st.legacy_so_bytes += len;
        }
    }
    st
}

fn read_proc_pss_bytes(pid: u32) -> Option<u64> {
    let text = fs::read_to_string(format!("/proc/{pid}/smaps_rollup")).ok()?;
    for line in text.lines() {
        if let Some(rest) = line.strip_prefix("Pss:") {
            let kb: u64 = rest.split_whitespace().next()?.parse().ok()?;
            return Some(kb * 1024);
        }
    }
    None
}

fn find_descendant_pss(root_pid: u32) -> Option<u64> {
    let entries = fs::read_dir("/proc").ok()?;
    let mut procs: Vec<(u32, u32, String)> = Vec::new();
    for entry in entries.flatten() {
        let Ok(pid) = entry.file_name().to_string_lossy().parse::<u32>() else {
            continue;
        };
        let Ok(stat) = fs::read_to_string(format!("/proc/{pid}/stat")) else {
            continue;
        };
        let (Some(open), Some(close)) = (stat.find('('), stat.rfind(')')) else {
            continue;
        };
        let comm = stat[open + 1..close].to_string();
        let after = stat.get(close + 2..)?;
        let mut fields = after.split_whitespace();
        let _state = fields.next()?;
        let Ok(ppid) = fields.next()?.parse::<u32>() else {
            continue;
        };
        procs.push((pid, ppid, comm));
    }

    // BFS from root_pid to find all descendant PIDs
    let mut descendants: Vec<(u32, String)> = Vec::new();
    let mut queue = VecDeque::new();
    queue.push_back(root_pid);
    while let Some(cur) = queue.pop_front() {
        for (pid, ppid, comm) in &procs {
            if *ppid == cur {
                descendants.push((*pid, comm.clone()));
                queue.push_back(*pid);
            }
        }
    }

    // Prefer the scarletnx-android runtime process; fall back to largest descendant PSS
    if let Some((pid, _)) = descendants.iter().find(|(_, comm)| comm.starts_with("scarletnx")) {
        return read_proc_pss_bytes(*pid);
    }
    descendants
        .iter()
        .filter_map(|(pid, _)| read_proc_pss_bytes(*pid))
        .max()
        .or_else(|| read_proc_pss_bytes(root_pid))
}

fn format_bytes(bytes: u64) -> String {
    const KB: f64 = 1024.0;
    const MB: f64 = KB * 1024.0;
    const GB: f64 = MB * 1024.0;
    let b = bytes as f64;
    if b >= GB {
        format!("{:.2} GB", b / GB)
    } else if b >= MB {
        format!("{:.1} MB", b / MB)
    } else if b >= KB {
        format!("{:.1} KB", b / KB)
    } else {
        format!("{bytes} B")
    }
}

fn main() -> eframe::Result<()> {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([740.0, 660.0])
            .with_min_inner_size([600.0, 480.0])
            .with_title("Priconne X86 Launcher"),
        ..Default::default()
    };
    eframe::run_native(
        "Priconne X86 Launcher",
        options,
        Box::new(|cc| Ok(Box::new(LauncherApp::new(cc)))),
    )
}
