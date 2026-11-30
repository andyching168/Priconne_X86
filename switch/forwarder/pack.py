#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack the forwarder NSP with hacBrewPack, keeping prod.keys off the disk as much as possible.

With --keys the given file is used as is. Without it the keys are read from the Switch's sdmc:/switch/prod.keys
in one sdtool run, written to a private temporary file only for hacBrewPack, and deleted right after; with --push
that same run then receives the NSP at sdmc:/PriconneX86_forwarder.nsp.
"""
import argparse
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile

NSP_ON_SD = "sdmc:/PriconneX86_forwarder.nsp"
RECV_PORT = 28281
KEY_LINE = re.compile(r"^[a-z0-9_]+ = [0-9a-fA-F]+$")
NXLINK_CHATTER = ("Sending ", "starting server", "server active", "exiting ...")


def pack(a, keys: str) -> None:
    for d in ("hacbrewpack_nsp", "hacbrewpack_nca", "hacbrewpack_temp", "hacbrewpack_backup"):
        shutil.rmtree(os.path.join(a.workdir, d), ignore_errors=True)
    r = subprocess.run([os.path.abspath(a.hacbrewpack), "-k", keys, "--exefsdir", "exefs", "--controldir", "control",
                        "--romfsdir", "romfs", "--logodir", "logo", "--titleid", a.titleid],
                       cwd=a.workdir, capture_output=True, text=True)
    nsp = os.path.join(a.workdir, "hacbrewpack_nsp", a.titleid.lower() + ".nsp")
    if r.returncode != 0 or not os.path.exists(nsp):
        # hacBrewPack prints key names, never key values
        sys.exit("hacbrewpack failed:\n" + r.stdout[-2000:] + r.stderr[-2000:])
    shutil.copyfile(nsp, a.out)
    print(f"packed {os.path.getsize(a.out)} bytes", flush=True)


def push_to(ip: str, path: str) -> None:
    with socket.create_connection((ip, RECV_PORT), timeout=30) as s, open(path, "rb") as f:
        s.sendall(f.read())
        s.shutdown(socket.SHUT_WR)
    print(f"pushed {os.path.getsize(path)} bytes to {NSP_ON_SD}", flush=True)


def via_switch(a) -> int:
    """One sdtool run: cat the keys, pack, and (with --push) receive the NSP."""
    args = ["cat", "sdmc:/switch/prod.keys"] + ([";", "recv", str(RECV_PORT), NSP_ON_SD] if a.push else [])
    subprocess.run([sys.executable, os.path.join(os.path.dirname(a.nxlink), "..", "switchctl.py"), "--wifi",
                    a.switch_ip, "netloader"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    proc = subprocess.Popen(["stdbuf", "-oL", "-eL", a.nxlink, "-a", a.switch_ip, "-r", "10", "-s", a.sdtool] + args,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    keylines, packed = [], False
    tmpdir = tempfile.mkdtemp(prefix="fwdkeys-")  # 0700
    keys = os.path.join(tmpdir, "prod.keys")
    try:
        for line in proc.stdout:
            s = line.strip()
            if KEY_LINE.match(s):
                keylines.append(s)
                continue
            if not packed and (s.startswith("READY ") or s == "sdtool: done"):
                if not keylines:
                    sys.exit("no keys read from sdmc:/switch/prod.keys")
                fd = os.open(keys, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                os.write(fd, ("\n".join(keylines) + "\n").encode())
                os.close(fd)
                keylines.clear()
                try:
                    pack(a, keys)
                finally:
                    os.remove(keys)
                packed = True
                if a.push:
                    push_to(a.switch_ip, a.out)
                continue
            if not s.startswith(NXLINK_CHATTER) and " sent (" not in s and s:
                print(line, end="", flush=True)
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)
    rc = proc.wait()
    return rc if packed else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--workdir", required=True, help="folder with exefs/ control/ logo/ romfs/")
    ap.add_argument("--hacbrewpack", required=True)
    ap.add_argument("--titleid", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--keys")
    ap.add_argument("--push", action="store_true", help="only without --keys (build.sh pushes in the other case)")
    ap.add_argument("--switch-ip")
    ap.add_argument("--nxlink")
    ap.add_argument("--sdtool")
    a = ap.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # run the finally blocks that delete the keys
    if a.keys:
        pack(a, a.keys)
        return 0
    return via_switch(a)


if __name__ == "__main__":
    sys.exit(main())
