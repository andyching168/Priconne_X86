#!/usr/bin/env python3
"""Host-side WebKitGTK 6.0 helper for ScarletNX Android WebView over a Unix socket."""
import json
import os
import signal
import socket
import sys
import threading

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("WebKit", "6.0")
from gi.repository import GLib, Gtk, WebKit


class WebViewInstance:
    def __init__(self, helper, vid, width, height, ua):
        self.helper = helper
        self.vid = vid
        self.want_visible = False

        self.ucm = WebKit.UserContentManager()
        self.ucm.register_script_message_handler("Unity")
        self.ucm.connect("script-message-received::Unity", self._on_js_unity)

        # Inject window.Unity.call(msg) bridge expected by net.gree.unitywebview.CWebViewPlugin
        bridge_js = (
            "if (!window.Unity) {"
            "  window.Unity = {"
            "    call: function(msg) {"
            "      try { window.webkit.messageHandlers.Unity.postMessage(String(msg)); } catch (e) {}"
            "    }"
            "  };"
            "}"
        )
        script = WebKit.UserScript(
            bridge_js,
            WebKit.UserContentInjectedFrames.ALL_FRAMES,
            WebKit.UserScriptInjectionTime.START,
            None,
            None,
        )
        self.ucm.add_script(script)

        self.wv = WebKit.WebView(user_content_manager=self.ucm)
        settings = self.wv.get_settings()
        settings.set_enable_javascript(True)
        settings.set_enable_html5_local_storage(True)
        settings.set_enable_html5_database(True)
        if ua:
            settings.set_user_agent(ua)

        self.wv.connect("load-changed", self._on_load_changed)
        self.wv.connect("notify::estimated-load-progress", self._on_progress)
        self.wv.connect("notify::title", self._on_title)
        self.wv.connect("decide-policy", self._on_decide_policy)

        self.win = Gtk.Window(title="Priconne WebView")
        self.win.set_default_size(max(480, min(width or 960, 1280)), max(360, min(height or 600, 900)))
        self.win.set_child(self.wv)
        self.win.connect("close-request", self._on_close_request)

    def _on_close_request(self, _win):
        self.want_visible = False
        self.win.set_visible(False)
        self.helper.send_event({"evt": "closed", "id": self.vid})
        return True  # hide instead of destroying so Unity can reuse the WebView

    def _on_js_unity(self, _ucm, result):
        try:
            msg = result.to_string() if hasattr(result, "to_string") else str(result)
        except Exception:
            msg = ""
        self.helper.send_event({"evt": "jsCall", "id": self.vid, "iface": "Unity", "msg": msg})

    def _on_load_changed(self, wv, load_event):
        uri = wv.get_uri() or ""
        if load_event == WebKit.LoadEvent.STARTED:
            self.helper.send_event({"evt": "pageStarted", "id": self.vid, "url": uri})
        elif load_event == WebKit.LoadEvent.FINISHED:
            self.helper.send_event({
                "evt": "pageFinished",
                "id": self.vid,
                "url": uri,
                "canBack": wv.can_go_back(),
                "canForward": wv.can_go_forward(),
            })

    def _on_progress(self, wv, _pspec):
        pct = int(round(wv.get_estimated_load_progress() * 100))
        self.helper.send_event({"evt": "progress", "id": self.vid, "progress": pct})

    def _on_title(self, wv, _pspec):
        title = wv.get_title() or ""
        if title:
            self.win.set_title(title)
        self.helper.send_event({"evt": "title", "id": self.vid, "title": title})

    def _on_decide_policy(self, _wv, decision, decision_type):
        if decision_type == WebKit.PolicyDecisionType.NAVIGATION_ACTION:
            nav = decision.get_navigation_action()
            req = nav.get_request()
            uri = req.get_uri() or ""
            if uri and not uri.startswith(("http://", "https://", "about:", "data:", "file:", "blob:")):
                decision.ignore()
                self.helper.send_event({"evt": "navUrl", "id": self.vid, "url": uri})
                return True
        return False

    def load_url(self, url, headers=None):
        req = WebKit.URIRequest.new(url)
        if headers:
            hdrs = req.get_http_headers()
            if hdrs is not None:
                for k, v in headers.items():
                    if k and v is not None:
                        hdrs.append(str(k), str(v))
        self.wv.load_request(req)
        if self.want_visible:
            self.win.present()

    def load_data(self, base_url, data):
        self.wv.load_html(data or "", base_url or "about:blank")
        if self.want_visible:
            self.win.present()

    def set_visible(self, visible):
        self.want_visible = bool(visible)
        if self.want_visible:
            self.win.present()
        else:
            self.win.set_visible(False)

    def eval_js(self, script, req_id):
        def _done(wv, res):
            val = "null"
            try:
                js_val = wv.evaluate_javascript_finish(res)
                if js_val is not None:
                    val = js_val.to_string()
            except Exception:
                pass
            if req_id:
                self.helper.send_event({"evt": "jsResult", "id": self.vid, "reqId": req_id, "value": val})
        self.wv.evaluate_javascript(script, -1, None, None, None, _done)

    def destroy(self):
        self.win.destroy()


class WebViewHelper:
    def __init__(self, sock_path):
        self.sock_path = sock_path
        self.views = {}
        self.client_lock = threading.Lock()
        self.client_conn = None
        self.running = True
        self.app = Gtk.Application(application_id=None)
        self.app.connect("activate", self._on_activate)

    def _on_activate(self, app):
        # Keep the GTK application alive even when all WebView windows are hidden
        app.hold()

    def send_event(self, obj):
        line = (json.dumps(obj, ensure_ascii=False) + "\n").encode("utf-8")
        with self.client_lock:
            conn = self.client_conn
            if conn is not None:
                try:
                    conn.sendall(line)
                except OSError:
                    self.client_conn = None

    def _handle_cmd(self, msg):
        cmd = msg.get("cmd")
        vid = msg.get("id")
        if cmd == "create":
            if vid not in self.views:
                self.views[vid] = WebViewInstance(
                    self, vid, msg.get("w", 960), msg.get("h", 600), msg.get("ua", "")
                )
        elif vid in self.views:
            v = self.views[vid]
            if cmd == "loadUrl":
                v.load_url(msg.get("url", "about:blank"), msg.get("headers"))
            elif cmd == "loadData":
                v.load_data(msg.get("baseUrl", "about:blank"), msg.get("data", ""))
            elif cmd == "setVisible":
                v.set_visible(msg.get("visible", False))
            elif cmd == "setSize":
                w, h = msg.get("w", 960), msg.get("h", 600)
                if w > 100 and h > 100:
                    v.win.set_default_size(min(w, 1280), min(h, 900))
            elif cmd == "setUa":
                ua = msg.get("ua")
                if ua:
                    v.wv.get_settings().set_user_agent(ua)
            elif cmd == "evalJs":
                v.eval_js(msg.get("script", ""), msg.get("reqId", 0))
            elif cmd == "goBack":
                v.wv.go_back()
            elif cmd == "goForward":
                v.wv.go_forward()
            elif cmd == "reload":
                v.wv.reload()
            elif cmd == "stopLoading":
                v.wv.stop_loading()
            elif cmd == "destroy":
                v.destroy()
                del self.views[vid]
        return False

    def _server_thread(self):
        try:
            os.unlink(self.sock_path)
        except FileNotFoundError:
            pass
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(self.sock_path)
        os.chmod(self.sock_path, 0o600)
        srv.listen(4)
        srv.settimeout(1.0)
        while self.running:
            try:
                conn, _ = srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with self.client_lock:
                self.client_conn = conn
            buf = b""
            try:
                while self.running:
                    chunk = conn.recv(65536)
                    if not chunk:
                        break
                    buf += chunk
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        if not line.strip():
                            continue
                        try:
                            msg = json.loads(line.decode("utf-8", "replace"))
                            GLib.idle_add(self._handle_cmd, msg)
                        except Exception:
                            pass
            except OSError:
                pass
            finally:
                with self.client_lock:
                    if self.client_conn is conn:
                        self.client_conn = None
                try:
                    conn.close()
                except OSError:
                    pass
        srv.close()
        try:
            os.unlink(self.sock_path)
        except OSError:
            pass

    def run(self):
        t = threading.Thread(target=self._server_thread, daemon=True)
        t.start()
        signal.signal(signal.SIGTERM, lambda *_: self.quit())
        signal.signal(signal.SIGINT, lambda *_: self.quit())
        self.app.run(None)

    def quit(self):
        self.running = False
        GLib.idle_add(self.app.quit)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(1)
    WebViewHelper(sys.argv[1]).run()
