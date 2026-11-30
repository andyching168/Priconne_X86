#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copy the ScarletNX sources that the Switch GLES targets compile into switch/third_party/scarletnx (gitignored),
# so that the switch/ tree that deploy.sh syncs to the build host is self-contained.
#   switch/scarletnx_sync.sh            (SCARLETNX: the patched checkout, default <main checkout>/work/tools/ScarletNX)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
MAIN="$(cd "$(git -C "$HERE" rev-parse --git-common-dir)/.." && pwd)"
SCARLETNX="${SCARLETNX:-$MAIN/work/tools/ScarletNX}"
[ -d "$SCARLETNX/src/android/bridge" ] || { echo "error: no ScarletNX at $SCARLETNX" >&2; exit 1; }
DEST="$HERE/third_party/scarletnx"
mkdir -p "$DEST"
rsync -a --delete "$SCARLETNX/src/" "$DEST/src/"
# glslc's keyword-hash generator, which the build runs on the build machine
mkdir -p "$DEST/tools"
rsync -a --delete "$SCARLETNX/tools/glslc_kwgen/" "$DEST/tools/glslc_kwgen/"
cp "$SCARLETNX/LICENSE" "$DEST/LICENSE"
git -C "$SCARLETNX" rev-parse HEAD > "$DEST/REVISION"
echo "==> $DEST ($(cat "$DEST/REVISION"), $(du -sh "$DEST" | cut -f1))"
