#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Dev loop: build on the build host, pull the .nro, send it to the Switch with nxlink and stream its stdout.
#
#   switch/deploy.sh [target] [options]      (default target: nvk_smoke)
#     --no-build      run the last pulled .nro
#     --shot SECS     screenshot SECS after launch, to switch/<target>/out/shot-<time>.jpg
#     --exit-plus     press + after the screenshot (or at once), for programs that wait for it
#
# hbmenu must be open in title-takeover mode (hold R while launching a game, or an hbmenu forwarder). With
# usb-botbase (switch/switchctl.py, Wi-Fi or USB), the script opens the netloader itself (Y); otherwise press Y.
# Each run's log is saved to switch/<target>/out/run-<time>.log.
#
# Environment:
#   SWITCH_IP     the console's address              (default 172.16.0.68)
#   BUILD_HOST    ssh host that has docker           (default ac@100.79.130.70; empty = build locally)
#   BUILD_DIR     project copy on the build host     (default priconne_switch)
#   NXLINK        nxlink binary                      (default switch/tools/nxlink, else nxlink on PATH)
#   SWITCHCTL     botbase client                     (default switch/switchctl.py; empty = no automation)
#   BOTBASE       how botbase listens: wifi or usb   (default wifi, TCP 6000 on SWITCH_IP)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TARGET=nvk_smoke
if [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; then
    TARGET="$1"
    shift
fi
NO_BUILD=0
SHOT=""
EXIT_PLUS=0
while [ $# -gt 0 ]; do
    case "$1" in
    --no-build) NO_BUILD=1 ;;
    --shot) SHOT="$2"; shift ;;
    --exit-plus) EXIT_PLUS=1 ;;
    *) echo "error: unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
SWITCH_IP="${SWITCH_IP:-172.16.0.68}"
BUILD_HOST="${BUILD_HOST-ac@100.79.130.70}"
BUILD_DIR="${BUILD_DIR:-priconne_switch}"
NXLINK="${NXLINK:-$HERE/tools/nxlink}"
[ -x "$NXLINK" ] || NXLINK="$(command -v nxlink || true)"
if [ -z "$NXLINK" ]; then
    echo "error: no nxlink (put it at switch/tools/nxlink or on PATH)" >&2
    exit 1
fi
SWITCHCTL="${SWITCHCTL-$HERE/switchctl.py}"
BOTBASE="${BOTBASE:-wifi}"
ctl() {
    [ -n "$SWITCHCTL" ] || return 1
    if [ "$BOTBASE" = wifi ]; then python3 "$SWITCHCTL" --wifi "$SWITCH_IP" "$@"; else python3 "$SWITCHCTL" "$@"; fi
}

OUT="$HERE/$TARGET/out"
NRO="$OUT/$TARGET.nro"
mkdir -p "$OUT"

if [ "$NO_BUILD" = 0 ]; then
    if [ -n "$BUILD_HOST" ]; then
        echo "==> sync + build on $BUILD_HOST"
        rsync -a --delete --exclude build --exclude out --exclude /tools --exclude '*.nro' \
            "$HERE/" "$BUILD_HOST:$BUILD_DIR/switch/"
        if [ -d "$HERE/../jni_fake" ]; then
            rsync -a --delete --exclude target \
                "$HERE/../jni_fake/" "$BUILD_HOST:$BUILD_DIR/jni_fake/"
        fi
        ssh "$BUILD_HOST" "cd $BUILD_DIR && ./switch/build.sh $TARGET -j\$(nproc)" | tail -5
        scp -q "$BUILD_HOST:$BUILD_DIR/switch/$TARGET/$TARGET.nro" "$NRO"
    else
        "$HERE/build.sh" "$TARGET" -j"$(nproc)"
        cp "$HERE/$TARGET/$TARGET.nro" "$NRO"
    fi
fi
[ -f "$NRO" ] || { echo "error: $NRO not found" >&2; exit 1; }

if ctl netloader 2>/dev/null; then
    echo "==> netloader opened over botbase ($BOTBASE)"
    sleep 1
else
    echo "    (no usb-botbase: hbmenu must be in netloader, press Y)"
fi

STAMP="$(date +%Y%m%d-%H%M%S)"
LOG="$OUT/run-$STAMP.log"
echo "==> nxlink $TARGET.nro -> $SWITCH_IP (log: $LOG)"
# -s keeps a server open for the program's stdout (nxlinkStdio); it ends when the program exits
# stdbuf: nxlink's stdout is block-buffered into a pipe, which would hold the log until the program exits
stdbuf -oL -eL "$NXLINK" -a "$SWITCH_IP" -r 10 -s "$NRO" > >(tee "$LOG") 2>&1 &
NX=$!
if [ -n "$SHOT" ]; then
    sleep "$SHOT"
    ctl screenshot "$OUT/shot-$STAMP.jpg" || echo "    (screenshot failed)"
fi
if [ "$EXIT_PLUS" = 1 ]; then
    ctl click PLUS || echo "    (could not press +)"
fi
wait "$NX"
