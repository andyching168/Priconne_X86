#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Containerless Bubblewrap (bwrap) Android VFS sandbox launcher for ScarletNX Android runtime.
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <path-to-apk-or-xapk> [scarletnx-android options...]" >&2
    echo "Example: $0 ./game.xapk --jit-opt=0" >&2
    exit 1
fi

APP_PATH="$(realpath "$1")"
shift

if [ ! -f "$APP_PATH" ]; then
    echo "Error: APK/XAPK not found: $APP_PATH" >&2
    exit 1
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${SNX_BUILD_DIR:-$ROOT/work/build-android}"
JDK_DIR="${SNX_JAVA_HOME:-${JAVA_HOME:-$ROOT/work/tools/jdk-21}}"

if [ ! -x "$BUILD_DIR/scarletnx-android" ]; then
    echo "Error: $BUILD_DIR/scarletnx-android not found. Run ./scripts/setup_and_build.sh first." >&2
    exit 1
fi
# JVM-free mode (jni_fake): enabled by SNX_JNI_FAKE=1 or a --no-jvm argument
NO_JVM=0
[ "${SNX_JNI_FAKE:-0}" = "1" ] && NO_JVM=1
for arg in "$@"; do
    [ "$arg" = "--no-jvm" ] && NO_JVM=1
done
JAVA_BINDS=()
JAVA_ARGS=()
if [ "$NO_JVM" -eq 1 ]; then
    if [ ! -f "$BUILD_DIR/libjni_fake.so" ]; then
        echo "Error: $BUILD_DIR/libjni_fake.so not found (required for JVM-free mode)." >&2
        exit 1
    fi
    JAVA_ARGS+=(--no-jvm)
else
    if [ ! -d "$JDK_DIR" ]; then
        echo "Error: JDK 21+ directory not found at $JDK_DIR (set JAVA_HOME or SNX_JAVA_HOME)." >&2
        exit 1
    fi
    JAVA_BINDS+=(--ro-bind "$JDK_DIR" /opt/jdk-21)
    JAVA_ARGS+=(--java-home=/opt/jdk-21)
fi

mkdir -p "$ROOT/work/sandbox_shots" "$ROOT/work/snx_data/home" \
         "$HOME/.cache/scarletnx" "$HOME/.local/share/scarletnx" "$HOME/.config/scarletnx"

# Enable networking in ScarletNX settings if not already configured
if [ ! -f "$HOME/.config/scarletnx/settings.ini" ]; then
    printf "[Network]\nnetwork = 1\n" > "$HOME/.config/scarletnx/settings.ini"
fi

EXTRA_ARGS=()
for p in /usr/share/libdrm /usr/share/xkeyboard-config-2 /usr/share/X11/xkb /usr/share/mime \
         /usr/share/icons /etc/fonts /etc/pki /etc/ssl /etc/ca-certificates \
         /sys/dev/char /sys/devices /sys/bus/pci; do
    [ -e "$p" ] && EXTRA_ARGS+=(--ro-bind "$p" "$p")
done

# Prefer pure-Cairo libdecor plugin inside the sandbox to avoid GTK/glycin icon loader issues
for plugin in /usr/lib64/libdecor/plugins-1/libdecor-cairo.so \
              /usr/lib/x86_64-linux-gnu/libdecor/plugins-1/libdecor-cairo.so \
              /usr/lib/libdecor/plugins-1/libdecor-cairo.so; do
    if [ -f "$plugin" ]; then
        EXTRA_ARGS+=(--dir /opt/libdecor --ro-bind "$plugin" /opt/libdecor/libdecor-cairo.so --setenv LIBDECOR_PLUGIN_DIR /opt/libdecor)
        break
    fi
done

# Bind host shared library directories (Fedora/Arch: /usr/lib64, Debian/Ubuntu: /usr/lib)
LIB_BINDS=()
[ -d /usr/lib64 ] && LIB_BINDS+=(--ro-bind /usr/lib64 /usr/lib64 --symlink usr/lib64 /lib64)
[ -d /usr/lib/x86_64-linux-gnu ] && LIB_BINDS+=(--ro-bind /usr/lib /usr/lib --symlink usr/lib /lib)
[ -d /lib/x86_64-linux-gnu ] && [ ! -L /lib ] && LIB_BINDS+=(--ro-bind /lib/x86_64-linux-gnu /lib/x86_64-linux-gnu)

# GUI & audio socket passthrough for interactive windowed runs
UID_NUM="$(id -u)"
if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -d "$XDG_RUNTIME_DIR" ]; then
    EXTRA_ARGS+=(--dir "/run/user/$UID_NUM" --setenv XDG_RUNTIME_DIR "/run/user/$UID_NUM")
    if [ -n "${WAYLAND_DISPLAY:-}" ] && [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; then
        EXTRA_ARGS+=(--bind "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" "/run/user/$UID_NUM/$WAYLAND_DISPLAY" --setenv WAYLAND_DISPLAY "$WAYLAND_DISPLAY")
    fi
    for sock in pulse/native pipewire-0; do
        if [ -S "$XDG_RUNTIME_DIR/$sock" ]; then
            EXTRA_ARGS+=(--bind "$XDG_RUNTIME_DIR/$sock" "/run/user/$UID_NUM/$sock")
        fi
    done
fi
if [ -n "${DISPLAY:-}" ] && [ -d /tmp/.X11-unix ]; then
    EXTRA_ARGS+=(--ro-bind /tmp/.X11-unix /tmp/.X11-unix --setenv DISPLAY "$DISPLAY")
fi
if [ -n "${XAUTHORITY:-}" ] && [ -f "$XAUTHORITY" ]; then
    EXTRA_ARGS+=(--ro-bind "$XAUTHORITY" /tmp/.Xauthority --setenv XAUTHORITY /tmp/.Xauthority)
fi
if [ -n "${SNX_JNI_TRACE:-}" ]; then
    EXTRA_ARGS+=(--setenv SNX_JNI_TRACE /data/shots/jni_trace.tsv)
fi

if [ -n "${SNX_JNI_FAKE_DEBUG:-}" ]; then
    EXTRA_ARGS+=(--setenv SNX_JNI_FAKE_DEBUG "$SNX_JNI_FAKE_DEBUG")
fi
if [ -n "${SNX_GLES_BACKEND:-}" ]; then
    EXTRA_ARGS+=(--setenv SNX_GLES_BACKEND "$SNX_GLES_BACKEND")
fi
if [ -n "${SNX_HOST_GLES_DEBUG:-}" ]; then
    EXTRA_ARGS+=(--setenv SNX_HOST_GLES_DEBUG "$SNX_HOST_GLES_DEBUG")
fi
if [ -n "${MALLOC_CONF:-}" ]; then
    EXTRA_ARGS+=(--setenv MALLOC_CONF "$MALLOC_CONF")
fi

# Start host-side WebKitGTK 6.0 helper for interactive windowed runs (skipped in --headless)
WV_PID=""
WV_DIR=""
IS_HEADLESS=0
for arg in "$@"; do
    if [ "$arg" = "--headless" ] || [ "$arg" = "-H" ]; then IS_HEADLESS=1; break; fi
done
cleanup() {
    [ -n "$WV_PID" ] && kill "$WV_PID" 2>/dev/null || true
    [ -n "$WV_DIR" ] && rm -rf "$WV_DIR" 2>/dev/null || true
}
trap cleanup EXIT
if [ "${SNX_DISABLE_WEBVIEW:-0}" != "1" ] && [ "$IS_HEADLESS" -eq 0 ] && { [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${DISPLAY:-}" ]; } && [ -f "$ROOT/scripts/webview_helper.py" ]; then
    WV_DIR="$(mktemp -d "${XDG_RUNTIME_DIR:-/tmp}/snx-wv-XXXXXX")"
    python3 "$ROOT/scripts/webview_helper.py" "$WV_DIR/webview.sock" &
    WV_PID=$!
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        [ -S "$WV_DIR/webview.sock" ] && break
        sleep 0.1
    done
    if [ -S "$WV_DIR/webview.sock" ]; then
        EXTRA_ARGS+=(--bind "$WV_DIR" /run/snx-webview --setenv SNX_WEBVIEW_SOCK /run/snx-webview/webview.sock)
    fi
fi

bwrap \
    --unshare-uts \
    --die-with-parent \
    --tmpfs / \
    "${LIB_BINDS[@]}" \
    --ro-bind /usr/share/vulkan /usr/share/vulkan \
    --ro-bind /usr/share/glvnd /usr/share/glvnd \
    --ro-bind /usr/share/drirc.d /usr/share/drirc.d \
    --ro-bind /etc/resolv.conf /etc/resolv.conf \
    --ro-bind /etc/hosts /etc/hosts \
    --ro-bind /etc/nsswitch.conf /etc/nsswitch.conf \
    --dev /dev \
    --dev-bind /dev/dri /dev/dri \
    --proc /proc \
    --tmpfs /tmp \
    --dir /system/bin \
    --dir /system/xbin \
    --dir /vendor/bin \
    --dir /product/bin \
    --dir /apex/com.android.runtime/bin \
    --dir /data/data \
    --dir /sdcard \
    --ro-bind "$BUILD_DIR" /opt/scarletnx \
    "${JAVA_BINDS[@]}" \
    --ro-bind "$APP_PATH" /opt/app.xapk \
    --bind "$ROOT/work/snx_data" /data/snx \
    --bind "$ROOT/work/snx_data/home" /data/home \
    --bind "$ROOT/work/sandbox_shots" /data/shots \
    --bind "$HOME/.cache/scarletnx" /data/cache/scarletnx \
    --bind "$HOME/.local/share/scarletnx" /data/share/scarletnx \
    --ro-bind "$HOME/.config/scarletnx" /data/config/scarletnx \
    --clearenv \
    --setenv PATH "/product/bin:/apex/com.android.runtime/bin:/system/bin:/system/xbin" \
    --setenv HOME "/data/home" \
    --setenv XDG_CACHE_HOME "/data/cache" \
    --setenv XDG_DATA_HOME "/data/share" \
    --setenv XDG_CONFIG_HOME "/data/config" \
    --setenv LD_LIBRARY_PATH "/opt/scarletnx/lib" \
    "${EXTRA_ARGS[@]}" \
    /opt/scarletnx/scarletnx-android "${JAVA_ARGS[@]}" "$@" /opt/app.xapk
