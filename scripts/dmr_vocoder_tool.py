#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# DMR vocoder image tool.
#
# OpenRTX ships no DMR vocoder: the AMBE+2 codec is proprietary and cannot be
# redistributed. Radios with no codec of their own, such as the Retevis C62,
# can run one taken from a firmware file the user supplies. This tool carves
# the codec out of that file, moves it to the address it will run from on the
# target, and writes a vocoder image for the target's vocoder partition: a
# header the firmware checks at start-up, followed by the codec.
#
# This script contains NO codec bytes. A profile only records where a known
# firmware build keeps its codec and where the entry points are: facts about
# the interface, as the addresses in platform/drivers/baseband/dmr_codec.c
# are. The image it writes contains code of the donor's vendor: keep it for
# your own radio, never distribute it.
#
# The codec must run at another address than in the donor, so the tool
# relocates it: the 32-bit words and the MOVW/MOVT pairs holding an address
# inside the codec are moved with it. A word or pair pointing into the rest of
# the donor's flash means the codec is not self-contained, and the donor is
# refused. Branches are PC-relative and move with the code.
#
# Adding a donor: find the codec region and the entry points of its build
# (the method of dmr_codec.c), add a profile with its SHA-256, and check the
# relocation count it reports against a disassembly. A codec with another
# calling convention than ABI_TYT_V1 also needs its own driver in dmr_codec.c.

import argparse
import hashlib
import os
import struct
import sys
import zlib

# --- Image format, shared with platform/drivers/baseband/dmr_codec_image.h ---

IMAGE_MAGIC = b"ORTXAMBE"
IMAGE_VERSION = 1
ABI_TYT_V1 = 1  # The calling convention driven by dmr_codec.c
HEADER_FMT = "<8sHHIIII16sHH12I"
HEADER_LEN = struct.calcsize(HEADER_FMT) + 4  # Followed by the header CRC32

# Entry points of ABI_TYT_V1, in the order of the image header
ENTRY_NAMES = (
    "init_enc", "init_dec", "cfg_enc", "cfg_a", "cfg_b", "encode",
    "encode_ecc", "decode", "ecc_init", "fec_dec", "fec_stats",
    "dec_setstats",
)

# Codec start kept at the same offset in a 4 KiB page as in the donor, so the
# alignment of every literal pool and table is the same
PAGE_ALIGN = 0x1000

# --- Targets ---------------------------------------------------------------

TARGETS = {
    # Retevis C62: the dmr_vocoder partition of c62.dts, read through the
    # XIP window of the SPI flash at 0x18000000
    "c62": {
        "flash_offset": 0x360000,
        "xip_base": 0x18000000,
        "size": 0x50000,
    },
}

# --- Donor profiles --------------------------------------------------------

PROFILES = {
    # TYT MD9600 V26.45, "MD9600-CSV(2571V5)-V26.45.bin", the donor of
    # scripts/dmr_installer.py. The application segment, as radio_tool
    # unwraps it, loads at 0x0800C000.
    "d8a653307222e576ee416ab6d4704d14758fa71c1b0e826ffd840f26266cf11f": {
        "name": "MD9600-V26.45",
        "container": "tyt",
        "app_base": 0x0800C000,
        "flash": (0x08000000, 0x08100000),
        "start": 0x0807537C,
        "length": 0x48BB0,
        "magic": bytes.fromhex("2de9f04f"),
        "abi": ABI_TYT_V1,
        "entries": {
            "init_enc": 0x08075600, "init_dec": 0x08075A4C,
            "cfg_enc": 0x08075BC4, "cfg_a": 0x0807553C,
            "cfg_b": 0x08075A04, "encode": 0x080754AC,
            "encode_ecc": 0x08075864, "decode": 0x08075954,
            "ecc_init": 0x08075848, "fec_dec": 0x08075EE0,
            "fec_stats": 0x080763DC, "dec_setstats": 0x0807591C,
        },
    },
}


class ToolError(Exception):
    pass


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def movw_movt_imm(hw1, hw2):
    """Immediate of a Thumb-2 MOVW/MOVT (encodings T3/T1)."""
    imm4 = hw1 & 0x000F
    i = (hw1 >> 10) & 1
    imm3 = (hw2 >> 12) & 0x7
    imm8 = hw2 & 0xFF
    return (imm4 << 12) | (i << 11) | (imm3 << 8) | imm8


def movw_movt_patch(hw1, hw2, imm):
    hw1 = (hw1 & ~0x040F) | ((imm >> 12) & 0xF) | (((imm >> 11) & 1) << 10)
    hw2 = (hw2 & ~0x70FF) | (((imm >> 8) & 0x7) << 12) | (imm & 0xFF)
    return hw1, hw2


def is_movw(hw1, hw2):
    return (hw1 & 0xFBF0) == 0xF240 and (hw2 & 0x8000) == 0


def is_movt(hw1, hw2):
    return (hw1 & 0xFBF0) == 0xF2C0 and (hw2 & 0x8000) == 0


def relocate(code, start, new_start, flash, skip=()):
    """
    Move a codec from start to new_start. Returns the relocated code and the
    number of words and MOVW/MOVT pairs changed. Raises ToolError on a
    reference to donor flash outside the codec.
    """
    end = start + len(code)
    delta = new_start - start
    if delta % 4:
        raise ToolError("the codec must keep its word alignment")
    out = bytearray(code)
    words = 0
    pairs = 0

    def inside(v):
        return start <= (v & ~1) < end

    def external(v):
        return flash[0] <= v < flash[1] and not inside(v)

    # Absolute words, at word-aligned addresses as the literal pools are
    first = (-start) % 4
    for off in range(first, len(out) - 3, 4):
        if off in skip:
            continue
        v = struct.unpack_from("<I", out, off)[0]
        if inside(v):
            struct.pack_into("<I", out, off, (v + delta) & 0xFFFFFFFF)
            words += 1
        elif external(v):
            raise ToolError("word at codec offset 0x%X points into the "
                            "donor outside the codec (0x%08X)" % (off, v))

    # MOVW Rd, #lo followed within 4 instructions by MOVT Rd, #hi
    halfwords = len(out) // 2
    for h in range(halfwords - 1):
        off = 2 * h
        hw1, hw2 = struct.unpack_from("<HH", out, off)
        if not is_movw(hw1, hw2):
            continue
        rd = (hw2 >> 8) & 0xF
        for k in range(2, 10, 2):
            if h + k + 1 >= halfwords:
                break
            off2 = 2 * (h + k)
            t1, t2 = struct.unpack_from("<HH", out, off2)
            if not (is_movt(t1, t2) and ((t2 >> 8) & 0xF) == rd):
                continue
            v = (movw_movt_imm(t1, t2) << 16) | movw_movt_imm(hw1, hw2)
            if inside(v):
                nv = (v + delta) & 0xFFFFFFFF
                struct.pack_into("<HH", out, off,
                                 *movw_movt_patch(hw1, hw2, nv & 0xFFFF))
                struct.pack_into("<HH", out, off2,
                                 *movw_movt_patch(t1, t2, nv >> 16))
                pairs += 1
            elif external(v):
                raise ToolError("MOVW/MOVT at codec offset 0x%X loads an "
                                "address in the donor outside the codec "
                                "(0x%08X)" % (off, v))
            break

    return bytes(out), words, pairs


def build_header(profile, load_addr, codec_offset, codec):
    entries = []
    for name in ENTRY_NAMES:
        addr = profile["entries"][name]
        if not profile["start"] <= addr < profile["start"] + len(codec):
            raise ToolError("entry %s is outside the codec" % name)
        entries.append((addr - profile["start"]) | 1)  # Thumb
    fields = struct.pack(HEADER_FMT, IMAGE_MAGIC, IMAGE_VERSION,
                         profile["abi"], codec_offset, load_addr, len(codec),
                         zlib.crc32(codec), profile["name"].encode()[:16],
                         len(ENTRY_NAMES), 0, *entries)
    return fields + struct.pack("<I", zlib.crc32(fields))


def make_image(donor_app, profile, target):
    """Vocoder partition image from the donor's application segment."""
    offset = profile["start"] - profile["app_base"]
    code = donor_app[offset:offset + profile["length"]]
    if len(code) != profile["length"]:
        raise ToolError("the donor is too short to hold the codec")
    if not code.startswith(profile["magic"]):
        raise ToolError("no codec at the profile's address: wrong donor?")

    codec_offset = profile["start"] % PAGE_ALIGN
    if codec_offset < HEADER_LEN:
        codec_offset += PAGE_ALIGN
    base = target["xip_base"] + target["flash_offset"]
    load_addr = base + codec_offset
    if codec_offset + len(code) > target["size"]:
        raise ToolError("the codec does not fit the vocoder partition")

    reloc, words, pairs = relocate(code, profile["start"], load_addr,
                                   profile["flash"],
                                   profile.get("reloc_skip", ()))
    header = build_header(profile, load_addr, codec_offset, reloc)
    image = header + b"\xFF" * (codec_offset - len(header)) + reloc
    return image, words, pairs


def unwrap_tyt(path, radio_tool, app_base):
    """Application segment of a TYT firmware file, through radio_tool."""
    import glob
    import shutil
    import subprocess
    import tempfile

    tmp = tempfile.mkdtemp(prefix="dmr_vocoder_")
    try:
        prefix = os.path.join(tmp, "donor")
        subprocess.run([radio_tool, "--unwrap", "--in", path, "--out", prefix],
                       check=True, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        segs = glob.glob(prefix + "*0x%08x" % app_base)
        segs += glob.glob(prefix + "*0x%08X" % app_base)
        if not segs:
            raise ToolError("radio_tool found no segment at 0x%08X"
                            % app_base)
        with open(segs[0], "rb") as f:
            return f.read()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def load_donor(path, radio_tool, any_profile):
    with open(path, "rb") as f:
        data = f.read()
    digest = sha256(data)
    profile = PROFILES.get(digest)
    if profile is None:
        raise ToolError("no profile for this firmware (SHA-256 %s); see the "
                        "top of this script to add one" % digest)
    if profile["container"] == "tyt":
        if radio_tool is None:
            raise ToolError("this donor needs radio_tool, pass --radio-tool")
        return unwrap_tyt(path, radio_tool, profile["app_base"]), profile
    return data, profile


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Make a DMR vocoder image from a firmware file you own.")
    ap.add_argument("--donor", required=True,
                    help="vendor firmware file with a known profile")
    ap.add_argument("--target", required=True, choices=sorted(TARGETS))
    ap.add_argument("--output", required=True, help="vocoder image to write")
    ap.add_argument("--radio-tool", help="radio_tool, for TYT firmware files")
    ap.add_argument("--list", action="store_true", help=argparse.SUPPRESS)
    args = ap.parse_args(argv)

    target = TARGETS[args.target]
    try:
        app, profile = load_donor(args.donor, args.radio_tool, False)
        image, words, pairs = make_image(app, profile, target)
    except ToolError as e:
        print("Error: " + str(e))
        return -1

    with open(args.output, "wb") as f:
        f.write(image)
    print("%s codec, %d bytes, relocated: %d words, %d MOVW/MOVT pairs"
          % (profile["name"], profile["length"], words, pairs))
    print("wrote %s: write it at flash offset 0x%06X of the %s"
          % (args.output, target["flash_offset"], args.target))
    print("The image holds vendor code: keep it for your own radio.")
    return 0


if __name__ == "__main__":
    sys.exit(0 if main() == 0 else 1)
