#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the ID-5100 main-unit flash images from the objcopy'd app.

The app owns 0xFFF00000-0xFFFFBFFF; 0xFFFFC000-0xFFFFFFFF is Icom's boot
block and must stay byte-identical. Writes OUT_APP (exactly the 1008 KB app
area) and, given the stock MAIN image, OUT_FULL (1 MB, the stock boot block
spliced in, for the update tool or an emulator). Checks the boot-block
contract and that no allocated ELF section reaches 0xFFFFC000.

usage: id5100_image.py READELF APP_ELF APP_BIN OUT_APP [STOCK_MAIN OUT_FULL]
"""
import struct
import subprocess
import sys

BASE = 0xFFF00000
BOOT = 0xFFFFC000 - BASE          # 0xFC000
SIZE = 0x100000


def check_elf(readelf, elf):
    out = subprocess.run([readelf, "-SW", elf], capture_output=True,
                         text=True, check=True).stdout
    for line in out.splitlines():
        f = line.replace("[ ", "[").split()
        if len(f) > 7 and f[0].startswith("[") and "A" in f[7]:
            addr, size = int(f[3], 16), int(f[5], 16)
            if addr >= BASE and size and addr + size > BASE + BOOT:
                sys.exit(f"{f[1]} at {addr:#x}+{size:#x} enters the boot block")


def check_contract(img):
    fixed, irq = struct.unpack(">II", img[0xFBFE8:0xFBFF0])
    sig = bytes(img[0xFBFF0:0xFBFF9])
    assert sig == b"Icom Inc\0", sig
    assert BASE <= fixed < BASE + BOOT and BASE <= irq < BASE + BOOT
    reset = struct.unpack(">I", img[fixed - BASE + 124:fixed - BASE + 128])[0]
    assert BASE <= reset < BASE + BOOT, hex(reset)
    # The loader refuses an image whose 0x480 version is older than the
    # installed 0x489 one. Stock e7's pair, proven both ways in QEMU, lets
    # OpenRTX go on over stock and stock e7 back on over OpenRTX.
    assert bytes(img[0x480:0x489]) == b"1.21-E00\0", bytes(img[0x480:0x489])
    assert bytes(img[0x489:0x492]) == b"1.20-000\0", bytes(img[0x489:0x492])
    return fixed, irq, reset


def main(readelf, elf, app_bin, out_app, stock=None, out_full=None):
    check_elf(readelf, elf)
    app = open(app_bin, "rb").read()
    if len(app) > BOOT:
        sys.exit(f"app is {len(app):#x} bytes, overlaps the boot block")
    area = bytes(app) + b"\xff" * (BOOT - len(app))
    fixed, irq, reset = check_contract(area)
    open(out_app, "wb").write(area)
    used = len(area[:0xFBFE8].rstrip(b"\xff"))
    print(f"{out_app}: {used} bytes of code and data, reset {reset:#010x}")

    if stock:
        boot = open(stock, "rb").read()
        if len(boot) != SIZE:
            sys.exit("the stock MAIN image must be 1 MB")
        open(out_full, "wb").write(area + boot[BOOT:])
        print(f"{out_full}: 1 MB with the stock boot block")


if __name__ == "__main__":
    main(*sys.argv[1:])
