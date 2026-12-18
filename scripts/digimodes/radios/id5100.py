# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The Icom ID-5100 (OpenRTX, -Did5100_digimodes=true) as an FskRadio.

Its [DATA] console (SCI5, 38400 8N1; platform/targets/ID5100_main/fsk.h):

- slow lever: REFC, the TCXO's VCON trim (SUB reg 0x1C band A, 0x1D band
  B), DC-coupled, a few Hz per count on 2 m (alt-modulation-options.md 2.1),
  plus DA0 (the CTCSS D/A into the modulator, AC-coupled) for the fine part:
  fsk load / sym / go;
- fast lever: the id5100-dsp firmware's TX DAC (SC-1445) on the DV path
  (MAIN_DASEL), flat to about 11.6 kHz and AC-coupled: fsk dload / dsym /
  dlev / dgo, REFC holding the mean;
- receive: fsk rx (AN12 / AN1 at 250 S/s) or fsk drx (the DSP's 24 kHz
  discriminator capture decimated on the DSP).

The firmware refuses to key outside 144-148 / 420-450 MHz, at anything but
Low, past its ceiling, or with no calibration for a lever a table needs.
"""
import re
import time

from ..core import best_offset, crc16_ccitt_false, refc_for
from ..radio import FskRadio, Lever, PlayResult

BAUD = 38400
GRID_HZ = 5000
DRX_LINE = 25


def band_of(hz):
    """TX below 400 MHz runs PLL A (band a), from 400 MHz PLL B (band b)."""
    return "a" if hz < 400000000 else "b"


class Console:
    """The [DATA] console: commands and their one-line replies."""

    def __init__(self, port, log=None, ser=None):
        if ser is None:
            import serial  # pyserial, only needed here
            # A device, or socket://host:port (the QEMU main's console)
            ser = serial.serial_for_url(port, baudrate=BAUD, timeout=0.1)
            time.sleep(0.3)  # the port just opened: let DTR/RTS settle
            if hasattr(ser, "reset_input_buffer"):
                ser.reset_input_buffer()
        self.s = ser
        self.log = log
        self.buf = b""

    def _w(self, text):
        if self.log:
            self.log.write(f">> {text!r}\n")
        self.s.write(text.encode())

    def lines(self, timeout):
        """Lines as they arrive, until timeout (s) with nothing new."""
        end = time.time() + timeout
        while time.time() < end:
            # One byte (or the timeout), then whatever else is waiting: a
            # read(4096) waited out the port's 0.1 s timeout on every reply,
            # and each command then took 0.1 s more than its bytes (bench
            # 2026-12-18: 0.11 s per fsk trim, which pushed a calibration
            # key-up past its 2 s ceiling)
            d = self.s.read(1)
            if d:
                waiting = getattr(self.s, "in_waiting", 0)
                if waiting:
                    d += self.s.read(waiting)
            if d:
                self.buf += d
                end = time.time() + timeout
            # next-v2 ends some replies with a bare CR (fsk dsp): split on either
            self.buf = self.buf.replace(b"\r\n", b"\n").replace(b"\r", b"\n")
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                line = line.decode(errors="replace").strip()
                if self.log:
                    self.log.write(f"<< {line}\n")
                if line:
                    yield line

    def cmd(self, line, want="fsk ", timeout=2.0):
        """Send a command, return the first reply line starting with `want`."""
        self._w(line + "\r")
        end = time.time() + timeout
        for r in self.lines(0.3):
            if r.startswith(want) or r.startswith("fsk ERR") or r == "?":
                return r
            if time.time() > end:
                break
        for r in self.lines(timeout):
            if r.startswith(want) or r.startswith("fsk ERR") or r == "?":
                return r
        raise TimeoutError(f"no reply to {line!r}")

    def check(self, line, want="fsk "):
        r = self.cmd(line, want)
        if "ERR" in r or r == "?":
            raise RuntimeError(f"{line!r}: {r}")
        return r

    def close(self):
        self.s.close()


class Id5100(FskRadio, Console):
    """The ID-5100 main's FSK engine."""

    model = "id5100"

    def __init__(self, port, log=None, ser=None):
        Console.__init__(self, port, log, ser)
        self.cal = {}            # band -> CalStore band dict, as applied
        self._dsp_table = None   # the table last loaded into the DSP

    # ---- identity and calibration -------------------------------------------

    def unit_id(self):
        r = self.check("fsk id", "fsk id")
        m = re.search(r"fsk id ([0-9A-F]{8}) cal (\w+)", r)
        if not m:
            raise RuntimeError(f"fsk id: {r}")
        if m.group(2) != "factory":
            raise RuntimeError("this radio's factory calibration block is unreadable or "
                               "unsigned: it has no unit id to keep a calibration under")
        return f"id5100-{m.group(1).lower()}"

    def centre(self, band):
        r = self.check(f"fsk par {band}", "fsk par")
        return int(re.search(r" c (\d+)", r).group(1))

    def apply_cal(self, cal, band=None):
        """Send a band's values: keys k c d t g h v of fsk par."""
        band = band or cal.get("band")
        for key, name in (("k", "k_mhz"), ("c", "centre"), ("d", "da_mhz"), ("t", "tau_ms"),
                          ("g", "deviation"), ("h", "dsp_mhz"), ("v", "dv_deviation")):
            v = cal.get(name)
            if v is None and name in ("centre", "deviation", "dv_deviation"):
                v = -1
            if v is not None:
                self.check(f"fsk par {band} {key} {int(v)}", "fsk par")
        self.cal[band] = dict(cal)

    def levers(self, freq_hz):
        band = band_of(freq_hz)
        c = self.cal.get(band, {})
        k = abs(c.get("k_mhz") or 0) / 1000.0
        centre = c.get("centre")
        refc = Lever("refc", "slow", step_hz=k, calibrated=bool(k),
                     range_hz=k * 128 if centre is None else k * min(centre, 255 - centre),
                     max_rate_bd=50.0)
        h = abs(c.get("dsp_mhz") or 0) / 1000.0
        dsp = Lever("dsp", "fast", step_hz=h, range_hz=h * 32767, max_rate_bd=11600.0,
                    tau_s=(c.get("dsp_tau_ms") or 0) / 1000.0, calibrated=bool(h))
        return {"slow": refc, "fast": dsp}

    # ---- the slow lever: fsk load / sym / go --------------------------------

    # The console's line is 160 characters (console.cpp line[160])
    def upload(self, table, per_line=32):
        if not table.evenly_spaced():
            raise ValueError(f"{table.mode}: REFC plays evenly spaced tones only")
        self.check(f"fsk load {table.mode} {table.unit_us} {table.spacing_mhz} "
                   f"{len(table.tones)} {int(round(table.ramp_ms))}")
        pairs = list(zip(table.tones, table.units))
        for i in range(0, len(pairs), per_line):
            hexs = "".join(f"{t:02X}{u:02X}" for t, u in pairs[i:i + per_line])
            self.check(f"fsk sym {hexs}")
        r = self.check("fsk sum")
        m = re.search(r"(\d+)/(\d+) ([0-9A-F]{4})", r)
        if not m or int(m.group(1)) != len(pairs) or int(m.group(3), 16) != table.crc():
            raise RuntimeError(f"upload check failed: {r} (want {len(pairs)} {table.crc():04X})")

    def go(self, carrier_hz, offset_hz, delay_ms):
        """Key and play; returns the duration. Send nothing until wait_end():
        any byte stops the table."""
        r = self.cmd(f"fsk go {carrier_hz} {offset_hz} {delay_ms}", "fsk go")
        if "ERR" in r:
            raise RuntimeError(f"fsk go: {r}")
        return int(r.split()[-1])

    # ---- the fast lever: fsk dload / dsym / dlev / dgo ----------------------

    @staticmethod
    def dsp_plan(table, offset_hz, k_mhz, h_mhz, centre_refc=True):
        """The DSP path's numbers for a table whose tone 0 sits `offset_hz`
        above the carrier: REFC counts holding the table's mean (0 when REFC
        is not calibrated: then the mean must sit on the grid point), and
        each level in mHz from where REFC puts the carrier."""
        sym = table.expanded().tones * max(1, table.repeat)
        offs = table.offsets_mhz()
        mean = offset_hz * 1000 + sum(offs[t] for t in sym) / len(sym)
        refc = refc_for(mean, k_mhz) if (k_mhz and centre_refc) else 0
        base = refc * k_mhz
        levels = [int(round(offset_hz * 1000 + o - base)) for o in offs]
        if h_mhz:
            worst = max(abs(v) for v in levels) / abs(h_mhz)
            if worst > 32767:
                raise ValueError(f"{table.mode}: a level needs {worst:.0f} DAC counts (> 32767): "
                                 "move the audio frequency so the mean sits on the grid point")
        return refc, levels

    def dsp_feature(self):
        """The DSP's FSK feature level (fsk dsp: f N), 0 without it."""
        r = self.cmd("fsk dsp", "fsk dsp")
        m = re.search(r" f (\d+)", r)
        return int(m.group(1)) if (m and "ERR" not in r) else 0

    def dsp_upload(self, table, tau_ms=0, per_line=128):
        """Load a table into the DSP (every symbol one period): 4-bit
        symbols, or 8-bit ones (feature 2) for more than 16 tones."""
        t = table.expanded()
        bits = 8 if max(t.tones) > 15 else 4
        if max(t.tones) > 127:
            raise ValueError(f"{t.mode}: the DSP takes 128 levels at most")
        if bits == 8 and self.dsp_feature() < 2:
            raise ValueError(f"{t.mode}: {max(t.tones) + 1} tones need the DSP's FSK feature 2 "
                             "(id5100-dsp digimodes after 7bb1c85); this DSP takes 16")
        period_ns = t.unit_ns or t.unit_us * 1000
        # The DSP ramps within a symbol (a longer ramp is clamped to the
        # period there); the main refuses ramp > period, so send the clamp
        ramp_ns = min(int(round(t.ramp_ms * 1e6)), period_ns)
        self.check(f"fsk dload {t.mode[:7]} {period_ns} {ramp_ns} {len(t.tones)} {int(tau_ms)}"
                   + (" 8" if bits == 8 else ""))
        if bits == 8:
            digits = "".join(f"{x:02X}" for x in t.tones)
            packed = bytes(t.tones)
        else:
            digits = "".join(f"{x:X}" for x in t.tones)
            packed = bytes(int(digits[i:i + 2].ljust(2, "0"), 16)
                           for i in range(0, len(digits), 2))
        for i in range(0, len(digits), per_line):
            self.check(f"fsk dsym {digits[i:i + per_line]}")
        r = self.check("fsk dsum")
        want = crc16_ccitt_false(packed)
        m = re.search(r"(\d+)/(\d+) ([0-9A-F]{4}) dsp (\d+) ([0-9A-F]{4})", r)
        if not m or int(m.group(3), 16) != want or int(m.group(5), 16) != want:
            raise RuntimeError(f"DSP upload check failed: {r} (want {len(digits)} {want:04X})")
        self._dsp_table = t
        return t

    def dsp_go(self, carrier_hz, refc, levels_mhz, delay_ms, repeat=1, per_line=14):
        # Within the console's 160 characters: "@N" continues from level N
        lv = [str(int(v)) for v in levels_mhz]
        for i in range(0, len(lv), per_line):
            self.check("fsk dlev " + (f"@{i} " if i else "") + " ".join(lv[i:i + per_line]),
                       "fsk dlev")
        r = self.cmd(f"fsk dgo {carrier_hz} {refc} {delay_ms} {repeat}", "fsk dgo")
        if "ERR" in r:
            raise RuntimeError(f"fsk dgo: {r}")
        return int(r.split()[-1])

    def dsp_release(self):
        self.cmd("fsk drel", "fsk drel")

    # ---- FskRadio -----------------------------------------------------------

    def play(self, table, carrier_hz, offset_hz, delay_ms=0, lever="slow"):
        band = band_of(carrier_hz)
        c = self.cal.get(band, {})
        if lever == "slow":
            self.upload(table)
            return self.go(carrier_hz, offset_hz, delay_ms)
        self.dsp_upload(table, c.get("dsp_tau_ms") or 0)
        refc, levels = self.dsp_plan(table, offset_hz, c.get("k_mhz") or 0, c.get("dsp_mhz"))
        return self.dsp_go(carrier_hz, refc, levels, delay_ms, max(1, table.repeat))

    def wait_end(self, timeout_s):
        for line in self.lines(timeout_s):
            if line.startswith("FSK END"):
                w = line.split()
                m = re.search(r"sym (\d+)", line)
                ms = re.search(r"ms (\d+)", line)
                return PlayResult(line, ok=(w[2] == "done"), reason=w[2],
                                  symbols=int(m.group(1)) if m else 0,
                                  ms=int(ms.group(1)) if ms else 0)
        raise TimeoutError("no FSK END")

    def stop(self):
        """Stop a run with a lone CR (the byte and its line are dropped)."""
        self._w("\r")

    def cal_key(self, freq_hz, lever="slow"):
        if lever != "slow":
            raise ValueError("the DSP lever is calibrated with a table (fsk dgo)")
        self.check(f"fsk cal {freq_hz}")

    def cal_set(self, coarse=None, fine=None):
        if coarse is not None:
            self.check(f"fsk trim {int(coarse)}")
        if fine is not None:
            self.check(f"fsk da {int(fine)}")

    def cal_unkey(self):
        self.check("fsk stop")
        return self.wait_end(3)

    def rx_stream(self, band, seconds, path="dsp", decim=48, until=None):
        """Stream the band's discriminator: (rate, samples) with NaN where
        lines were lost. path "dsp" (fsk drx) or "an" (fsk rx, 250 S/s,
        unsigned units of 16 A/D readings)."""
        import numpy as np
        if path == "dsp":
            r = self.check(f"fsk drx {band} {decim}", "fsk drx")
            rate = int(r.split()[-1])
            pat = re.compile(r"D ([0-9A-F]{4}) ([0-9A-F]{100})")
            signed = True
        else:
            self.check(f"fsk rx {band}", "fsk rx")
            rate = 250
            pat = re.compile(r"R ([0-9A-F]{4}) ([0-9A-F]{100})")
            signed = False
        got = {}
        end = until or (time.time() + seconds)
        for line in self.lines(1.0):
            m = pat.fullmatch(line)
            if m:
                v = [int(m.group(2)[i:i + 4], 16) for i in range(0, 100, 4)]
                if signed:
                    v = [x - 0x10000 if x >= 0x8000 else x for x in v]
                got[int(m.group(1), 16)] = v
            if time.time() > end:
                break
        self.stop()
        self.wait_end(3)
        if not got:
            return rate, np.zeros(0)
        x = np.full((max(got) + 1) * DRX_LINE, np.nan)
        for n, v in got.items():
            x[n * DRX_LINE:(n + 1) * DRX_LINE] = v
        return rate, x

    def plan_slow(self, table, target_hz):
        """Carrier grid point and tone 0's offset for the REFC path."""
        band = band_of(target_hz)
        c = self.cal.get(band, {})
        if not c.get("k_mhz"):
            raise RuntimeError("no REFC calibration for this band: run id5100_fsk_cal.py")
        return best_offset(table, target_hz, c["k_mhz"], self.centre(band), GRID_HZ)

    def plan_fast(self, table, target_hz):
        """Carrier grid point and tone 0's offset for the DSP path: the grid
        point nearest the table's mean frequency (REFC then moves less)."""
        offs = table.offsets_mhz()
        sym = table.expanded().tones
        mean = target_hz + sum(offs[t] for t in sym) / len(sym) / 1000.0
        g = int(round(mean / GRID_HZ)) * GRID_HZ
        return g, int(round(target_hz - g))
