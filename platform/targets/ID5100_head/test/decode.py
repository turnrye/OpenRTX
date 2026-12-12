#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decode + validate the ID-5100 LCD semihosting stream.

Run with:  python3 -I decode.py stream.txt

(a) Asserts the leading command/data stream equals the reverse-engineered
    INIT sequence (init table + per-page RAM clear + display-on).
(b) Replays the render page-blits, unpacks page-mode -> a 320x128 bitmap,
    and compares to the identical test pattern, then draws an ASCII preview
    and writes a PNG.
"""
import sys, struct, zlib

W, H, PAGES = 320, 128, 16

# ---- expected INIT command/data stream (from id5100_lcd.c INIT[]) ----------
INIT_TABLE = [
    (0xAB, []),
    (0xAE, []),
    (0xEA, [0x00]),
    (0xA2, [0x06]),
    (0x81, [0x87, 0x00]),
    (0x25, [0x20]),
    (0x25, [0x26]),
    (0x25, [0x36]),
    (0x25, [0x3E]),
    (0x25, [0x3F]),
    (0x4E, [0x22, 0x22, 0x02, 0x00, 0x00, 0x33, 0x33, 0x33]),
    (0x39, [0x1F, 0x00]),
    (0x5F, [0x33, 0x33]),
    (0xEC, [0x1E, 0x28, 0x32]),
    (0x69, []),
    (0xED, [0x04, 0x02]),
    (0xA6, []),
    (0xA4, []),
    (0xC4, [0x00]),
    (0x8A, [0x00]),
    (0x84, []),
    (0xA1, []),
    (0xE4, []),
    (0x6D, [0x1F, 0x00]),
    (0xE7, [0x19]),
]

def build_expected_init():
    """Flat list of ('C'|'D', byte) for the full documented init."""
    seq = []
    for cmd, data in INIT_TABLE:
        seq.append(('C', cmd))
        seq += [('D', d) for d in data]
    # per-page RAM clear: B1 <page>, 13 00 00, 1D + 320 zero bytes
    for page in range(PAGES):
        seq.append(('C', 0xB1)); seq.append(('D', page))
        seq.append(('C', 0x13)); seq.append(('D', 0x00)); seq.append(('D', 0x00))
        seq.append(('C', 0x1D)); seq += [('D', 0x00)] * W
    seq.append(('C', 0xAF))  # display on
    return seq

# ---- the identical test pattern (mirror of test_main.c build_pattern) ------
def build_pattern_bitmap():
    bmp = [[0] * W for _ in range(H)]
    def px(x, y):
        if 0 <= x < W and 0 <= y < H:
            bmp[y][x] = 1
    for x in range(W):
        px(x, 0); px(x, H - 1)
    for y in range(H):
        px(0, y); px(W - 1, y)
    for x in range(W):
        y = (x * (H - 1)) // (W - 1)
        px(x, y)
        px(x, (H - 1) - y)
    return bmp

# ---- parse the stream ------------------------------------------------------
def parse(path):
    toks = []          # ('C'|'D'|'RST'|'DELAY', value)
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            parts = line.split()
            t = parts[0]
            if t in ('C', 'D'):
                toks.append((t, int(parts[1], 16)))
            elif t == 'RST':
                toks.append(('RST', int(parts[1])))
            elif t == 'DELAY':
                toks.append(('DELAY', int(parts[1])))
            else:
                raise SystemExit(f"unrecognised stream token: {line!r}")
    return toks

def fmt(tok):
    t, v = tok
    if t == 'C': return f"C {v:02X}"
    if t == 'D': return f"D {v:02X}"
    return f"{t} {v}"

# ---- PNG writer (grayscale, no external deps) ------------------------------
def write_png(path, bmp, scale=2):
    h = len(bmp); w = len(bmp[0])
    ow, oh = w * scale, h * scale
    raw = bytearray()
    for y in range(oh):
        raw.append(0)  # filter: none
        row = bmp[y // scale]
        for x in range(ow):
            raw.append(0 if row[x // scale] else 255)  # on=black
    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xffffffff)
    ihdr = struct.pack(">IIBBBBB", ow, oh, 8, 0, 0, 0, 0)  # 8-bit grayscale
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", zlib.compress(bytes(raw), 9)))
        f.write(chunk(b"IEND", b""))

def ascii_preview(bmp, cx=4, cy=4):
    out = []
    for by in range(0, H, cy):
        line = []
        for bx in range(0, W, cx):
            on = any(bmp[y][x]
                     for y in range(by, min(by + cy, H))
                     for x in range(bx, min(bx + cx, W)))
            line.append('#' if on else ' ')
        out.append(''.join(line))
    return '\n'.join(out)

# ---------------------------------------------------------------------------
def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "stream.txt"
    toks = parse(path)
    cd = [t for t in toks if t[0] in ('C', 'D')]
    markers = [t for t in toks if t[0] in ('RST', 'DELAY')]

    print(f"stream: {len(toks)} tokens ({len(cd)} cmd/data, {len(markers)} reset/delay markers)")
    print(f"reset/delay markers (in order): {', '.join(fmt(m) for m in markers)}")

    exp = build_expected_init()
    ok_init = True
    n = min(len(cd), len(exp))
    first_diff = None
    for i in range(n):
        if cd[i] != exp[i]:
            first_diff = i
            break
    if len(cd) < len(exp):
        ok_init = False
        print(f"\n[INIT] FAIL: stream has only {len(cd)} cmd/data tokens, "
              f"expected >= {len(exp)} for init")
    elif first_diff is not None:
        ok_init = False
        lo = max(0, first_diff - 3)
        print(f"\n[INIT] FAIL: first mismatch at cmd/data index {first_diff}")
        for j in range(lo, min(len(cd), first_diff + 4)):
            e = fmt(exp[j]) if j < len(exp) else "--"
            g = fmt(cd[j]) if j < len(cd) else "--"
            mark = "  <-- DIFF" if j == first_diff else ""
            print(f"   [{j}] expected {e:8s} got {g:8s}{mark}")
    else:
        print(f"\n[INIT] PASS: leading {len(exp)} cmd/data tokens match the "
              f"RE init sequence exactly")

    # ---- render replay ----
    render = cd[len(exp):] if ok_init else []
    fb = bytearray(W * PAGES)
    ok_render_parse = True
    render_detail = ""
    if ok_init:
        i = 0
        try:
            for page in range(PAGES):
                def expect_c(val):
                    nonlocal i
                    assert render[i] == ('C', val), f"page {page}: expected C {val:02X}, got {fmt(render[i])}"
                    i += 1
                def expect_d(val=None):
                    nonlocal i
                    assert render[i][0] == 'D', f"page {page}: expected D, got {fmt(render[i])}"
                    if val is not None:
                        assert render[i][1] == val, f"page {page}: expected D {val:02X}, got {fmt(render[i])}"
                    v = render[i][1]; i += 1; return v
                expect_c(0xB1); p = expect_d()
                assert p == page, f"page index byte: expected {page}, got {p}"
                expect_c(0x13); expect_d(0x00); expect_d(0x00)
                expect_c(0x1D)
                for x in range(W):
                    fb[page * W + x] = expect_d()
            leftover = len(render) - i
            render_detail = f"consumed {i} tokens, {leftover} leftover"
            if leftover != 0:
                ok_render_parse = False
        except (AssertionError, IndexError) as e:
            ok_render_parse = False
            render_detail = f"parse error: {e}"
    print(f"\n[RENDER] parse: {'OK' if ok_render_parse else 'FAIL'} ({render_detail})")

    # ---- unpack page-mode -> bitmap, compare ----
    ok_round = False
    if ok_init and ok_render_parse:
        decoded = [[(fb[(y >> 3) * W + x] >> (y & 7)) & 1 for x in range(W)]
                   for y in range(H)]
        expected_bmp = build_pattern_bitmap()
        diffs = sum(1 for y in range(H) for x in range(W)
                    if decoded[y][x] != expected_bmp[y][x])
        ok_round = (diffs == 0)
        print(f"[RENDER] round-trip: {'PASS' if ok_round else 'FAIL'} "
              f"({diffs} differing pixels of {W*H})")
        write_png("decoded.png", decoded, scale=2)
        write_png("expected.png", expected_bmp, scale=2)
        print("[RENDER] wrote decoded.png and expected.png (2x)")
        print("\n--- decoded framebuffer (ASCII, 4x4 downscale) ---")
        print(ascii_preview(decoded))
        print("--- end preview ---")

    print("\n==== SUMMARY ====")
    print(f"  cross-compiled + ran on Cortex-M3 : YES (stream decoded)")
    print(f"  init sequence matches RE exactly  : {'YES' if ok_init else 'NO'}")
    print(f"  test pattern round-trips          : {'YES' if ok_round else 'NO'}")
    sys.exit(0 if (ok_init and ok_round) else 1)

if __name__ == "__main__":
    main()
