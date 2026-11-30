#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make the forwarder NSP's control/, logo/ and romfs/ folders for hacBrewPack.

    make_control.py OUT_DIR APK_RES_DIR [--title T] [--publisher P] [--version V] [--titleid ID] [--nro PATH]

control/: control.nacp (the same fields nacptool writes, set the way nton's known-good forwarders set them) and a
256x256 JPEG icon for every language, made from the APK's adaptive icon (background + foreground, cropped to the
visible 72dp of the 108dp layer). logo/: a StartupMovie.gif; the NACP's logo handling needs a logo section to show.
romfs/: nextNroPath / nextArgv, the way nton's forwarders carry them (the patched hbloader also has the path built in).
"""
import argparse
import os
import struct
import sys

from PIL import Image, ImageDraw

LANGUAGES = [  # NACP title order
    "AmericanEnglish", "BritishEnglish", "Japanese", "French", "German", "LatinAmericanSpanish", "Spanish", "Italian",
    "Dutch", "CanadianFrench", "Portuguese", "Russian", "Korean", "TraditionalChinese", "SimplifiedChinese",
    "BrazilianPortuguese",
]


def make_nacp(title: str, publisher: str, version: str, tid: int) -> bytes:
    d = bytearray(0x4000)
    name, pub = title.encode(), publisher.encode()
    if len(name) >= 0x200 or len(pub) >= 0x100:
        sys.exit("title or publisher too long")
    for i in range(16):
        d[i * 0x300:i * 0x300 + len(name)] = name
        d[i * 0x300 + 0x200:i * 0x300 + 0x200 + len(pub)] = pub
    d[0x3025] = 0                                   # StartupUserAccount: None
    d[0x3026] = 0                                   # UserAccountSwitchLock: Disable
    struct.pack_into("<I", d, 0x302C, 0xFFFF)       # SupportedLanguage: all 16
    d[0x3034] = 0                                   # Screenshot: Allow
    d[0x3035] = 2                                   # VideoCapture: Enable
    d[0x3036] = 1                                   # DataLossConfirmation: Required
    d[0x3037] = 0                                   # PlayLogPolicy: All
    struct.pack_into("<Q", d, 0x3038, tid)          # PresenceGroupId
    # RatingAge, the values nacptool writes: CERO 12, ESRB 10+, USK 12, PEGI 12, PEGI Portugal 12, PEGI BBFC 12,
    # Russian 12, ACB 13, OFLC 13; the others "no rating"
    d[0x3040:0x3060] = bytes.fromhex("0cffff0aff0c0c0c0c0c0d0d") + b"\xff" * 0x14
    v = version.encode()
    d[0x3060:0x3060 + len(v)] = v                   # DisplayVersion
    struct.pack_into("<Q", d, 0x3070, tid + 0x1000) # AddOnContentBaseId
    struct.pack_into("<Q", d, 0x3078, tid)          # SaveDataOwnerId
    struct.pack_into("<QQ", d, 0x3080, 0x3E00000, 0x180000)  # UserAccountSaveDataSize / JournalSize, as nacptool
    for i in range(8):
        struct.pack_into("<Q", d, 0x30B0 + 8 * i, tid)  # LocalCommunicationId
    d[0x30F0] = 2                                   # LogoType: Nintendo
    d[0x30F1] = 0                                   # LogoHandling: Auto
    return bytes(d)


def make_icon(res: str, out_jpg: str) -> None:
    mip = os.path.join(res, "mipmap-xxxhdpi-v4")
    bg = Image.open(os.path.join(mip, "ic_launcher_background.png")).convert("RGBA")
    fg = Image.open(os.path.join(mip, "ic_launcher_foreground.png")).convert("RGBA")
    im = Image.alpha_composite(bg, fg)
    c = im.width // 6
    im = im.crop((c, c, im.width - c, im.width - c)).convert("RGB").resize((256, 256), Image.LANCZOS)
    im.save(out_jpg, "JPEG", quality=95, progressive=False, subsampling=0)


def make_logo(out_gif: str, title: str) -> None:
    im = Image.new("RGB", (256, 80), (0, 0, 0))
    ImageDraw.Draw(im).text((8, 32), title.encode("ascii", "ignore").decode() or "Priconne_X86", fill=(255, 255, 255))
    im.save(out_gif, "GIF")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("apk_res", help="the APK's res/ folder (mipmap-xxxhdpi-v4/ic_launcher_{background,foreground}.png)")
    ap.add_argument("--title", default="超異域公主連結！Re:Dive")
    ap.add_argument("--publisher", default="Priconne_X86")
    ap.add_argument("--version", default="6.0.1")
    ap.add_argument("--titleid", default="01006F6B4D340000")
    ap.add_argument("--nro", default="sdmc:/switch/m4_unity/m4_unity.nro")
    a = ap.parse_args()
    tid = int(a.titleid, 16)
    control, logo, romfs = (os.path.join(a.out, n) for n in ("control", "logo", "romfs"))
    for p in (control, logo, romfs):
        os.makedirs(p, exist_ok=True)
    with open(os.path.join(control, "control.nacp"), "wb") as f:
        f.write(make_nacp(a.title, a.publisher, a.version, tid))
    icon = os.path.join(a.out, "icon.jpg")
    make_icon(a.apk_res, icon)
    for lang in LANGUAGES:
        with open(icon, "rb") as src, open(os.path.join(control, f"icon_{lang}.dat"), "wb") as dst:
            dst.write(src.read())
    make_logo(os.path.join(logo, "StartupMovie.gif"), a.title)
    for n in ("nextNroPath", "nextArgv"):
        with open(os.path.join(romfs, n), "w") as f:
            f.write(a.nro)
    print(f"control/logo/romfs in {a.out} for {a.titleid} ({a.title})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
