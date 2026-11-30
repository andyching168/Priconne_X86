#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Drive a Switch running usb-botbase (Koi-3088, sysmodule 430000000000000B) from the PC.

    switch/switchctl.py click Y                 press and release a button (A B X Y L R ZL ZR PLUS MINUS HOME
                                                CAPTURE DUP DDOWN DLEFT DRIGHT LSTICK RSTICK)
    switch/switchctl.py press R / release R     hold / let go
    switch/switchctl.py touch 640 360           tap the touch screen (1280x720 coordinates)
    switch/switchctl.py screenshot out.jpg      capture the screen (pixelPeek)
    switch/switchctl.py netloader               hbmenu's netloader (Y), for nxlink
    switch/switchctl.py title                   the running program's title ID
    switch/switchctl.py raw <command...>        any botbase command; --reply reads a reply

Transport: USB by default (VID 057e PID 3000, botbase's config.cfg says "usb"); --wifi HOST for botbase in
"wifi" mode (TCP 6000). On Linux, USB needs switch/udev/70-switch-homebrew.rules installed for a normal user.
"""
import argparse
import socket
import struct
import sys
import time

VID, PID = 0x057E, 0x3000


class UsbLink:
    """botbase's USB framing: command = u32 length (incl. \\r\\n) + text; reply = u32 length + bytes."""

    def __init__(self, timeout_ms=5000):
        import usb.core
        import usb.util

        self.usb = usb
        dev = usb.core.find(idVendor=VID, idProduct=PID)
        if dev is None:
            raise SystemExit("no Switch on USB (057e:3000): is usb-botbase installed with config.cfg = usb, "
                             "and the console booted into Atmosphere with the cable in?")
        try:
            if dev.is_kernel_driver_active(0):
                dev.detach_kernel_driver(0)
        except (NotImplementedError, usb.core.USBError):
            pass
        try:
            dev.set_configuration()
        except usb.core.USBError as e:
            if e.errno == 13:
                raise SystemExit("permission denied on the USB device: install switch/udev/70-switch-homebrew.rules")
            raise
        intf = dev.get_active_configuration()[(0, 0)]
        is_out = lambda e: usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT
        self.ep_out = usb.util.find_descriptor(intf, custom_match=is_out)
        self.ep_in = usb.util.find_descriptor(intf, custom_match=lambda e: not is_out(e))
        self.timeout = timeout_ms

    def send(self, command):
        data = (command + "\r\n").encode()
        self.ep_out.write(struct.pack("<I", len(data)), self.timeout)
        self.ep_out.write(data, self.timeout)

    def _read_exact(self, n):
        out = bytearray()
        while len(out) < n:
            out += self.ep_in.read(max(n - len(out), 512), self.timeout)
        return bytes(out[:n])

    def reply(self):
        (size,) = struct.unpack("<I", self._read_exact(4))
        return self._read_exact(size) if size else b""


class WifiLink:
    """botbase's socket protocol: text commands, replies as one hex line."""

    def __init__(self, host, port=6000, timeout=10):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.f = self.s.makefile("rb")

    def send(self, command):
        self.s.sendall((command + "\r\n").encode())

    def reply(self):
        line = self.f.readline().strip()
        return bytes.fromhex(line.decode()) if line else b""


def link(args):
    return WifiLink(args.wifi) if args.wifi else UsbLink()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--wifi", metavar="HOST", help="talk to botbase over TCP 6000 instead of USB")
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("click", "press", "release"):
        sub.add_parser(name).add_argument("button")
    t = sub.add_parser("touch")
    t.add_argument("x", type=int)
    t.add_argument("y", type=int)
    sub.add_parser("screenshot").add_argument("path")
    sub.add_parser("netloader")
    sub.add_parser("title")
    r = sub.add_parser("raw")
    r.add_argument("--reply", action="store_true")
    r.add_argument("words", nargs="+")
    args = p.parse_args()

    l = link(args)
    if args.cmd in ("click", "press", "release"):
        l.send(f"{args.cmd} {args.button.upper()}")
    elif args.cmd == "touch":
        l.send(f"touch {args.x} {args.y}")
    elif args.cmd == "netloader":
        l.send("click Y")
    elif args.cmd == "screenshot":
        l.send("pixelPeek")
        jpg = l.reply()
        if not jpg.startswith(b"\xff\xd8"):
            raise SystemExit(f"pixelPeek gave {len(jpg)} bytes that are not a JPEG")
        with open(args.path, "wb") as f:
            f.write(jpg)
        print(f"{args.path}: {len(jpg)} bytes")
    elif args.cmd == "title":
        l.send("getTitleID")
        tid = l.reply()
        print(f"{struct.unpack('<Q', tid[:8])[0]:016X}" if len(tid) >= 8 else tid.hex())
    elif args.cmd == "raw":
        l.send(" ".join(args.words))
        if args.reply:
            sys.stdout.buffer.write(l.reply())
    time.sleep(0.05)  # let a click's release go out before the process (and its USB handle) ends


if __name__ == "__main__":
    main()
