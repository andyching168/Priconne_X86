#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Remote SD card access over nxlink (switch/sdtool/source/main.c), e.g.
#   switch/sdtool.sh ls sdmc:/atmosphere/crash_reports
#   switch/sdtool.sh cat sdmc:/atmosphere/contents/430000000000000B/config.cfg
#   switch/sdtool.sh write sdmc:/path 'line 1\nline 2' ';' cat sdmc:/path
#   switch/sdtool.sh reboot
# Builds sdtool.nro on first use (or with SDTOOL_REBUILD=1); same environment as deploy.sh.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SWITCH_IP="${SWITCH_IP:-172.16.0.68}"
BUILD_HOST="${BUILD_HOST-ac@100.79.130.70}"
BUILD_DIR="${BUILD_DIR:-priconne_switch}"
NXLINK="${NXLINK:-$HERE/tools/nxlink}"
NRO="$HERE/sdtool/out/sdtool.nro"

if [ ! -f "$NRO" ] || [ "${SDTOOL_REBUILD:-0}" = 1 ]; then
    mkdir -p "$(dirname "$NRO")"
    if [ -n "$BUILD_HOST" ]; then
        rsync -a --delete --exclude build --exclude out --exclude /tools --exclude '*.nro' \
            "$HERE/" "$BUILD_HOST:$BUILD_DIR/switch/"
        ssh "$BUILD_HOST" "cd $BUILD_DIR && ./switch/build.sh sdtool -j\$(nproc)" >/dev/null 2>&1
        scp -q "$BUILD_HOST:$BUILD_DIR/switch/sdtool/sdtool.nro" "$NRO"
    else
        "$HERE/build.sh" sdtool >/dev/null 2>&1
        cp "$HERE/sdtool/sdtool.nro" "$NRO"
    fi
fi

if [ "${BOTBASE:-wifi}" = wifi ]; then BB=(--wifi "$SWITCH_IP"); else BB=(); fi

if [ "${1:-}" = "push" ]; then
    LOCAL_FILE="${2:?usage: sdtool.sh push <local_file> <sdmc_path>}"
    REMOTE_PATH="${3:?usage: sdtool.sh push <local_file> <sdmc_path>}"
    PORT="${SDTOOL_PORT:-28281}"
    python3 "$HERE/switchctl.py" "${BB[@]}" netloader 2>/dev/null && sleep 1 || true
    python3 - "$SWITCH_IP" "$PORT" "$LOCAL_FILE" "$NXLINK" "$NRO" "$REMOTE_PATH" <<'PY'
import os, socket, subprocess, sys, time
ip, port, local_file, nxlink, nro, remote_path = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6]
size = os.path.getsize(local_file)
proc = subprocess.Popen(
    ["stdbuf", "-oL", "-eL", nxlink, "-a", ip, "-r", "10", "-s", nro, "recv", str(port), remote_path],
    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1
)
ready = False
for line in proc.stdout:
    if line.startswith("READY "):
        ready = True
        break
    if not any(line.startswith(p) for p in ("Sending ", "starting server", "server active", "exiting ...")) and " sent (" not in line:
        print(line, end="")
if not ready:
    proc.wait()
    sys.exit(1)
t0 = time.monotonic()
with socket.create_connection((ip, port), timeout=30) as s, open(local_file, "rb") as f:
    sent = 0
    while True:
        chunk = f.read(256 * 1024)
        if not chunk:
            break
        s.sendall(chunk)
        sent += len(chunk)
    s.shutdown(socket.SHUT_WR)
dt = time.monotonic() - t0
print(f"pushed {sent} / {size} bytes in {dt:.1f}s ({sent / (1024*1024) / max(dt, 0.01):.2f} MiB/s)")
for line in proc.stdout:
    if not any(line.startswith(p) for p in ("Sending ", "starting server", "server active", "exiting ...")) and " sent (" not in line:
        print(line, end="")
sys.exit(proc.wait())
PY
    exit $?
fi

python3 "$HERE/switchctl.py" "${BB[@]}" netloader 2>/dev/null && sleep 1 || true
# nxlink's own chatter goes to stderr-ish noise; keep only what sdtool prints
stdbuf -oL "$NXLINK" -a "$SWITCH_IP" -r 10 -s "$NRO" "$@" 2>&1 |
    grep -v -E '^(Sending |[0-9]+ sent \(|starting server|server active|exiting \.\.\.)'
