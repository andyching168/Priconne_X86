#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Clone upstream ScarletNX at the pinned commit, apply Priconne_X86 patches, and build scarletnx-android.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SNX_COMMIT="f105a00ce86a613e1e112bde9ae2fcbd2590915b"
SNX_DIR="$ROOT/work/tools/ScarletNX"
OUT_DIR="$ROOT/work/build-android"

mkdir -p "$ROOT/work/tools" "$OUT_DIR"

if [ ! -d "$SNX_DIR/.git" ]; then
    echo "==> Cloning upstream ScarletNX..."
    git clone https://github.com/scarletnx/ScarletNX.git "$SNX_DIR"
fi

echo "==> Checking out pinned commit $SNX_COMMIT and applying patch..."
git -C "$SNX_DIR" fetch --all --tags || true
git -C "$SNX_DIR" checkout -f "$SNX_COMMIT"
git -C "$SNX_DIR" clean -fd
git -C "$SNX_DIR" apply "$ROOT/patches/scarletnx-priconne.patch"

LLVM_CFG="${SNX_LLVM_CONFIG:-$(command -v llvm-config-22 || command -v llvm-config-21 || command -v llvm-config-20 || command -v llvm-config || true)}"
if [ -z "$LLVM_CFG" ]; then
    echo "Error: llvm-config not found. Install LLVM 20+ development packages or set SNX_LLVM_CONFIG." >&2
    exit 1
fi

JAVA_DIR="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
if [ ! -x "$JAVA_DIR/bin/javac" ]; then
    echo "Error: JDK 21+ not found. Set JAVA_HOME." >&2
    exit 1
fi

if ! command -v cargo >/dev/null 2>&1; then
    echo "Error: cargo not found (needed to build jni_fake). Install a Rust toolchain." >&2
    exit 1
fi

FFMPEG_ASM="OFF"
if command -v nasm >/dev/null 2>&1; then
    FFMPEG_ASM="ON"
else
    echo "Warning: nasm not found; building FFmpeg without x86_64 SIMD ASM (video decoding will be slower)." >&2
fi

echo "==> Configuring CMake (LLVM=$LLVM_CFG, JAVA_HOME=$JAVA_DIR, FFMPEG_ASM=$FFMPEG_ASM)..."
cmake -S "$SNX_DIR" -B "$SNX_DIR/build-android" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DSNX_LLVM_CONFIG="$LLVM_CFG" \
    -DSNX_JAVA_HOME="$JAVA_DIR" \
    -DSNX_BUILD_ANDROID=ON \
    -DSNX_BUILD_NX=OFF \
    -DSNX_BUILD_3DS=OFF \
    -DSNX_BUILD_DS=OFF \
    -DSNX_BUILD_GBA=OFF \
    -DSNX_BUILD_VITA=OFF \
    -DSNX_BUILD_GUI=OFF \
    -DSNX_BUILD_TESTS=OFF \
    -DSNX_FFMPEG_ASM="$FFMPEG_ASM" \
    -DSNX_WITH_DAV1D=OFF

echo "==> Building scarletnx-android..."
cmake --build "$SNX_DIR/build-android" -j"$(nproc)"

echo "==> Building jni_fake (JVM-free runtime)..."
cargo build --release --locked --manifest-path "$ROOT/jni_fake/Cargo.toml" --target-dir "$ROOT/jni_fake/target"

echo "==> Staging artifacts into $OUT_DIR..."
cp -a "$SNX_DIR/build-android/scarletnx" "$OUT_DIR/"
ln -sf scarletnx "$OUT_DIR/scarletnx-android"
cp -a "$SNX_DIR/build-android/scarletnx-android-framework.jar" "$OUT_DIR/"
cp -a "$ROOT/jni_fake/target/release/libjni_fake.so" "$OUT_DIR/"
if [ -d "$SNX_DIR/build-android/android-fonts" ]; then
    rm -rf "$OUT_DIR/android-fonts"
    cp -a "$SNX_DIR/build-android/android-fonts" "$OUT_DIR/"
fi

echo "==> Done! Run with:"
echo "    ./scripts/run_sandboxed.sh <path-to-your.xapk> --jit-opt=0"
