#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the Priconne_X86 forwarder NSP: a HOME-menu title that starts sdmc:/switch/m4_unity/m4_unity.nro.
#
#   switch/forwarder/build.sh [--keys PATH] [--push]
#
#   --keys PATH   prod.keys to pack with. Without it the keys are read from the Switch's sdmc:/switch/prod.keys
#                 over sdtool (hbmenu's netloader must be open), used for this one pack, and deleted.
#   --push        upload the NSP to sdmc:/PriconneX86_forwarder.nsp afterwards (install it with DBI or similar).
#
# Third-party code is fetched into work/ (gitignored) at pinned commits, never committed here:
#   nx-hbloader (ISC)    built with hbloader.patch and hbl.json (application type 1, 39-bit address space)
#   hacBrewPack (GPL-2)  packs exefs/control/logo/romfs into an NSP
# make_control.py writes control/, logo/ and romfs/ from the APK's launcher icon.
# Environment: SWITCH_IP, BUILD_HOST / BUILD_DIR (as switch/sdtool.sh), APK_RES (default <repo>/work/apk_base/res).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SW="$(cd "$HERE/.." && pwd)"
WORK="$HERE/work"
SWITCH_IP="${SWITCH_IP:-172.16.0.68}"
BUILD_HOST="${BUILD_HOST-ac@100.79.130.70}"
BUILD_DIR="${BUILD_DIR:-priconne_switch}"
REPO="$(cd "$(git -C "$SW" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)" # the main checkout, also from a worktree
APK_RES="${APK_RES:-$REPO/work/apk_base/res}"
TITLE_ID=01006F6B4D340000
HBL_URL=https://github.com/switchbrew/nx-hbloader.git
HBL_COMMIT=82b95122c5ae8dc059bf23893ba7623c72c86773
HBP_URL=https://github.com/rlaphoenix/hacBrewPack.git
HBP_COMMIT=745b16ecfc9ce055743067d200572204cb2aac6c
IMAGE="priconne-x86-switch-dev:latest"

KEYS="" PUSH=0
while [ $# -gt 0 ]; do
    case "$1" in
        --keys) KEYS="$(realpath "$2")"; shift 2 ;;
        --push) PUSH=1; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done

fetch() { # dir url commit
    [ -d "$1/.git" ] || git clone -q "$2" "$1"
    git -C "$1" fetch -q origin "$3" 2>/dev/null || true
    git -C "$1" reset -q --hard "$3"
    git -C "$1" clean -qfdx
}

mkdir -p "$WORK"
echo "==> nx-hbloader $HBL_COMMIT"
fetch "$WORK/nx-hbloader" "$HBL_URL" "$HBL_COMMIT"
git -C "$WORK/nx-hbloader" apply "$HERE/hbloader.patch"
cp "$HERE/hbl.json" "$WORK/nx-hbloader/hbl.json"
if [ -n "$BUILD_HOST" ]; then
    rsync -a --delete --exclude .git "$WORK/nx-hbloader/" "$BUILD_HOST:$BUILD_DIR/forwarder_hbl/"
    ssh "$BUILD_HOST" "cd $BUILD_DIR/forwarder_hbl && docker run --rm -u \$(id -u):\$(id -g) -v \"\$PWD\":/src -w /src $IMAGE make -j\$(nproc) >/dev/null"
    scp -q "$BUILD_HOST:$BUILD_DIR/forwarder_hbl/hbl.nso" "$BUILD_HOST:$BUILD_DIR/forwarder_hbl/hbl.npdm" "$WORK/nx-hbloader/"
else
    ENGINE="${SNX_SWITCH_ENGINE:-$(command -v docker || command -v podman)}"
    "$ENGINE" run --rm -u "$(id -u):$(id -g)" -v "$WORK/nx-hbloader:/src" -w /src "$IMAGE" make >/dev/null
fi

echo "==> hacBrewPack $HBP_COMMIT"
fetch "$WORK/hacBrewPack" "$HBP_URL" "$HBP_COMMIT"
cp "$WORK/hacBrewPack/config.mk.template" "$WORK/hacBrewPack/config.mk"
make -s -C "$WORK/hacBrewPack" >/dev/null

echo "==> NSP contents"
NSP_DIR="$WORK/nsp"
rm -rf "$NSP_DIR"
mkdir -p "$NSP_DIR/exefs"
cp "$WORK/nx-hbloader/hbl.nso" "$NSP_DIR/exefs/main"
cp "$WORK/nx-hbloader/hbl.npdm" "$NSP_DIR/exefs/main.npdm"
python3 -I "$HERE/make_control.py" "$NSP_DIR" "$APK_RES" --titleid "$TITLE_ID"

echo "==> pack"
OUT="$WORK/PriconneX86_forwarder_$TITLE_ID.nsp"
python3 -I "$HERE/pack.py" --workdir "$NSP_DIR" --hacbrewpack "$WORK/hacBrewPack/hacbrewpack" --titleid "$TITLE_ID" \
    --out "$OUT" ${KEYS:+--keys "$KEYS"} --switch-ip "$SWITCH_IP" --nxlink "$SW/tools/nxlink" \
    --sdtool "$SW/sdtool/out/sdtool.nro" $([ "$PUSH" = 1 ] && [ -z "$KEYS" ] && echo --push)
if [ "$PUSH" = 1 ] && [ -n "$KEYS" ]; then
    SWITCH_IP="$SWITCH_IP" "$SW/sdtool.sh" push "$OUT" sdmc:/PriconneX86_forwarder.nsp
fi
echo "==> $OUT"
