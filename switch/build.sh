#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build a Switch homebrew target in the devkitA64 + nxvk container.
#   switch/build.sh [target-dir] [make args...]     (default target: nvk_smoke)
# Works with docker or podman; set SNX_SWITCH_ENGINE to force one.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TARGET="${1:-nvk_smoke}"
shift || true
IMAGE="priconne-x86-switch-dev:latest"
ENGINE="${SNX_SWITCH_ENGINE:-$(command -v docker || command -v podman)}"

if [ -f "$HERE/$TARGET/Makefile" ] && grep -q 'jni_fake_nx\.mk' "$HERE/$TARGET/Makefile"; then
    "$HERE/jni_fake_nx/build_rust.sh"
fi

"$ENGINE" build -t "$IMAGE" "$HERE/docker"
"$ENGINE" run --rm -u "$(id -u):$(id -g)" -v "$HERE:/src" -w "/src/$TARGET" "$IMAGE" make "$@"
echo "==> $HERE/$TARGET/$TARGET.nro"
