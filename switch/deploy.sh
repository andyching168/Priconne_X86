#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Dev loop: build on the build host, pull the .nro, send it to the Switch with nxlink and stream its stdout.
#
#   switch/deploy.sh [target]            build remotely + run (default target: nvk_smoke)
#   switch/deploy.sh [target] --no-build run the last pulled .nro
#
# The Switch must be in hbmenu's netloader: hbmenu started in title-takeover mode (hold R while launching a
# game, or an hbmenu forwarder), then press Y. Each run's log is saved to switch/<target>/out/run-<time>.log.
#
# Environment:
#   SWITCH_IP     the console's address              (default 172.16.0.68)
#   BUILD_HOST    ssh host that has docker           (default ac@100.79.130.70; empty = build locally)
#   BUILD_DIR     project copy on the build host     (default priconne_switch)
#   NXLINK        nxlink binary                      (default switch/tools/nxlink, else nxlink on PATH)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TARGET="${1:-nvk_smoke}"
NO_BUILD=0
[ "${2:-}" = "--no-build" ] && NO_BUILD=1
SWITCH_IP="${SWITCH_IP:-172.16.0.68}"
BUILD_HOST="${BUILD_HOST-ac@100.79.130.70}"
BUILD_DIR="${BUILD_DIR:-priconne_switch}"
NXLINK="${NXLINK:-$HERE/tools/nxlink}"
[ -x "$NXLINK" ] || NXLINK="$(command -v nxlink || true)"
if [ -z "$NXLINK" ]; then
    echo "error: no nxlink (put it at switch/tools/nxlink or on PATH)" >&2
    exit 1
fi

OUT="$HERE/$TARGET/out"
NRO="$OUT/$TARGET.nro"
mkdir -p "$OUT"

if [ "$NO_BUILD" = 0 ]; then
    if [ -n "$BUILD_HOST" ]; then
        echo "==> sync + build on $BUILD_HOST"
        rsync -a --delete --exclude build --exclude out --exclude tools --exclude '*.nro' \
            "$HERE/" "$BUILD_HOST:$BUILD_DIR/switch/"
        ssh "$BUILD_HOST" "cd $BUILD_DIR && ./switch/build.sh $TARGET -j\$(nproc)" | tail -3
        scp -q "$BUILD_HOST:$BUILD_DIR/switch/$TARGET/$TARGET.nro" "$NRO"
    else
        "$HERE/build.sh" "$TARGET" -j"$(nproc)"
        cp "$HERE/$TARGET/$TARGET.nro" "$NRO"
    fi
fi
[ -f "$NRO" ] || { echo "error: $NRO not found" >&2; exit 1; }

LOG="$OUT/run-$(date +%Y%m%d-%H%M%S).log"
echo "==> nxlink $TARGET.nro -> $SWITCH_IP (log: $LOG)"
echo "    (hbmenu must be in netloader: press Y)"
# -s keeps a server open for the program's stdout (nxlinkStdio); it ends when the program exits
# stdbuf: nxlink's stdout is block-buffered into a pipe, which would hold the log until the program exits
stdbuf -oL -eL "$NXLINK" -a "$SWITCH_IP" -r 10 -s "$NRO" 2>&1 | tee "$LOG"
