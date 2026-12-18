#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make and check the ID-5100 SUB image against Icom's boot block.

usage: id5100_sub_image.py make ELF BIN OBJCOPY
       id5100_sub_image.py check ELF BIN OBJDUMP

make writes the application area, 0x4000-0x17FFF, unused bytes 0xFF, from
the ELF's loadable bytes at their load addresses (through S-records: a
binary objcopy would stretch to an empty section's RAM address).

The boot block (0x0000-0x3FFF) starts an application only with the marker at
0x17FF0 and jumps through the table whose address is at 0x17FFC; its DTC
vector table points at RAM 0xFFEF68/0xFFEF74. So:
  - BIN is the app area, 0x4000-0x17FFF, exactly;
  - the vector table is at 0x4000, its reset entry inside the app area;
  - 0x17FF0 holds the nine marker bytes, 0x17FFC holds 0x00004000;
  - no section lies in the boot block, code stays below the marker;
  - RAM sections stay in 0xFFDF80-0xFFFF7F, the DTC information at 0xFFEF68
    and the data below it.
Prints the flash and RAM use.
"""
import os
import re
import subprocess
import sys
import tempfile

APP_START, APP_END, SIG = 0x4000, 0x18000, 0x17FF0
RAM_START, RAM_END, DTC = 0xFFDF80, 0xFFFF80, 0xFFEF68
MARKER = b"Icom Inc\x00"


def make(elf, binf, objcopy):
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "sub.srec")
        subprocess.run([objcopy, "-O", "srec", "--srec-forceS3", elf, out], check=True)
        srec = open(out).read()
    img = bytearray(b"\xff" * (APP_END - APP_START))
    for line in srec.splitlines():
        if not line.startswith("S3"):
            continue
        rec = bytes.fromhex(line[2:])
        addr, data = int.from_bytes(rec[1:5], "big"), rec[5:-1]
        if not (APP_START <= addr and addr + len(data) <= APP_END):
            sys.exit(f"bytes at {addr:#x} outside the app area")
        img[addr - APP_START:addr - APP_START + len(data)] = data
    open(binf, "wb").write(img)


def main():
    if sys.argv[1] == "make":
        make(*sys.argv[2:5])
        return
    elf, binf, objdump = sys.argv[2:5]
    img = open(binf, "rb").read()
    errors = []

    def check(ok, what):
        if not ok:
            errors.append(what)

    check(len(img) == APP_END - APP_START, f"image is {len(img)} bytes, not the app area's 81920")

    out = subprocess.run([objdump, "-h", elf], capture_output=True, text=True, check=True).stdout
    sections = {}
    for m in re.finditer(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+[0-9a-f]+\s+\S+\n\s+(.*)$",
                         out, re.M):
        name, size, vma, lma, flags = m.group(1), int(m.group(2), 16), int(m.group(3), 16), \
            int(m.group(4), 16), m.group(5)
        sections[name] = (size, vma, lma, flags)

    flash_end = APP_START
    for name, (size, vma, lma, flags) in sections.items():
        if size == 0:
            continue
        if "LOAD" in flags and "CONTENTS" in flags:
            check(APP_START <= lma and lma + size <= APP_END,
                  f"{name} at {lma:#x}+{size:#x} leaves the app area")
            if name != ".signature":
                flash_end = max(flash_end, lma + size)
        if vma >= RAM_START:
            check(vma + size <= RAM_END, f"{name} leaves the RAM")

    check(".vectors" in sections and sections[".vectors"][1] == APP_START, "vectors not at 0x4000")
    check(sections.get(".signature", (0, 0))[1] == SIG, "signature not at 0x17FF0")
    check(sections.get(".dtc", (0, 0))[1] == DTC, "DTC information not at 0xFFEF68")
    check(flash_end <= SIG, f"code reaches {flash_end:#x}, over the marker")

    ram_end = max((v + s for s, v, l, f in sections.values()
                   if v >= RAM_START and v < DTC), default=RAM_START)
    check(ram_end <= DTC, "data and bss run into the DTC information")

    if len(img) == APP_END - APP_START:
        reset = int.from_bytes(img[0:4], "big")
        check(APP_START < reset < SIG, f"reset vector {reset:#x} outside the app area")
        sig = img[SIG - APP_START:]
        check(sig[0:9] == MARKER, "marker missing at 0x17FF0")
        check(int.from_bytes(sig[12:16], "big") == APP_START, "0x17FFC does not hold 0x4000")

    syms = subprocess.run([objdump, "-t", elf], capture_output=True, text=True, check=True).stdout
    m = re.search(r"^([0-9a-f]+) .*\s__stack_top$", syms, re.M)
    check(m is not None and int(m.group(1), 16) == RAM_END, "stack top is not 0xFFFF80")

    bss = sum(s for s, v, l, f in sections.values() if RAM_START <= v < DTC)
    print(f"flash {flash_end - APP_START} of {SIG - APP_START} bytes, "
          f"RAM {bss} of {DTC - RAM_START} bytes + {RAM_END - (DTC + 0x18)} stack")
    for e in errors:
        print("FAIL:", e)
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
