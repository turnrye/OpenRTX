#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""ID-5100 MAIN <-> SUB link and PLL bus: decode a logic-analyser capture.

Reads a sigrok session (.sr), a VCD (sigrok, KingstVIS, PulseView), a
KingstVIS CSV export, a sigrok CSV (sigrok-cli -O csv) or a Saleae Logic 2
digital CSV export, and prints:

  - MAIN>SUB frames (SCTRG low, SCSCK rising edges, SCTXD LSB first) with the
    register meanings (FC idx data.. FE, FF escapes), FB commands, and the
    SCACK timing around each frame;
  - SUB>MAIN replies (SCRXD low request, SCTXD low grant, SCRXD sampled after
    each SCSCK rising edge);
  - SCTXS -> SCTXI (TX key to the SUB's echo) latency;
  - MB15A02 words on PLLDATA/PLLCK latched by L_PLLSTB (PLL A) or R_PLLSTB
    (PLL B): R words (16 bit: SW, R, 1) and N words (19 bit: B, A, 0), with
    the LO they give, and the time to lock if L_UNLK/R_UNLK are captured;
  - bit rate and clock duty statistics of the link (the H8S SCI needs a
    clock period of at least 6 CPU cycles, 305 ns, with 40-60 % duty).

Signal names (case-insensitive) are taken from the capture's channel names or
mapped with --map NAME=CHANNEL,...: SCSCK SCTXD SCRXD SCTRG SCACK SCTXS SCTXI
SCRES PLLDATA PLLCK L_PLLSTB R_PLLSTB L_UNLK R_UNLK. Any subset works; frames
need at least SCSCK and SCTXD (with SCTRG, or split by clock gaps without it).

Protocol and maths: radio-re docs/sub-cpu-study.md sections 2.4-2.7 and
analysis/firmware-maps/rx610-radio-control.md section 3.

  sub_capture_decode.py capture.sr
  sub_capture_decode.py kingst.csv     KingstVIS: File > Export, CSV (or VCD)
  sub_capture_decode.py export.csv --map SCSCK="Channel 0",SCTXD="Channel 1"
  sub_capture_decode.py --golden        the expected PLL words for the bench tunes
  sub_capture_decode.py --selftest      decode a synthetic capture
"""
from __future__ import annotations

import argparse
import configparser
import csv
import io
import statistics
import sys
import zipfile

SIGNALS = ["SCSCK", "SCTXD", "SCRXD", "SCTRG", "SCACK", "SCTXS", "SCTXI", "SCRES",
           "PLLDATA", "PLLCK", "L_PLLSTB", "R_PLLSTB", "L_UNLK", "R_UNLK"]

REF_HZ = {"A": 12_800_000, "B": 15_300_000}   # X200 / X201
IF_HZ = {"A": 38_850_000, "B": 46_350_000}    # SUB regs 0x00 / 0x04, stock
STEPS = {0: 5000, 1: 6250, 2: 8330}           # SUB regs 0x14..0x16

REG_NAMES = {0x18: ["MIC1", "MAIN_DASEL", "BTMICSW", "MIC2"],
             0x19: ["PLAY", "MICMUTE", "VRX_RPT", "URX_RPT", "R_DASEL", "FMREC_SEL"],
             0x1A: ["AF_SW", "AF_RSW", "L_DASEL", "L_RMUTE", "R_RMUTE", "DTCS_SEL"],
             0x1B: ["CLSFT1", "CLSFT2", "CLSFT3", "L_AFMUTE", "R_AFMUTE", "DCSFT"]}


# ---- PLL maths (MB15A02, SUB 0x48A0 / 0x490A / 0x4A34) ---------------------

def n_for(lo_hz: int, step: int) -> int:
    """SUB 0x48A0: N = round(LO / step); 8.33 kHz channels use 12.5/3 kHz."""
    if step == 8330:
        return (3 * lo_hz * 2 // 12500 + 1) // 2
    return (lo_hz * 2 // step + 1) // 2


def r_for(ref: int, step: int) -> int:
    return n_for(ref, step)


def r_word(r: int, sw: bool) -> int:
    """16 bits, MSB first: SW, R (14 bits, at bit 1), control bit 1."""
    return (0x8000 if sw else 0) | ((r << 1) & 0x7FFE) | 1


def n_word(n: int, sw: bool) -> int:
    """19 bits, MSB first: B (11), A (7), control bit 0. SW set: prescaler
    64/65, A = N mod 64 (A6 = 0); clear: 128/129, A = N mod 128."""
    p = 64 if sw else 128
    return (((n // p) << 7) | (n % p)) << 1


def decode_r(word: int) -> tuple[bool, int]:
    return bool(word & 0x8000), (word >> 1) & 0x3FFF


def decode_n(word: int, sw: bool) -> int:
    v = word >> 1
    b, a = v >> 7, v & 0x7F
    return b * (64 if sw else 128) + a


def lo_for(band: str, rx_hz: int, mode: int) -> int:
    """SUB reg 0x17 LO mode: 0 f + IF, 1 f - IF, 3 2(f - IF)."""
    if mode == 1:
        return rx_hz - IF_HZ[band]
    if mode == 3:
        return 2 * (rx_hz - IF_HZ[band])
    return rx_hz + IF_HZ[band]


def golden() -> list[tuple[str, str, int, int]]:
    """(what, PLL, bits, word) for the bench's tunes, stock 5 kHz steps, SW 0.
    LO modes as the MAIN's tables pick them (Id5100Sub.cpp LO_BP / LO_MODE):
    band A 146.52 high side, band A 446.00 low side; band B parked at 1 GHz."""
    out = []
    ra, rb = r_for(REF_HZ["A"], 5000), r_for(REF_HZ["B"], 5000)
    out.append(("R, band A, 5 kHz", "A", 16, r_word(ra, False)))
    out.append(("R, band B, 5 kHz", "B", 16, r_word(rb, False)))
    for what, band, hz, mode in [("RX A 146.520 MHz (LO f+IF 185.370)", "A", 146_520_000, 0),
                                 ("RX A 446.000 MHz (LO f-IF 407.150)", "A", 446_000_000, 1),
                                 ("RX B parked 1 GHz (LO 1046.350)", "B", 1_000_000_000, 0)]:
        out.append((what, band, 19, n_word(n_for(lo_for(band, hz, mode), 5000), False)))
    out.append(("TX 146.520 MHz on PLL A (N = f/step)", "A", 19, n_word(n_for(146_520_000, 5000), False)))
    out.append(("TX 446.000 MHz on PLL B (N = f/step)", "B", 19, n_word(n_for(446_000_000, 5000), False)))
    return out


# ---- capture readers -------------------------------------------------------

class Capture:
    """Per-signal edge lists: name -> (initial level, [(t, level), ...])."""

    def __init__(self):
        self.sig: dict[str, tuple[int, list[tuple[float, int]]]] = {}
        self.end = 0.0

    def level(self, name: str, t: float) -> int:
        init, edges = self.sig[name]
        lv = init
        lo, hi = 0, len(edges)
        while lo < hi:               # last edge at or before t
            mid = (lo + hi) // 2
            if edges[mid][0] <= t:
                lo = mid + 1
            else:
                hi = mid
        if lo:
            lv = edges[lo - 1][1]
        return lv

    def edges(self, name: str, level: int | None = None) -> list[float]:
        if name not in self.sig:
            return []
        return [t for t, lv in self.sig[name][1] if level is None or lv == level]


def resolve(names: list[str], mapping: dict[str, str]) -> dict[str, int]:
    """Signal -> column index, from --map or the capture's own names."""
    idx = {}
    low = [n.strip().lower() for n in names]
    for sig in SIGNALS:
        want = mapping.get(sig, sig).strip().lower()
        if want in low:
            idx[sig] = low.index(want)
    return idx


def from_samples(names: list[str], rows, rate: float, mapping) -> Capture:
    cap, cols = Capture(), resolve(names, mapping)
    prev = {}
    n = 0
    for n, row in enumerate(rows):
        t = n / rate
        for sig, c in cols.items():
            lv = row[c]
            if sig not in prev:
                cap.sig[sig] = (lv, [])
            elif lv != prev[sig]:
                cap.sig[sig][1].append((t, lv))
            prev[sig] = lv
    cap.end = n / rate
    return cap


def read_sr(path: str, mapping) -> Capture:
    z = zipfile.ZipFile(path)
    meta = configparser.ConfigParser()
    meta.read_string(z.read("metadata").decode())
    dev = [s for s in meta.sections() if s.startswith("device")][0]
    m = meta[dev]
    rate = m["samplerate"].split()
    mult = {"hz": 1, "khz": 1e3, "mhz": 1e6, "ghz": 1e9}
    rate = float(rate[0]) * mult[rate[1].lower()] if len(rate) > 1 else float(rate[0])
    unit = int(m.get("unitsize", "1"))
    total = int(m.get("total probes", "8"))
    names = [m.get(f"probe{i + 1}", f"D{i}") for i in range(total)]
    chunks = sorted((f for f in z.namelist() if f.startswith(m.get("capturefile", "logic-1"))),
                    key=lambda f: int(f.rsplit("-", 1)[1]) if f.rsplit("-", 1)[1].isdigit() else 0)
    data = b"".join(z.read(f) for f in chunks)

    def rows():
        for i in range(0, len(data) - unit + 1, unit):
            v = int.from_bytes(data[i:i + unit], "little")
            yield [(v >> b) & 1 for b in range(total)]
    return from_samples(names, rows(), rate, mapping)


TIME_UNITS = {"s": 1.0, "ms": 1e-3, "us": 1e-6, "µs": 1e-6, "ns": 1e-9}


def time_scale(header: str) -> float:
    """The unit in a time column's name: Time[s], Time (us), Time [ns] ..."""
    h = header.lower()
    for sep in "[(":
        if sep in h:
            unit = h.split(sep, 1)[1].strip(" ])")
            return TIME_UNITS.get(unit, 1.0)
    return 1.0


def read_csv(path: str, mapping, rate: float | None) -> Capture:
    text = open(path, newline="", encoding="utf-8-sig").read()
    lines = [l for l in text.splitlines() if l.strip() and not l.startswith(";")]
    try:
        dialect = csv.Sniffer().sniff(lines[0], delimiters=",;\t")
    except csv.Error:
        dialect = csv.excel
    rd = [r for r in csv.reader(io.StringIO("\n".join(lines)), dialect) if r]
    head = [h.strip() for h in rd[0]]
    body = rd[1:]
    if head[0].lower().startswith("time"):
        # Saleae and KingstVIS: a time column (seconds unless the header
        # says otherwise), one row per change or per sample
        scale = time_scale(head[0])
        cap, cols = Capture(), resolve(head, mapping)
        prev = {}
        for row in body:
            t = float(row[0]) * scale
            for sig, c in cols.items():
                lv = int(float(row[c].strip() or 0))
                if sig not in prev:
                    cap.sig[sig] = (lv, [])
                elif lv != prev[sig]:
                    cap.sig[sig][1].append((t, lv))
                prev[sig] = lv
            cap.end = t
        return cap
    if rate is None:
        sys.exit("a CSV without a time column needs --samplerate")
    return from_samples(head, ([int(x) for x in r] for r in body), rate, mapping)


def read_vcd(path: str, mapping) -> Capture:
    """Value change dump (sigrok, KingstVIS, PulseView): 1-bit wires."""
    cap, ids, scale, t = Capture(), {}, 1e-9, 0.0
    names = []
    tokens = open(path, encoding="utf-8", errors="replace").read().split()
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok == "$timescale":
            j = i + 1
            spec = ""
            while tokens[j] != "$end":
                spec += tokens[j]
                j += 1
            num = "".join(ch for ch in spec if ch.isdigit()) or "1"
            unit = spec[len(num):] if spec.startswith(num) else spec.lstrip("0123456789")
            scale = int(num) * {"s": 1, "ms": 1e-3, "us": 1e-6, "ns": 1e-9, "ps": 1e-12,
                                "fs": 1e-15}.get(unit, 1e-9)
            i = j + 1
            continue
        if tok == "$var":
            # $var wire 1 <id> <name> [range] $end
            ident, name = tokens[i + 3], tokens[i + 4]
            names.append((ident, name))
            while tokens[i] != "$end":
                i += 1
            i += 1
            continue
        if tok.startswith("$"):
            while tokens[i] != "$end" and tok not in ("$dumpvars", "$end"):
                i += 1
            i += 1
            continue
        if tok.startswith("#"):
            t = int(tok[1:]) * scale
            cap.end = max(cap.end, t)
        else:
            if tok[0] in "bB":
                val, ident = tok[1:], tokens[i + 1]
                i += 1
            else:
                val, ident = tok[0], tok[1:]
            lv = 1 if val[-1:] == "1" else 0
            sig = ids.get(ident)
            if sig is None and not ids and names:
                cols = resolve([n for _, n in names], mapping)
                ids.update({names[c][0]: sig_ for sig_, c in cols.items()})
                sig = ids.get(ident)
            if sig:
                if sig not in cap.sig:
                    cap.sig[sig] = (lv, [])
                elif cap.level(sig, t) != lv or not cap.sig[sig][1]:
                    if cap.sig[sig][1] or cap.sig[sig][0] != lv:
                        cap.sig[sig][1].append((t, lv))
        i += 1
    return cap


# ---- decoders --------------------------------------------------------------

def bits_lsb(bits: list[int]) -> list[int]:
    return [sum(b << i for i, b in enumerate(bits[k:k + 8])) for k in range(0, len(bits) - 7, 8)]


def unescape(b: list[int]) -> list[int]:
    out, i = [], 0
    while i < len(b):
        v = b[i]
        if v == 0xFF and i + 1 < len(b):
            i += 1
            v = 0xF0 | b[i]
        out.append(v)
        i += 1
    return out


def describe(frame: list[int]) -> str:
    if len(frame) < 3 or frame[-1] != 0xFE:
        return "not a frame (no FE)"
    if frame[0] == 0xFB:
        return {1: "ping (leaves the SUB's power-on gate)",
                2: "ENTER THE SUB'S LOADER"}.get(frame[1], f"command {frame[1]:02X}")
    if frame[0] != 0xFC:
        return "not a frame (starts %02X)" % frame[0]
    idx, data = frame[1], unescape(frame[2:-1])
    regs = {idx + i: v for i, v in enumerate(data)}
    parts = [f"regs 0x{idx:02X}..0x{idx + len(data) - 1:02X}"]
    for base, what in [(0x00, "IF A"), (0x04, "IF B"), (0x08, "RX A"), (0x0C, "RX B"), (0x10, "TX")]:
        if all(base + k in regs for k in range(4)):
            hz = int.from_bytes(bytes(regs[base + k] for k in range(4)), "big")
            parts.append(f"{what} {hz} Hz")
    for r, what in [(0x14, "step A"), (0x15, "step B"), (0x16, "step TX")]:
        if r in regs:
            parts.append(f"{what} {STEPS.get(regs[r], 5000)}")
    if 0x17 in regs:
        v = regs[0x17]
        parts.append(f"LO A {v & 7}{' SW' if v & 8 else ''} B {(v >> 4) & 7}{' SW' if v & 0x80 else ''}")
    for r, names in REG_NAMES.items():
        if r in regs:
            on = [n for i, n in enumerate(names) if regs[r] >> i & 1]
            parts.append(f"0x{r:02X}=[{' '.join(on) or '-'}]")
    if 0x1C in regs:
        parts.append(f"REFC A {regs[0x1C]}")
    if 0x1D in regs:
        parts.append(f"REFC B {regs[0x1D]}")
    if 0x1E in regs:
        v = regs[0x1E]
        parts.append(f"0x1E: TX mode {v & 1}{', HELLO' if v & 2 else ''}")
    return "; ".join(parts)


def us(dt: float) -> str:
    return f"{dt * 1e6:.1f} us" if dt < 1e-3 else f"{dt * 1e3:.3f} ms"


def link(cap: Capture, out) -> list[dict]:
    if "SCSCK" not in cap.sig or "SCTXD" not in cap.sig:
        print("link: SCSCK and SCTXD not both captured, skipped", file=out)
        return []
    rises = cap.edges("SCSCK", 1)
    falls = cap.edges("SCSCK", 0)
    frames = []
    if "SCTRG" in cap.sig:
        lows = cap.edges("SCTRG", 0)
        highs = cap.edges("SCTRG", 1)
        spans = []
        for t0 in lows:
            t1 = next((t for t in highs if t > t0), cap.end)
            spans.append((t0, t1))
    else:
        # No SCTRG: a frame is a run of clocks with gaps under 20 us
        spans, start, last = [], None, None
        for t in rises:
            if start is None:
                start = t
            elif t - last > 20e-6:
                spans.append((start - 1e-9, last + 1e-9))
                start = t
            last = t
        if start is not None:
            spans.append((start - 1e-9, last + 1e-9))
    for t0, t1 in spans:
        clk = [t for t in rises if t0 < t < t1]
        bits = [cap.level("SCTXD", t - 5e-9) for t in clk]
        raw = bits_lsb(bits)
        f = {"t": t0, "end": t1, "bytes": raw, "bits": len(bits), "clk": clk}
        if "SCACK" in cap.sig:
            down = next((t for t in cap.edges("SCACK", 0) if t >= t0), None)
            up = next((t for t in cap.edges("SCACK", 1) if t >= t1), None)
            f["ack_low"] = down - t0 if down is not None and down < t1 else None
            f["ack_high"] = up - t1 if up is not None else None
        if "SCRXD" in cap.sig:
            f["sub_bits"] = bits_lsb([cap.level("SCRXD", t + 50e-9) for t in clk])
        frames.append(f)
    print(f"link: {len(frames)} MAIN>SUB frames", file=out)
    periods, highs_w, lows_w = [], [], []
    for f in frames:
        c = f["clk"]
        periods += [b - a for a, b in zip(c, c[1:]) if b - a < 5e-6]
        for t in c:
            fall_before = max((x for x in falls if x < t), default=None)
            if fall_before is not None and t - fall_before < 5e-6:
                lows_w.append(t - fall_before)
            fall_after = next((x for x in falls if x > t), None)
            if fall_after is not None and fall_after - t < 5e-6:
                highs_w.append(fall_after - t)
        extra = ""
        if f.get("ack_low") is not None:
            extra += f"  SCACK low +{us(f['ack_low'])}"
        if f.get("ack_high") is not None:
            extra += f", high +{us(f['ack_high'])} after SCTRG"
        rem = f["bits"] % 8
        hexs = " ".join(f"{b:02X}" for b in f["bytes"])
        print(f"{f['t'] * 1e3:12.3f} ms MAIN>SUB {hexs}{' (+%d bits)' % rem if rem else ''}"
              f"{extra}\n{'':18}{describe(f['bytes'])}", file=out)
    if periods:
        med = statistics.median(periods)
        print(f"link clock: {len(periods)} periods within bytes, median {med * 1e9:.0f} ns "
              f"({1e-3 / med:.0f} kbit/s), min {min(periods) * 1e9:.0f} ns "
              f"(SUB needs >= 305 ns)", file=out)
    if periods:
        cut = 1.5 * statistics.median(periods)
        highs_w = [w for w in highs_w if w < cut]
        lows_w = [w for w in lows_w if w < cut]
    if highs_w and lows_w:
        print(f"link clock: high {min(highs_w) * 1e9:.0f}..{max(highs_w) * 1e9:.0f} ns, "
              f"low {min(lows_w) * 1e9:.0f}..{max(lows_w) * 1e9:.0f} ns "
              f"(SUB needs 40-60 % of the period)", file=out)
    acks = [f["ack_low"] for f in frames if f.get("ack_low") is not None]
    if acks:
        print(f"SCACK latency after SCTRG low: median {us(statistics.median(acks))}, "
              f"max {us(max(acks))} (stock MAIN waits up to 10 ms)", file=out)
    replies(cap, frames, out)
    return frames


def replies(cap: Capture, frames: list[dict], out):
    """SUB>MAIN: SCRXD low (request) then SCTXD low (grant), clocks outside frames."""
    if "SCRXD" not in cap.sig:
        return
    rises = cap.edges("SCSCK", 1)
    busy_until = -1.0
    for treq in cap.edges("SCRXD", 0):
        if treq <= busy_until or any(f["t"] <= treq <= f["end"] for f in frames):
            continue
        grant = next((t for t in cap.edges("SCTXD", 0) if t > treq), None)
        if grant is None:
            print(f"{treq * 1e3:12.3f} ms SUB asks to send (SCRXD low), never granted", file=out)
            continue
        release = next((t for t in cap.edges("SCTXD", 1) if t > grant), cap.end)
        busy_until = release
        clk = [t for t in rises if grant < t < release]
        b = bits_lsb([cap.level("SCRXD", t + 50e-9) for t in clk])
        txt = "".join(chr(x) if 32 <= x < 127 else "." for x in b)
        print(f"{treq * 1e3:12.3f} ms SUB>MAIN request, grant +{us(grant - treq)}: "
              f"{' '.join(f'{x:02X}' for x in b)}  '{txt}'", file=out)


def txkey(cap: Capture, out):
    if "SCTXS" not in cap.sig:
        return
    for t in cap.edges("SCTXS"):
        lv = cap.level("SCTXS", t)
        echo = None
        if "SCTXI" in cap.sig:
            echo = next((x for x in cap.edges("SCTXI", lv) if x >= t), None)
        print(f"{t * 1e3:12.3f} ms SCTXS {'KEY' if lv else 'unkey'}"
              + (f", SCTXI follows +{us(echo - t)}" if echo is not None else ", no SCTXI edge"),
              file=out)


def pll(cap: Capture, out):
    if "PLLDATA" not in cap.sig or "PLLCK" not in cap.sig:
        print("pll: PLLDATA and PLLCK not both captured, skipped", file=out)
        return
    clk = cap.edges("PLLCK", 1)
    strobes = sorted([(t, "A") for t in cap.edges("L_PLLSTB", 1)]
                     + [(t, "B") for t in cap.edges("R_PLLSTB", 1)])
    if not strobes:
        print("pll: no latch strobe captured (L_PLLSTB / R_PLLSTB), words not split", file=out)
        return
    gold = {(band, bits, word): what for what, band, bits, word in golden()}
    sw = {"A": False, "B": False}
    rw = {"A": None, "B": None}
    prev = 0.0
    for t, band in strobes:
        bits = [cap.level("PLLDATA", x - 5e-9) for x in clk if prev < x < t]
        prev = t
        word = 0
        for b in bits:
            word = (word << 1) | b
        note = ""
        if len(bits) == 16 and word & 1:
            sw[band], r = decode_r(word)
            rw[band] = r
            note = f"R word: SW {int(sw[band])}, R {r} -> f_comp {REF_HZ[band] / r:.1f} Hz"
        elif len(bits) == 19 and not word & 1:
            n = decode_n(word, sw[band])
            note = f"N word: N {n}"
            if rw[band]:
                lo = n * REF_HZ[band] / rw[band]
                note += (f" -> VCO {lo / 1e6:.4f} MHz (receiving {(lo - IF_HZ[band]) / 1e6:.4f} "
                         f"if high side, {(lo + IF_HZ[band]) / 1e6:.4f} if low side; "
                         f"or a TX carrier at {lo / 1e6:.4f})")
        else:
            note = f"{len(bits)} bits: not an MB15A02 word"
        g = gold.get((band, len(bits), word))
        lock = ""
        unlk = "L_UNLK" if band == "A" else "R_UNLK"
        if len(bits) == 19 and unlk in cap.sig:
            # L_UNLK / R_UNLK: high = locked (MAIN P83/P82)
            if cap.level(unlk, t + 1e-6) == 0:
                up = next((x for x in cap.edges(unlk, 1) if x > t), None)
                lock = f"; locked +{us(up - t)}" if up else "; never locked in the capture"
            else:
                lock = "; lock line stayed high"
        print(f"{t * 1e3:12.3f} ms PLL {band} {len(bits):2d} bits {word:05X}  {note}"
              f"{'  = GOLDEN ' + g if g else ''}{lock}", file=out)


def decode(cap: Capture, out=sys.stdout):
    print(f"capture: {cap.end * 1e3:.3f} ms, signals: {', '.join(sorted(cap.sig))}", file=out)
    if "SCRES" in cap.sig:
        for t in cap.edges("SCRES"):
            print(f"{t * 1e3:12.3f} ms SCRES {'released' if cap.level('SCRES', t) else 'RESET'}",
                  file=out)
    link(cap, out)
    txkey(cap, out)
    pll(cap, out)


# ---- self-test -------------------------------------------------------------

def synth(rate=20e6) -> tuple[list[str], list[list[int]]]:
    """A capture of the stock MAIN's power-on ping, a 146.52 MHz tune and the
    SUB's answer, made from the documented protocol (no recorded bytes)."""
    names = SIGNALS[:12]
    st = {n: 1 for n in names}
    st.update(PLLDATA=0, PLLCK=0, L_PLLSTB=0, R_PLLSTB=0, SCTXS=0, SCTXI=0)
    rows = []

    def hold(sec):
        rows.extend([[st[n] for n in names]] * max(1, int(sec * rate)))

    def frame(b, half=0.6e-6):
        st["SCTRG"] = 0
        hold(5e-6)
        st["SCACK"] = 0
        hold(5e-6)
        for byte in b:
            for i in range(8):
                st["SCSCK"], st["SCTXD"] = 0, (byte >> i) & 1
                hold(half)
                st["SCSCK"] = 1
                hold(half)
            hold(1e-6)
        st["SCTXD"] = st["SCTRG"] = 1
        hold(5e-6)
        st["SCACK"] = 1
        hold(20e-6)

    def pllw(word, nbits, strobe):
        for i in reversed(range(nbits)):
            st["PLLDATA"] = (word >> i) & 1
            hold(0.3e-6)
            st["PLLCK"] = 1
            hold(0.3e-6)
            st["PLLCK"] = 0
        st[strobe] = 1
        hold(0.3e-6)
        st[strobe] = 0
        hold(2e-6)

    hold(10e-6)
    frame([0xFB, 0x01, 0xFE])
    frame([0xFC, 0x08] + list((146_520_000).to_bytes(4, "big")) + [0xFE])
    pllw(r_word(r_for(REF_HZ["A"], 5000), False), 16, "L_PLLSTB")
    pllw(n_word(n_for(146_520_000 + IF_HZ["A"], 5000), False), 19, "L_PLLSTB")
    frame([0xFC, 0x1E, 0x02, 0xFE])
    st["SCRXD"] = 0             # the SUB asks
    hold(30e-6)
    st["SCTXD"] = 0             # the grant
    hold(50e-6)
    for byte in [0xFC, 0x00] + list(b"301E00100E00") + [0xFE]:
        for i in range(8):
            st["SCSCK"] = 0
            st["SCRXD"] = (byte >> i) & 1
            hold(0.6e-6)
            st["SCSCK"] = 1
            hold(0.6e-6)
    st["SCTXD"] = st["SCRXD"] = 1
    hold(10e-6)
    st["SCTXS"] = 1
    hold(300e-6)
    st["SCTXI"] = 1
    hold(50e-6)
    return names, rows


def selftest() -> bool:
    ok = True
    # The maths against the worked example (rx610-radio-control.md 3.6):
    # 146.520 MHz, LO 185.37 MHz, N 37074, R 2560
    ok &= n_for(185_370_000, 5000) == 37074 and r_for(12_800_000, 5000) == 2560
    ok &= decode_n(n_word(37074, False), False) == 37074 == decode_n(n_word(37074, True), True)
    ok &= decode_r(r_word(2560, True)) == (True, 2560)
    names, rows = synth()
    cap = from_samples(names, rows, 20e6, {})
    buf = io.StringIO()
    decode(cap, buf)
    text = buf.getvalue()
    for want in ["ping (leaves", "RX A 146520000 Hz", "HELLO",
                 "= GOLDEN R, band A, 5 kHz", "= GOLDEN RX A 146.520 MHz",
                 "'..301E00100E00.'", "SCTXI follows +", "kbit/s"]:
        if want not in text:
            print("selftest: missing", repr(want))
            ok = False
    print(text if not ok else "selftest: decoded the synthetic capture as expected")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("capture", nargs="?")
    ap.add_argument("--map", default="", help="NAME=CHANNEL,... (e.g. SCSCK=D0,SCTXD=D1)")
    ap.add_argument("--samplerate", type=float, help="Hz, for a CSV without a time column")
    ap.add_argument("--golden", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        sys.exit(0 if selftest() else 1)
    if a.golden:
        print("Expected MB15A02 words (stock 5 kHz steps, prescaler SW 0; MSB first):")
        for what, band, bits, word in golden():
            print(f"  PLL {band} {bits:2d} bits {word:05X}  {what}")
        return
    if not a.capture:
        ap.error("a capture, --golden or --selftest")
    mapping = dict(kv.split("=", 1) for kv in a.map.split(",") if "=" in kv)
    mapping = {k.strip().upper(): v for k, v in mapping.items()}
    if a.capture.endswith(".sr"):
        cap = read_sr(a.capture, mapping)
    elif a.capture.lower().endswith(".vcd"):
        cap = read_vcd(a.capture, mapping)
    else:
        cap = read_csv(a.capture, mapping, a.samplerate)
    decode(cap)


if __name__ == "__main__":
    main()
