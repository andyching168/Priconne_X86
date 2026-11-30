#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Lay out the game's asset-bundle folder (files/a) the way the Switch build reads it.

FAT32 fits only ~16k long names in one folder, so bionic (switch/bionic/b_fs.c, shard_rewrite) keeps
files/a/<name> at files/a/<xx>/<name>, xx = FNV-1a-32(name) % 256 in two hex digits. Only names with an
extension move; subfolders such as the game's download temp folder a/t stay in a/.

    shard_assets.py DST_FILES                 move loose files in DST_FILES/a into their shards
    shard_assets.py DST_FILES --from SRC      also copy SRC/a/* (a flat folder, e.g. a PC install) into the shards,
                                              skipping files already there with the same size

When copying a whole install, copy manifest/, b/, m/, s/, v/ (with their t/ folders) and manifest.db as they
are. At startup the game checks that manifest, a, m, v, b, s and a/t, m/t, v/t, b/t, s/t all exist; if one is
missing it deletes every downloaded file (AssetManager.isNotBrokenLocalCacheDir / DeleteAllAssetFile).
"""
import argparse
import os
import shutil
import sys

SHARDS = 256


def shard_of(name: str) -> str:
    h = 2166136261
    for b in name.encode():
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return f"{h % SHARDS:02x}"


def is_shard_name(n: str) -> bool:
    return len(n) == 2 and all(c in "0123456789abcdef" for c in n)


def is_sharded(n: str) -> bool:
    """Whether a name in files/a lives in a shard (the same rule as shard_rewrite)."""
    return "." in n and not is_shard_name(n)


def compact(dst: str) -> None:
    """Rebuild files/a so its 257 entries sit at the start of the folder.

    FAT never shrinks a folder: the slots of the files just moved out stay behind as deleted entries, and the
    shards made before them end up past all of them. Horizon looks names up by scanning a folder from the start,
    so every open/stat under a/ read ~0.5 MB of empty slots first (30-75 ms per call on the Switch). Moving the
    entries into a fresh folder renames 257 entries; the files themselves are not touched.
    """
    a, new = os.path.join(dst, "a"), os.path.join(dst, "a.new")
    os.makedirs(new)
    for n in os.listdir(a):
        os.rename(os.path.join(a, n), os.path.join(new, n))
    os.rmdir(a)
    os.rename(new, a)
    print("compacted a/")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dst", help="the game's files folder on the SD card (…/switch/priconne/files)")
    ap.add_argument("--from", dest="src", help="a files folder with a flat a/ to copy from")
    args = ap.parse_args()

    a = os.path.join(args.dst, "a")
    os.makedirs(a, exist_ok=True)
    for i in range(SHARDS):
        os.makedirs(os.path.join(a, f"{i:02x}"), exist_ok=True)
    os.makedirs(os.path.join(a, "t"), exist_ok=True)  # the game wipes its downloads if a/t is missing

    moved = 0
    for n in os.listdir(a):
        p = os.path.join(a, n)
        if not is_sharded(n) or not os.path.isfile(p):
            continue
        os.replace(p, os.path.join(a, shard_of(n), n))
        moved += 1
    print(f"moved {moved} loose files into shards")
    if moved:
        compact(args.dst)

    if args.src:
        src_a = os.path.join(args.src, "a")
        names = sorted(os.listdir(src_a))
        copied = skipped = 0
        total = 0
        for i, n in enumerate(names):
            sp = os.path.join(src_a, n)
            if not os.path.isfile(sp):
                continue
            dp = os.path.join(a, shard_of(n), n) if is_sharded(n) else os.path.join(a, n)
            size = os.path.getsize(sp)
            if os.path.exists(dp) and os.path.getsize(dp) == size:
                skipped += 1
                continue
            tmp = dp + ".part"
            shutil.copyfile(sp, tmp)
            os.replace(tmp, dp)
            copied += 1
            total += size
            if copied % 2000 == 0:
                print(f"  {i + 1}/{len(names)} checked, {copied} copied ({total / 1e9:.2f} GB)", flush=True)
        print(f"copied {copied} files ({total / 1e9:.2f} GB), {skipped} already there")
    return 0


if __name__ == "__main__":
    sys.exit(main())
