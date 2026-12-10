#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The DMR vocoder image tool (scripts/dmr_vocoder_tool.py) against a made-up
# donor: a stub "codec" written here, with a literal word and a MOVW/MOVT
# pair addressing its own tables. It is not a vocoder and holds no vendor
# bytes; it only exercises the carving, the relocation and the image header.

import contextlib
import importlib.util
import io
import os
import struct
import sys
import tempfile
import unittest
import zlib

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     "..", ".."))
SCRIPT = os.path.join(ROOT, "scripts", "dmr_vocoder_tool.py")

spec = importlib.util.spec_from_file_location("dmr_vocoder_tool", SCRIPT)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

APP_BASE = 0x08000000
START = 0x0800137C          # Same page offset as a real codec start
LENGTH = 0x400
MAGIC = bytes.fromhex("2de9f04f")
TABLE_OFF = 0x200           # A table inside the stub codec
LIT_OFF = 0x100 - (START % 4)  # Word-aligned literal pool slot
MOVW_OFF = 0x80


def movw(rd, imm):
    hw1 = 0xF240
    hw2 = rd << 8
    return struct.pack("<HH", *tool.movw_movt_patch(hw1, hw2, imm))


def movt(rd, imm):
    hw1 = 0xF2C0
    hw2 = rd << 8
    return struct.pack("<HH", *tool.movw_movt_patch(hw1, hw2, imm))


def stub_app(external=None):
    """A donor application segment holding the stub codec at START."""
    app = bytearray(b"\x00" * (START - APP_BASE + LENGTH + 0x100))
    code = bytearray(b"\x00" * LENGTH)
    code[0:4] = MAGIC
    table = START + TABLE_OFF
    code[MOVW_OFF:MOVW_OFF + 4] = movw(3, table & 0xFFFF)
    code[MOVW_OFF + 4:MOVW_OFF + 8] = movt(3, table >> 16)
    struct.pack_into("<I", code, LIT_OFF, table | 1)
    struct.pack_into("<I", code, LIT_OFF + 4, 0x20001000)  # RAM: left alone
    if external is not None:
        struct.pack_into("<I", code, LIT_OFF + 8, external)
    off = START - APP_BASE
    app[off:off + LENGTH] = code
    return bytes(app)


def stub_profile():
    entries = {name: START + 0x10 + 4 * i
               for i, name in enumerate(tool.ENTRY_NAMES)}
    return {
        "name": "STUB",
        "container": "raw",
        "app_base": APP_BASE,
        "flash": (0x08000000, 0x08100000),
        "start": START,
        "length": LENGTH,
        "magic": MAGIC,
        "abi": tool.ABI_TYT_V1,
        "entries": entries,
    }


class Relocation(unittest.TestCase):
    def test_movw_movt_roundtrip(self):
        for imm in (0, 0x1234, 0xFFFF, 0x8001, 0x0800):
            hw1, hw2 = tool.movw_movt_patch(0xF240, 0x0300, imm)
            self.assertEqual(tool.movw_movt_imm(hw1, hw2), imm)

    def test_moves_own_addresses_only(self):
        target = tool.TARGETS["c62"]
        image, words, pairs = tool.make_image(stub_app(), stub_profile(),
                                              target)
        self.assertEqual((words, pairs), (1, 1))

        hdr = struct.unpack_from(tool.HEADER_FMT, image)
        codec_offset, load = hdr[3], hdr[4]
        self.assertEqual(load % tool.PAGE_ALIGN, START % tool.PAGE_ALIGN)
        code = image[codec_offset:]
        table = load + TABLE_OFF
        self.assertEqual(struct.unpack_from("<I", code, LIT_OFF)[0],
                         table | 1)
        self.assertEqual(struct.unpack_from("<I", code, LIT_OFF + 4)[0],
                         0x20001000)
        lo = struct.unpack_from("<HH", code, MOVW_OFF)
        hi = struct.unpack_from("<HH", code, MOVW_OFF + 4)
        self.assertEqual((tool.movw_movt_imm(*hi) << 16)
                         | tool.movw_movt_imm(*lo), table)

    def test_refuses_reference_outside_codec(self):
        app = stub_app(external=0x08000400)
        with self.assertRaises(tool.ToolError):
            tool.make_image(app, stub_profile(), tool.TARGETS["c62"])

    def test_refuses_wrong_donor(self):
        app = bytearray(stub_app())
        app[START - APP_BASE] ^= 0xFF
        with self.assertRaises(tool.ToolError):
            tool.make_image(bytes(app), stub_profile(), tool.TARGETS["c62"])


class Header(unittest.TestCase):
    def test_fields(self):
        target = tool.TARGETS["c62"]
        image, _, _ = tool.make_image(stub_app(), stub_profile(), target)
        self.assertEqual(tool.HEADER_LEN, 100)
        fields = image[:tool.HEADER_LEN - 4]
        crc = struct.unpack_from("<I", image, tool.HEADER_LEN - 4)[0]
        self.assertEqual(crc, zlib.crc32(fields))

        hdr = struct.unpack_from(tool.HEADER_FMT, image)
        magic, version, abi, codec_offset, load, length, codec_crc = hdr[:7]
        self.assertEqual(magic, tool.IMAGE_MAGIC)
        self.assertEqual((version, abi), (1, tool.ABI_TYT_V1))
        self.assertEqual(load, target["xip_base"] + target["flash_offset"]
                         + codec_offset)
        self.assertEqual(length, LENGTH)
        self.assertEqual(codec_crc, zlib.crc32(image[codec_offset:]))
        self.assertEqual(hdr[8], len(tool.ENTRY_NAMES))
        entries = hdr[10:]
        self.assertEqual(entries[0], 0x10 | 1)
        self.assertTrue(all(e & 1 for e in entries))

    def test_committed_asset(self):
        # The Catch2 test reads this image: it must be the tool's output
        image, _, _ = tool.make_image(stub_app(), stub_profile(),
                                      tool.TARGETS["c62"])
        asset = os.path.join(ROOT, "tests", "unit", "assets",
                             "dmr_vocoder_stub.img")
        with open(asset, "rb") as f:
            self.assertEqual(f.read(), image)

    def test_unknown_donor(self):
        with tempfile.TemporaryDirectory() as d:
            donor = os.path.join(d, "donor.bin")
            with open(donor, "wb") as f:
                f.write(stub_app())
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                ret = tool.main(["--donor", donor, "--target", "c62",
                                 "--output", os.path.join(d, "img.bin")])
            self.assertNotEqual(ret, 0)
            self.assertIn("no profile", out.getvalue())

    def test_known_donor_end_to_end(self):
        with tempfile.TemporaryDirectory() as d:
            donor = os.path.join(d, "donor.bin")
            app = stub_app()
            with open(donor, "wb") as f:
                f.write(app)
            digest = tool.sha256(app)
            tool.PROFILES[digest] = stub_profile()
            try:
                out = io.StringIO()
                img = os.path.join(d, "img.bin")
                with contextlib.redirect_stdout(out):
                    ret = tool.main(["--donor", donor, "--target", "c62",
                                     "--output", img])
                self.assertEqual(ret, 0)
                self.assertIn("0x360000", out.getvalue())
                with open(img, "rb") as f:
                    self.assertTrue(f.read().startswith(tool.IMAGE_MAGIC))
            finally:
                del tool.PROFILES[digest]


if __name__ == "__main__":
    unittest.main()
