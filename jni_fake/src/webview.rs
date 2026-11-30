//! `net/gree/unitywebview/CWebViewPlugin` Unix domain socket bridge to `scripts/webview_helper.py`.

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use core::any::Any;
use core::sync::atomic::{AtomicBool, AtomicI32, AtomicU64, Ordering};
#[cfg(feature = "std")]
use std::io::{BufRead, BufReader, Write};
#[cfg(feature = "std")]
use std::net::Shutdown;
#[cfg(feature = "std")]
use std::os::unix::net::UnixStream;

use crate::registry::ClassRegistry;
#[cfg(feature = "std")]
use crate::sync::Mutex;
use crate::types::*;
use crate::JniRuntime;

static FORCE_BRING_TO_FRONT: AtomicBool = AtomicBool::new(false);
static NEXT_WEBVIEW_ID: AtomicU64 = AtomicU64::new(1);

/// What the game shows in each WebView, kept for a host without a browser of its own: the Switch build draws a
/// button over the area of the one on screen and opens the system browser at its URL (`jni_fake_webview_shown`).
#[derive(Default)]
struct Shown {
    url: String,
    visible: bool,
    margins: [i32; 4], // left, top, right, bottom, in display pixels
    seq: u64,          // the last change, so the newest view wins
}

static SHOWN: crate::sync::Mutex<BTreeMap<u64, Shown>> = crate::sync::Mutex::new(BTreeMap::new());
static SHOWN_SEQ: AtomicU64 = AtomicU64::new(1);

fn shown_update(vid: u64, f: impl FnOnce(&mut Shown)) {
    if let Ok(mut views) = SHOWN.lock() {
        let s = views.entry(vid).or_default();
        f(s);
        s.seq = SHOWN_SEQ.fetch_add(1, Ordering::Relaxed);
    }
}

fn shown_remove(vid: u64) {
    if let Ok(mut views) = SHOWN.lock() {
        views.remove(&vid);
    }
}

/// The WebView on screen, the most recently changed one if several are: its URL into `url` (NUL-terminated, cut to
/// `url_cap` bytes) and its area into `rect` (x, y, width, height in display pixels). False when none is shown, or
/// the one shown has no URL to open (LoadHTML content).
///
/// # Safety
/// `url` must point to `url_cap` writable bytes and `rect` to four writable `i32`s, or be null.
#[no_mangle]
pub unsafe extern "C" fn jni_fake_webview_shown(url: *mut core::ffi::c_char, url_cap: usize, rect: *mut i32) -> bool {
    let Ok(views) = SHOWN.lock() else { return false };
    let Some(s) = views
        .values()
        .filter(|s| s.visible && s.url.starts_with("http"))
        .max_by_key(|s| s.seq)
    else {
        return false;
    };
    if !url.is_null() && url_cap > 0 {
        let n = s.url.len().min(url_cap - 1);
        core::ptr::copy_nonoverlapping(s.url.as_ptr(), url as *mut u8, n);
        *url.add(n) = 0;
    }
    if !rect.is_null() {
        let cfg = crate::global_runtime().config();
        let [l, t, r, b] = s.margins;
        *rect = l;
        *rect.add(1) = t;
        *rect.add(2) = (cfg.display_width - l - r).max(0);
        *rect.add(3) = (cfg.display_height - t - b).max(0);
    }
    true
}

struct SharedNavState {
    can_go_back: AtomicBool,
    can_go_forward: AtomicBool,
    progress_pct: AtomicI32,
}

impl Default for SharedNavState {
    fn default() -> Self {
        Self {
            can_go_back: AtomicBool::new(false),
            can_go_forward: AtomicBool::new(false),
            progress_pct: AtomicI32::new(0),
        }
    }
}

struct WebViewState {
    vid: u64,
    game_object: String,
    initialized: bool,
    visible: bool,
    headers: BTreeMap<String, String>,
    #[cfg(feature = "std")]
    stream: Arc<Mutex<Option<UnixStream>>>,
    nav: Arc<SharedNavState>,
}

impl Default for WebViewState {
    fn default() -> Self {
        Self {
            vid: NEXT_WEBVIEW_ID.fetch_add(1, Ordering::Relaxed),
            game_object: String::new(),
            initialized: false,
            visible: false,
            headers: BTreeMap::new(),
            #[cfg(feature = "std")]
            stream: Arc::new(Mutex::new(None)),
            nav: Arc::new(SharedNavState::default()),
        }
    }
}

impl WebViewState {
    #[cfg(feature = "std")]
    fn send_json_line(&self, line: &str) {
        if let Ok(mut guard) = self.stream.lock() {
            if let Some(ref mut sock) = *guard {
                let mut payload = String::with_capacity(line.len() + 1);
                payload.push_str(line);
                if !payload.ends_with('\n') {
                    payload.push('\n');
                }
                if sock.write_all(payload.as_bytes()).is_err() {
                    *guard = None;
                }
            }
        }
    }

    #[cfg(not(feature = "std"))]
    fn send_json_line(&self, _line: &str) {}
}

fn with_or_init_instance<T: Any + Send + Default + 'static, R>(
    rt: &JniRuntime,
    h: JHandle,
    f: impl FnOnce(&mut T) -> R,
) -> Option<R> {
    let arc = rt.objects.with_object(h, |obj| match obj {
        JObjectData::Instance { state, .. } => Some(Arc::clone(state)),
        _ => None,
    })??;
    let mut guard = arc.lock().ok()?;
    if !guard.is::<T>() {
        *guard = Box::new(T::default());
    }
    let concrete = guard.downcast_mut::<T>()?;
    Some(f(concrete))
}

// ---------------------------------------------------------------------------
// Minimal dependency-free JSON serialization & parsing matching webview_helper.py
// ---------------------------------------------------------------------------

pub fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

pub fn format_cmd_create(vid: u64, w: i32, h: i32, ua: &str) -> String {
    format!(
        "{{\"cmd\":\"create\",\"id\":{},\"w\":{},\"h\":{},\"ua\":{}}}",
        vid,
        w,
        h,
        json_escape(ua)
    )
}

pub fn format_cmd_load_url(vid: u64, url: &str, headers: &BTreeMap<String, String>) -> String {
    if headers.is_empty() {
        format!(
            "{{\"cmd\":\"loadUrl\",\"id\":{},\"url\":{}}}",
            vid,
            json_escape(url)
        )
    } else {
        let mut hdrs = String::from("{");
        for (i, (k, v)) in headers.iter().enumerate() {
            if i > 0 {
                hdrs.push(',');
            }
            hdrs.push_str(&json_escape(k));
            hdrs.push(':');
            hdrs.push_str(&json_escape(v));
        }
        hdrs.push('}');
        format!(
            "{{\"cmd\":\"loadUrl\",\"id\":{},\"url\":{},\"headers\":{}}}",
            vid,
            json_escape(url),
            hdrs
        )
    }
}

pub fn format_cmd_load_data(vid: u64, base_url: &str, data: &str) -> String {
    format!(
        "{{\"cmd\":\"loadData\",\"id\":{},\"baseUrl\":{},\"data\":{}}}",
        vid,
        json_escape(base_url),
        json_escape(data)
    )
}

pub fn format_cmd_set_visible(vid: u64, visible: bool) -> String {
    format!(
        "{{\"cmd\":\"setVisible\",\"id\":{},\"visible\":{}}}",
        vid, visible
    )
}

pub fn format_cmd_set_size(vid: u64, w: i32, h: i32) -> String {
    format!("{{\"cmd\":\"setSize\",\"id\":{},\"w\":{},\"h\":{}}}", vid, w, h)
}

pub fn format_cmd_eval_js(vid: u64, script: &str, req_id: u64) -> String {
    format!(
        "{{\"cmd\":\"evalJs\",\"id\":{},\"script\":{},\"reqId\":{}}}",
        vid,
        json_escape(script),
        req_id
    )
}

pub fn format_cmd_simple(cmd: &str, vid: u64) -> String {
    format!("{{\"cmd\":{},\"id\":{}}}", json_escape(cmd), vid)
}

/// Locate the value slice right after `"key" :` (ensuring `"key"` is a JSON property name, not a value).
#[cfg_attr(not(feature = "std"), allow(dead_code))]
fn find_json_field_value<'a>(line: &'a str, key: &str) -> Option<&'a str> {
    let needle = format!("\"{}\"", key);
    let mut search_start = 0;
    while let Some(rel) = line[search_start..].find(&needle) {
        let after_key_idx = search_start + rel + needle.len();
        let rest = line[after_key_idx..].trim_start();
        if let Some(after_colon) = rest.strip_prefix(':') {
            return Some(after_colon.trim_start());
        }
        search_start = after_key_idx;
    }
    None
}

/// Extract a string field `"key": "..."` from a flat JSON object line.
#[cfg_attr(not(feature = "std"), allow(dead_code))]
fn extract_json_str(line: &str, key: &str) -> Option<String> {
    let after_colon = find_json_field_value(line, key)?;
    if !after_colon.starts_with('"') {
        return None;
    }
    let mut chars = after_colon[1..].chars();
    let mut out = String::new();
    while let Some(c) = chars.next() {
        match c {
            '"' => return Some(out),
            '\\' => match chars.next()? {
                '"' => out.push('"'),
                '\\' => out.push('\\'),
                '/' => out.push('/'),
                'n' => out.push('\n'),
                'r' => out.push('\r'),
                't' => out.push('\t'),
                'u' => {
                    let hex: String = chars.by_ref().take(4).collect();
                    if let Ok(code) = u32::from_str_radix(&hex, 16) {
                        if let Some(ch) = char::from_u32(code) {
                            out.push(ch);
                        }
                    }
                }
                other => out.push(other),
            },
            other => out.push(other),
        }
    }
    None
}

#[cfg_attr(not(feature = "std"), allow(dead_code))]
fn extract_json_bool(line: &str, key: &str) -> Option<bool> {
    let after_colon = find_json_field_value(line, key)?;
    if after_colon.starts_with("true") {
        Some(true)
    } else if after_colon.starts_with("false") {
        Some(false)
    } else {
        None
    }
}

#[cfg_attr(not(feature = "std"), allow(dead_code))]
fn extract_json_i32(line: &str, key: &str) -> Option<i32> {
    let after_colon = find_json_field_value(line, key)?;
    let num_str: String = after_colon
        .chars()
        .take_while(|c| c.is_ascii_digit() || *c == '-')
        .collect();
    num_str.parse::<i32>().ok()
}

#[cfg_attr(not(feature = "std"), allow(dead_code))]
fn handle_helper_event(rt: &JniRuntime, game_object: &str, nav: &SharedNavState, line: &str) {
    let Some(evt) = extract_json_str(line, "evt") else {
        return;
    };
    match evt.as_str() {
        "jsCall" => {
            let msg = extract_json_str(line, "msg").unwrap_or_default();
            if !game_object.is_empty() {
                crate::unity::send_message(rt, game_object, "CallFromJS", &msg);
            }
        }
        "pageStarted" => {
            let url = extract_json_str(line, "url").unwrap_or_default();
            if !game_object.is_empty() {
                crate::unity::send_message(rt, game_object, "CallOnStarted", &url);
            }
        }
        "pageFinished" => {
            if let Some(b) = extract_json_bool(line, "canBack") {
                nav.can_go_back.store(b, Ordering::Relaxed);
            }
            if let Some(f) = extract_json_bool(line, "canForward") {
                nav.can_go_forward.store(f, Ordering::Relaxed);
            }
            nav.progress_pct.store(100, Ordering::Relaxed);
            let url = extract_json_str(line, "url").unwrap_or_default();
            if !game_object.is_empty() {
                crate::unity::send_message(rt, game_object, "CallOnLoaded", &url);
            }
        }
        "navUrl" => {
            let url = extract_json_str(line, "url").unwrap_or_default();
            if !game_object.is_empty() {
                crate::unity::send_message(rt, game_object, "CallOnHooked", &url);
            }
        }
        "progress" => {
            if let Some(pct) = extract_json_i32(line, "progress") {
                nav.progress_pct.store(pct.clamp(0, 100), Ordering::Relaxed);
            }
        }
        _ => {}
    }
}

// ---------------------------------------------------------------------------
// JNI method & field handlers
// ---------------------------------------------------------------------------

fn wv_get_force_bring_to_front(_rt: &JniRuntime, _this: JHandle) -> JniResult<JniRet> {
    Ok(JniRet::Bool(FORCE_BRING_TO_FRONT.load(Ordering::Relaxed)))
}

fn wv_set_force_bring_to_front(_rt: &JniRuntime, _this: JHandle, val: JniArg) -> JniResult<()> {
    FORCE_BRING_TO_FRONT.store(val.as_bool(), Ordering::Relaxed);
    Ok(())
}

fn wv_ctor(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |_st| {});
    Ok(JniRet::Void)
}

#[cfg(feature = "std")]
fn wv_init_impl(rt: &JniRuntime, this: JHandle, game_object: String, ua: String) {
    let cfg = rt.config();
    let w = cfg.display_width.max(480);
    let h = cfg.display_height.max(360);
    let sock_path = cfg.webview_socket_path;

    let connect_res = if sock_path.is_empty() {
        None
    } else {
        UnixStream::connect(&sock_path).ok()
    };

    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.game_object = game_object.clone();
        st.initialized = true;
        let vid = st.vid;

        if let Some(stream) = connect_res {
            if let Ok(reader_stream) = stream.try_clone() {
                let nav = Arc::clone(&st.nav);
                let go = game_object;
                let _ = std::thread::Builder::new()
                    .name(format!("jni_fake_wv_{vid}"))
                    .spawn(move || {
                        let reader = BufReader::new(reader_stream);
                        for line in reader.lines() {
                            let Ok(line) = line else { break };
                            if line.trim().is_empty() {
                                continue;
                            }
                            handle_helper_event(crate::global_runtime(), &go, &nav, &line);
                        }
                    });
            }
            if let Ok(mut guard) = st.stream.lock() {
                *guard = Some(stream);
            }
            let effective_ua = if ua.is_empty() {
                "Mozilla/5.0 (Linux; Android 15; Mobile) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36"
            } else {
                ua.as_str()
            };
            st.send_json_line(&format_cmd_create(vid, w, h, effective_ua));
        }
    });
}

#[cfg(not(feature = "std"))]
fn wv_init_impl(rt: &JniRuntime, this: JHandle, game_object: String, _ua: String) {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.game_object = game_object;
        st.initialized = true;
    });
}

/// `Init(Ljava/lang/String;ZZILjava/lang/String;IZ)V`
fn wv_init_full(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let game_object = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let ua = args
        .get(4)
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    wv_init_impl(rt, this, game_object, ua);
    Ok(JniRet::Void)
}

/// `Init(Ljava/lang/String;ZZILjava/lang/String;)V`
fn wv_init_5(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    wv_init_full(rt, this, args)
}

/// `Init(Ljava/lang/String;ZZLjava/lang/String;)V`
fn wv_init_4(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let game_object = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let ua = args
        .get(3)
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    wv_init_impl(rt, this, game_object, ua);
    Ok(JniRet::Void)
}

/// `Init(Ljava/lang/String;Z)V`
fn wv_init_2(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let game_object = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    wv_init_impl(rt, this, game_object, String::new());
    Ok(JniRet::Void)
}

fn wv_destroy(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        shown_remove(st.vid);
        st.send_json_line(&format_cmd_simple("destroy", st.vid));
        st.initialized = false;
        st.visible = false;
        #[cfg(feature = "std")]
        if let Ok(mut guard) = st.stream.lock() {
            if let Some(sock) = guard.take() {
                let _ = sock.shutdown(Shutdown::Both);
            }
        }
    });
    Ok(JniRet::Void)
}

fn wv_load_url(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let url = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_else(|| "about:blank".to_string());
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        jf_debug!("[jni_fake/wv] LoadURL({}) headers={:?}", url, st.headers);
        shown_update(st.vid, |s| s.url = url.clone());
        let cmd = format_cmd_load_url(st.vid, &url, &st.headers);
        st.send_json_line(&cmd);
    });
    Ok(JniRet::Void)
}

fn wv_load_html(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let html = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let base_url = args
        .get(1)
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_else(|| "about:blank".to_string());
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        shown_update(st.vid, |s| s.url.clear()); // nothing a browser could open
        let cmd = format_cmd_load_data(st.vid, &base_url, &html);
        st.send_json_line(&cmd);
    });
    Ok(JniRet::Void)
}

fn wv_evaluate_js(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let js = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        let cmd = format_cmd_eval_js(st.vid, &js, 0);
        st.send_json_line(&cmd);
    });
    Ok(JniRet::Void)
}

fn wv_set_visibility(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let visible = args.first().map(|a| a.as_bool()).unwrap_or(false);
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.visible = visible;
        shown_update(st.vid, |s| s.visible = visible);
        let cmd = format_cmd_set_visible(st.vid, visible);
        st.send_json_line(&cmd);
    });
    Ok(JniRet::Void)
}

fn wv_set_margins(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let left = args.first().map(|a| a.as_int()).unwrap_or(0);
    let top = args.get(1).map(|a| a.as_int()).unwrap_or(0);
    let right = args.get(2).map(|a| a.as_int()).unwrap_or(0);
    let bottom = args.get(3).map(|a| a.as_int()).unwrap_or(0);
    let cfg = rt.config();
    let w = (cfg.display_width - left - right).max(200);
    let h = (cfg.display_height - top - bottom).max(200);
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        shown_update(st.vid, |s| s.margins = [left, top, right, bottom]);
        let cmd = format_cmd_set_size(st.vid, w, h);
        st.send_json_line(&cmd);
    });
    Ok(JniRet::Void)
}

fn wv_add_custom_header(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = args
        .get(1)
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    if !key.is_empty() {
        with_or_init_instance::<WebViewState, _>(rt, this, |st| {
            st.headers.insert(key, val);
        });
    }
    Ok(JniRet::Void)
}

fn wv_get_custom_header_value(
    rt: &JniRuntime,
    this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.headers.get(&key).cloned()
    })
    .flatten();
    match val {
        Some(v) => Ok(JniRet::Object(rt.new_string(v))),
        None => Ok(JniRet::Object(NULL_HANDLE)),
    }
}

fn wv_remove_custom_header(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.headers.remove(&key);
    });
    Ok(JniRet::Void)
}

fn wv_clear_custom_header(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.headers.clear();
    });
    Ok(JniRet::Void)
}

fn wv_go_back(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.send_json_line(&format_cmd_simple("goBack", st.vid));
    });
    Ok(JniRet::Void)
}

fn wv_go_forward(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.send_json_line(&format_cmd_simple("goForward", st.vid));
    });
    Ok(JniRet::Void)
}

fn wv_reload(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.send_json_line(&format_cmd_simple("reload", st.vid));
    });
    Ok(JniRet::Void)
}

fn wv_can_go_back(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let v = with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.nav.can_go_back.load(Ordering::Relaxed)
    })
    .unwrap_or(false);
    Ok(JniRet::Bool(v))
}

fn wv_can_go_forward(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let v = with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.nav.can_go_forward.load(Ordering::Relaxed)
    })
    .unwrap_or(false);
    Ok(JniRet::Bool(v))
}

fn wv_is_initialized(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let v = with_or_init_instance::<WebViewState, _>(rt, this, |st| st.initialized)
        .unwrap_or(false);
    Ok(JniRet::Bool(v))
}

fn wv_progress(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let pct = with_or_init_instance::<WebViewState, _>(rt, this, |st| {
        st.nav.progress_pct.load(Ordering::Relaxed)
    })
    .unwrap_or(0);
    Ok(JniRet::Float(pct as f32 / 100.0))
}

fn wv_noop_void(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------

pub fn register_classes(reg: &mut ClassRegistry) {
    reg.register(
        ClassBuilder::new("net/gree/unitywebview/CWebViewPlugin")
            .static_field(
                "forceBringToFront",
                "Z",
                wv_get_force_bring_to_front,
                Some(wv_set_force_bring_to_front),
            )
            .method("<init>", "()V", wv_ctor)
            .method(
                "Init",
                "(Ljava/lang/String;ZZILjava/lang/String;I[Ljava/lang/String;)V",
                wv_init_full,
            )
            .method(
                "Init",
                "(Ljava/lang/String;ZZILjava/lang/String;IZ)V",
                wv_init_full,
            )
            .method(
                "Init",
                "(Ljava/lang/String;ZZILjava/lang/String;)V",
                wv_init_5,
            )
            .method("Init", "(Ljava/lang/String;ZZLjava/lang/String;)V", wv_init_4)
            .method("Init", "(Ljava/lang/String;Z)V", wv_init_2)
            .method("Destroy", "()V", wv_destroy)
            .method("LoadURL", "(Ljava/lang/String;)V", wv_load_url)
            .method(
                "LoadHTML",
                "(Ljava/lang/String;Ljava/lang/String;)V",
                wv_load_html,
            )
            .method("EvaluateJS", "(Ljava/lang/String;)V", wv_evaluate_js)
            .method("SetVisibility", "(Z)V", wv_set_visibility)
            .method("SetMargins", "(IIIIZ)V", wv_set_margins)
            .method("SetMargins", "(IIII)V", wv_set_margins)
            .method(
                "AddCustomHeader",
                "(Ljava/lang/String;Ljava/lang/String;)V",
                wv_add_custom_header,
            )
            .method(
                "GetCustomHeaderValue",
                "(Ljava/lang/String;)Ljava/lang/String;",
                wv_get_custom_header_value,
            )
            .method(
                "RemoveCustomHeader",
                "(Ljava/lang/String;)V",
                wv_remove_custom_header,
            )
            .method("ClearCustomHeader", "()V", wv_clear_custom_header)
            .method("GoBack", "()V", wv_go_back)
            .method("GoForward", "()V", wv_go_forward)
            .method("Reload", "()V", wv_reload)
            .method("CanGoBack", "()Z", wv_can_go_back)
            .method("CanGoForward", "()Z", wv_can_go_forward)
            .method("IsInitialized", "()Z", wv_is_initialized)
            .method("GetMessage", "()Ljava/lang/String;", |_, _, _| {
                Ok(JniRet::Object(NULL_HANDLE))
            })
            .method("Progress", "()F", wv_progress)
            .method("SetAlertDialogEnabled", "(Z)V", wv_noop_void)
            .method("SetCameraAccess", "(Z)V", wv_noop_void)
            .method("SetMicrophoneAccess", "(Z)V", wv_noop_void)
            .method("SetNetworkAvailable", "(Z)V", wv_noop_void)
            .method("SetTextZoom", "(I)V", wv_noop_void)
            .method("SetScrollbarsVisibility", "(Z)V", wv_noop_void)
            .method("SetInteractionEnabled", "(Z)V", wv_noop_void)
            .method(
                "SetBasicAuthInfo",
                "(Ljava/lang/String;Ljava/lang/String;)V",
                wv_noop_void,
            )
            .method("ClearCookies", "()V", wv_noop_void)
            .method("SaveCookies", "()V", wv_noop_void)
            .method("GetCookies", "(Ljava/lang/String;)V", wv_noop_void)
            .method("ClearCache", "(Z)V", wv_noop_void)
            .build(),
    );
}

// ---------------------------------------------------------------------------
// Unit tests
// ---------------------------------------------------------------------------

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_webview_class_registered() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);
        assert!(reg
            .get_class("net/gree/unitywebview/CWebViewPlugin")
            .is_some());
    }

    #[test]
    fn test_json_command_serialization_matches_helper() {
        let create = format_cmd_create(1, 1440, 810, "Mozilla/5.0 \"Test\"");
        assert_eq!(
            create,
            r#"{"cmd":"create","id":1,"w":1440,"h":810,"ua":"Mozilla/5.0 \"Test\""}"#
        );

        let mut hdrs = BTreeMap::new();
        let load_plain = format_cmd_load_url(1, "https://example.com/news?a=1&b=2", &hdrs);
        assert_eq!(
            load_plain,
            r#"{"cmd":"loadUrl","id":1,"url":"https://example.com/news?a=1&b=2"}"#
        );

        hdrs.insert("X-Token".to_string(), "abc\\123".to_string());
        let load_hdr = format_cmd_load_url(1, "https://example.com", &hdrs);
        assert_eq!(
            load_hdr,
            r#"{"cmd":"loadUrl","id":1,"url":"https://example.com","headers":{"X-Token":"abc\\123"}}"#
        );

        let load_data = format_cmd_load_data(2, "https://base/", "<h1>Hi\n</h1>");
        assert_eq!(
            load_data,
            r#"{"cmd":"loadData","id":2,"baseUrl":"https://base/","data":"<h1>Hi\n</h1>"}"#
        );

        assert_eq!(
            format_cmd_set_visible(2, true),
            r#"{"cmd":"setVisible","id":2,"visible":true}"#
        );
        assert_eq!(
            format_cmd_set_size(2, 960, 600),
            r#"{"cmd":"setSize","id":2,"w":960,"h":600}"#
        );
        assert_eq!(
            format_cmd_eval_js(2, "Unity.call('ok')", 0),
            r#"{"cmd":"evalJs","id":2,"script":"Unity.call('ok')","reqId":0}"#
        );
        assert_eq!(
            format_cmd_simple("goBack", 2),
            r#"{"cmd":"goBack","id":2}"#
        );
        assert_eq!(
            format_cmd_simple("destroy", 2),
            r#"{"cmd":"destroy","id":2}"#
        );
    }

    #[test]
    fn test_helper_event_parsing() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        let nav = SharedNavState::default();
        assert!(!nav.can_go_back.load(Ordering::Relaxed));
        assert!(!nav.can_go_forward.load(Ordering::Relaxed));

        handle_helper_event(
            &rt,
            "WebViewObject",
            &nav,
            r#"{"evt":"pageFinished","id":1,"url":"https://example.com","canBack":true,"canForward":false}"#,
        );
        assert!(nav.can_go_back.load(Ordering::Relaxed));
        assert!(!nav.can_go_forward.load(Ordering::Relaxed));
        assert_eq!(nav.progress_pct.load(Ordering::Relaxed), 100);

        handle_helper_event(
            &rt,
            "WebViewObject",
            &nav,
            r#"{"evt":"progress","id":1,"progress":42}"#,
        );
        assert_eq!(nav.progress_pct.load(Ordering::Relaxed), 42);
    }

    #[test]
    fn test_force_bring_to_front_static_field() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        wv_set_force_bring_to_front(&rt, NULL_HANDLE, JniArg::Bool(true)).unwrap();
        assert!(wv_get_force_bring_to_front(&rt, NULL_HANDLE)
            .unwrap()
            .into_bool());
        wv_set_force_bring_to_front(&rt, NULL_HANDLE, JniArg::Bool(false)).unwrap();
        assert!(!wv_get_force_bring_to_front(&rt, NULL_HANDLE)
            .unwrap()
            .into_bool());
    }
}
