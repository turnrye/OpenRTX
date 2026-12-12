#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5"]
# ///
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Back up, restore and initialise the ID-5100 main unit's EEPROM (M24M02, 256 KB)
over the [DATA] port (SCI5, 38400 8N1) of a main unit running OpenRTX.

  backup PORT OUT.bin      eedump the whole EEPROM, check its CRC-32, save it.
                           Do this before the first boot of a build that writes it.
  restore PORT IN.bin      eerestore a backup: eedump first, then send only the 64-byte
                           lines that differ (--full sends all of them). Icom's
                           calibration (0x3FB00-0x3FFFF) is never written.
  init PORT [--force]      eeinit: write an empty OpenRTX area (needs a backup this
                           session, or --force).
  status PORT              eest: storage state and record counts.
  show IMAGE.bin           decode the OpenRTX area of a backup.

PORT is a serial device (/dev/tty.usbserial-*) or socket://host:port. The framing is
in platform/targets/ID5100_main/README.md.
"""
import argparse
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import id5100_peer as peer  # noqa: E402

SIZE = 0x40000
PROT_START = 0x3FB00
LINE = 64


class Console:
    def __init__(self, url):
        import serial
        self.s = serial.serial_for_url(url, baudrate=peer.LINK_BAUD, timeout=0.05)
        self.buf = b""

    def send(self, line):
        self.s.write(line.encode() + b"\r")

    def _fill(self, end):
        d = self.s.read(4096)
        if d:
            self.buf += d
        elif time.monotonic() > end:
            raise TimeoutError("no answer from the main unit")

    def line(self, timeout=5.0):
        end = time.monotonic() + timeout
        while b"\n" not in self.buf:
            self._fill(end)
        l, self.buf = self.buf.split(b"\n", 1)
        return l.decode(errors="replace").strip()

    def expect(self, prefix, timeout=5.0):
        """Next line starting with prefix; other lines (banner, noise) are skipped."""
        end = time.monotonic() + timeout
        while True:
            l = self.line(max(0.1, end - time.monotonic()))
            if l.startswith(prefix):
                return l

    def raw(self, n, timeout):
        end = time.monotonic() + timeout
        while len(self.buf) < n:
            self._fill(end)
        d, self.buf = self.buf[:n], self.buf[n:]
        return d


def dump(con, addr=0, length=SIZE, progress=True):
    """eedump: returns the bytes, CRC checked."""
    con.buf = b""
    con.send("eedump" if (addr, length) == (0, SIZE) else f"eedump {addr:X} {length:X}")
    head = con.expect("EEDUMP ").split()
    if int(head[1], 16) != addr or int(head[2], 16) != length:
        raise IOError(f"unexpected dump header {head}")
    data = bytearray()
    while len(data) < length:
        data += con.raw(min(4096, length - len(data)), 30.0)
        if progress:
            print(f"\r{len(data)}/{length}", end="", file=sys.stderr, flush=True)
    if progress:
        print(file=sys.stderr)
    tail = con.expect("EEDUMP ", 30.0).split()
    if tail[1] != "CRC32" or int(tail[2], 16) != zlib.crc32(data):
        raise IOError(f"dump CRC mismatch: {' '.join(tail)} vs {zlib.crc32(data):08X}")
    return bytes(data)


def restore(con, image, current=None, progress=True):
    """eerestore every 64-byte line of image that differs from current (all if None)."""
    if len(image) != SIZE:
        raise ValueError(f"image must be {SIZE} bytes")
    lines = [a for a in range(0, SIZE, LINE) if current is None or image[a:a + LINE] != current[a:a + LINE]]
    con.buf = b""
    con.send("eerestore")
    con.expect("EERESTORE READY")
    skipped = 0
    for n, addr in enumerate(lines):
        chunk = image[addr:addr + LINE]
        crc = peer.crc_ccitt_false(chunk)
        for _ in range(3):
            con.send(f"W {addr:05X} {chunk.hex().upper()} {crc:04X}")
            r = con.line(5.0)
            if r.startswith(("OK", "SKIP")):
                skipped += r.startswith("SKIP")
                break
        else:
            con.send("END")
            raise IOError(f"restore failed at {addr:05X}: {r}")
        if progress and n % 64 == 0:
            print(f"\r{n}/{len(lines)} lines", end="", file=sys.stderr, flush=True)
    con.send("END")
    done = con.expect("EERESTORE DONE", 10.0)
    if progress:
        print(file=sys.stderr)
    return done, skipped


def slot(img, addr, tag):
    if img[addr:addr + 4] != tag:
        return None
    seq, n = struct.unpack("<IH", img[addr + 4:addr + 10])
    if n > 244 or struct.unpack("<H", img[addr + 10 + n:addr + 12 + n])[0] != peer.crc_ccitt_false(img[addr:addr + 10 + n]):
        return None
    return seq, img[addr + 10:addr + 10 + n]


def newest(img, a, b, tag):
    s = [x for x in (slot(img, a, tag), slot(img, b, tag)) if x]
    return max(s, key=lambda x: x[0])[1] if s else None


# Layout 3 (store.h): the head's area, channel, contact and bank slots, the radio's area
NVM_ADDR, CH_ADDR, CH_SLOT, CT_ADDR, CT_SLOT, BK_ADDR, BK_SLOT = 0x200, 0x400, 160, 0x28400, 40, 0x2AC00, 512
RADIO_ADDR, BK_MAX = 0x2FE00, 41


def show(img):
    hdr = newest(img, 0x000, 0x100, b"ORTX")
    if hdr is None:
        print("no OpenRTX area (blank or stock EEPROM)")
        return
    layout, ch, ct, b = struct.unpack("<4H", hdr)
    print(f"OpenRTX area, layout {layout}: {ch} channels, {ct} contacts, {b} banks")
    if layout != 3 and not (layout == 2 and b <= BK_MAX):
        print("not layout 3: the main reports it unsupported; back it up and run eeinit")
        return
    print("head area:", peer.describe_area(img[NVM_ADDR:NVM_ADDR + peer.AREA_SIZE]))
    print("radio area:", peer.describe_area(img[RADIO_ADDR:RADIO_ADDR + peer.AREA_SIZE]))
    for i in range(ch):
        a = CH_ADDR + i * CH_SLOT
        print(f"  ch {i:4} {peer.unpack_channel(img[a:a + peer.CHANNEL_LEN])}")
    for i in range(ct):
        a = CT_ADDR + i * CT_SLOT
        print(f"  ct {i:4} {peer.unpack_contact(img[a:a + peer.CONTACT_LEN])}")
    for i in range(b):
        a = BK_ADDR + i * BK_SLOT
        n = struct.unpack("<H", img[a + 32:a + 34])[0]
        print(f"  bank {i:2} {peer.unpack_bank(img[a:a + 34 + 2 * min(n, peer.BANK_MAX_CH)])}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("backup"); b.add_argument("port"); b.add_argument("out")
    r = sub.add_parser("restore"); r.add_argument("port"); r.add_argument("image")
    r.add_argument("--full", action="store_true", help="send every line, without reading the EEPROM first")
    i = sub.add_parser("init"); i.add_argument("port"); i.add_argument("--force", action="store_true")
    st = sub.add_parser("status"); st.add_argument("port")
    sh = sub.add_parser("show"); sh.add_argument("image")
    a = ap.parse_args()

    if a.cmd == "show":
        show(open(a.image, "rb").read())
        return
    con = Console(a.port)
    if a.cmd == "backup":
        data = dump(con)
        open(a.out, "wb").write(data)
        print(f"saved {a.out}: {len(data)} bytes, CRC-32 {zlib.crc32(data):08X}")
    elif a.cmd == "restore":
        current = None if a.full else dump(con)
        done, skipped = restore(con, open(a.image, "rb").read(), current)
        print(f"{done} (calibration lines skipped: {skipped})")
    elif a.cmd == "init":
        con.buf = b""
        con.send("eeinit force" if a.force else "eeinit")
        print(con.expect("EEINIT"))
    elif a.cmd == "status":
        con.buf = b""
        con.send("eest")
        print(con.expect("store "))


if __name__ == "__main__":
    main()
