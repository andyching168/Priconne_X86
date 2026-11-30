#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Cross-compile jni_fake (no_std + alloc) as a staticlib for Nintendo Switch (aarch64-nintendo-switch-freestanding)
# and stage libjni_fake.a + jni_fake.h into switch/jni_fake_nx/build/.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
MANIFEST="$ROOT/jni_fake/Cargo.toml"
OUT_DIR="$HERE/build"
TARGET="aarch64-nintendo-switch-freestanding"

if [ ! -f "$MANIFEST" ]; then
    echo "error: $MANIFEST not found" >&2
    exit 1
fi

export PATH="$HOME/.cargo/bin:$PATH"
if ! command -v cargo >/dev/null 2>&1; then
    echo "error: cargo not found on PATH (install rustup + rust-src)" >&2
    exit 1
fi

RUSTC_BOOTSTRAP=1 cargo rustc \
    --manifest-path "$MANIFEST" \
    --release \
    --no-default-features \
    --target "$TARGET" \
    -Z build-std=core,alloc \
    --lib \
    --crate-type=staticlib

mkdir -p "$OUT_DIR"
cp -f "$ROOT/jni_fake/target/$TARGET/release/libjni_fake.a" "$OUT_DIR/libjni_fake.a"
cp -f "$ROOT/jni_fake/include/jni_fake.h" "$OUT_DIR/jni_fake.h"
echo "==> $OUT_DIR/libjni_fake.a"
