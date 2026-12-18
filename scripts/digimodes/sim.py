# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""A simulated bench: an ID-5100's FSK console and a HackRF hearing it, for
--dry-run and the tests. No hardware, no serial port.

The radio answers the console's fsk commands as the firmware does (fsk.h)
and keeps a log of what moves its carrier; the HackRF stand-in turns that
log into the 120 kHz complex baseband HackrfStream gives, through a model
of each lever:

- REFC: k Hz per count through a first-order low-pass (settling);
- DA0: Hz per count through a first-order high-pass (its coupling);
- the DSP's TX DAC: Hz per count through the DV path's high-pass;
- the HackRF's own frequency error, and noise.

Time is virtual: SimClock.sleep() returns at once, and the console's reads
move the clock on while nothing happens, so a whole calibration runs in a
few seconds. The model's values are made up (SimUnit's defaults): nothing
here is a measurement.
"""
import re
from dataclasses import dataclass, field

import numpy as np

from .core import STAGE1_RATE, crc16_ccitt_false


class SimClock:
    """Virtual time, seconds."""

    def __init__(self, t0=1.0e9):
        self.t = t0

    def now(self):
        return self.t

    def sleep(self, s):
        self.t += max(0.0, s)


@dataclass
class SimUnit:
    """The truth a dry run should recover, after the bench (2026-12-18, unit
    82F06804; id5100_fsk_cal.py --reanalyse of its captures):

    - band A (2 m) REFC: 14.4 Hz/count static, 7 % at once and the rest
      through tau 0.33 s (the VCON node on C1002 || C1006 2 uF via R780 10k);
    - band B (70 cm) REFC: about 43 Hz/count at once (12 pF on X201's VCON,
      C1018), then a slower part (here 30 Hz/count, tau 2 s: the bench's
      key-ups could not pin it down);
    - the carrier warming while keyed; DA0 8.4 Hz/count, tau 0.28 s; the
      DSP's TX DAC -47 mHz/count through the DV path's 0.32 s coupling."""
    unit: str = "5EED5EED"
    k_hz: dict = field(default_factory=lambda: {"a": 14.4, "b": 73.0})   # static, per count
    refc_fast: dict = field(default_factory=lambda: {"a": 0.07, "b": 0.59})  # at once
    refc_tau_s: dict = field(default_factory=lambda: {"a": 0.334, "b": 2.0})
    centre: dict = field(default_factory=lambda: {"a": 117, "b": 127})   # stock trims
    da_hz: float = 8.4            # per DA0 count
    da_tau_s: float = 0.28
    dsp_hz: float = -0.047        # per TX DAC count
    dsp_tau_s: float = 0.32       # the DV path's coupling
    hackrf_err_hz: float = 183.0  # the HackRF's own offset at the carrier
    warmup_hz: float = 40.0       # the carrier's rise over a key-up
    warmup_tau_s: float = 0.8
    key_latency_s: float = 0.08   # the reply to the carrier
    write_latency_s: float = 0.006  # a console command to its SUB write
    snr_db: float = 45.0
    dsp: bool = True              # the id5100-dsp firmware with its FSK feature
    dsp_feature: int = 2          # its level: 2 = 128 levels, 8-bit symbols, long plays


class SimConsole:
    """A serial port with the ID-5100 main's fsk console behind it."""

    def __init__(self, clock, unit=None):
        self.clock = clock
        self.u = unit or SimUnit()
        self.out = b""
        self.inb = b""
        self.max_s = 30
        self.keyed_until = None     # virtual time the key-up ends
        self.end_line = None
        self.key_band = None
        self.events = []            # (t, what, value): key, unkey, trim, da, dsp
        self.par = {b: {"k": 0, "c": -1, "d": 0, "t": 0, "g": -1, "h": 0, "v": -1}
                    for b in "ab"}
        self.dsp = {"table": [], "want": 0, "period_ns": 0, "levels": [], "held": False,
                    "loaded": 0, "crc": 0xFFFF}
        self.commands = []

    # serial-like
    def write(self, data):
        self.inb += data
        while b"\r" in self.inb:
            line, self.inb = self.inb.split(b"\r", 1)
            line = line.decode().strip()
            if line:
                self.commands.append(line)
                self.out += (self.reply(line) + "\r\n").encode()
            elif self.keyed_until is not None:
                self._end("byte")

    def read(self, n):
        self._tick()
        if not self.out:
            self.clock.sleep(0.01)  # nothing to say: time passes
            self._tick()
            return b""
        d, self.out = self.out[:n], self.out[n:]
        return d

    @property
    def in_waiting(self):
        return len(self.out)

    def close(self):
        pass

    # the radio
    def _tick(self):
        if self.keyed_until is not None and self.clock.now() >= self.keyed_until:
            self._end(self.end_line or "timeout")

    def _end(self, why):
        t = self.clock.now()
        self.events.append((t, "unkey", None))
        self.keyed_until = None
        self.end_line = None
        self.out += f"FSK END {why} sym 0/0 ms 0 late 0\r\n".encode()

    def _key(self, hz, until):
        self.key_band = "a" if hz < 400000000 else "b"
        # The carrier comes up after the reply: the PLL's lock
        self.events.append((self.clock.now() + self.u.key_latency_s, "key", hz))
        self.keyed_until = until

    def _centre(self, b):
        c = self.par[b]["c"]
        return self.u.centre[b] if c < 0 else c

    def reply(self, line):
        w = line.split()
        t = self.clock.now()
        if w[0] != "fsk":
            return "?"
        if len(w) == 1:
            return "fsk idle - sym 0/0"
        c = w[1]
        if c == "id":
            return f"fsk id {self.u.unit} cal factory"
        if c == "par":
            bands = [w[2]] if len(w) > 2 else ["a", "b"]
            if len(w) > 4:
                self.par[w[2]][w[3]] = int(w[4])
            p = self.par[bands[0]]
            return (f"fsk par {bands[0]} k {p['k']} c {self._centre(bands[0])} d {p['d']} "
                    f"t {p['t']} g {p['g']} h {p['h']} v {p['v']}")
        if c == "max":
            self.max_s = int(w[2])
            return "fsk max ok"
        if c == "cal":
            hz = int(w[2])
            if self.keyed_until is not None:
                return "fsk ERR busy"
            if not (144000000 <= hz <= 148000000 or 420000000 <= hz <= 450000000):
                return "fsk ERR band"
            self._key(hz, t + self.max_s)
            self.events.append((t, "trim", self._centre(self.key_band)))
            self.events.append((t, "da", 0))
            return "fsk cal ok"
        if c in ("trim", "da"):
            if self.keyed_until is None:
                return "fsk ERR notcal"
            self.events.append((t + self.u.write_latency_s, c, int(w[2])))
            return f"fsk {c} ok"
        if c == "stop":
            if self.keyed_until is not None:
                self.end_line = "stop"
                self.keyed_until = t
            return "fsk stop ok"
        if c == "dsp":
            if not self.u.dsp:
                return "fsk ERR nodsp"
            d = self.dsp
            return (f"fsk dsp idle f {self.u.dsp_feature} rate 48000 loaded {d['loaded']} "
                    f"crc {d['crc']:04X} "
                    f"cap 16384 end none played 0 lv {len(d['levels'])} rx 0 drops 0 "
                    f"clamps 0 und 0{' held' if d['held'] else ''}")
        if c == "dload":
            if not self.u.dsp:
                return "fsk ERR nodsp"
            bits = int(w[7]) if len(w) > 7 else 4
            if bits == 8 and self.u.dsp_feature < 2:
                return "fsk ERR dspold"
            self.dsp.update(table=[], want=int(w[5]), period_ns=int(w[3]), held=True,
                            loaded=0, crc=0xFFFF, bits=bits)
            return "fsk dload ok"
        if c == "dsym":
            if self.dsp.get("bits", 4) == 8:
                self.dsp["table"] += [int(w[2][i:i + 2], 16) for i in range(0, len(w[2]), 2)]
            else:
                self.dsp["table"] += [int(x, 16) for x in w[2]]
            if len(self.dsp["table"]) > self.dsp["want"]:
                return "fsk ERR full"
            return f"fsk dsym ok {len(self.dsp['table'])}"
        if c == "dsum":
            tb = self.dsp["table"]
            if self.dsp.get("bits", 4) == 8:
                packed = bytes(tb)
            else:
                digits = "".join(f"{x:X}" for x in tb)
                packed = bytes(int(digits[i:i + 2].ljust(2, "0"), 16)
                               for i in range(0, len(digits), 2))
            crc = crc16_ccitt_false(packed)
            self.dsp.update(loaded=len(tb), crc=crc)
            return f"fsk dsum ok {len(tb)}/{self.dsp['want']} {crc:04X} dsp {len(tb)} {crc:04X}"
        if c == "dlev":
            vals = w[2:]
            first = 0
            if vals and vals[0].startswith("@"):
                first = int(vals[0][1:])
                vals = vals[1:]
            if first == 0:
                self.dsp["levels"] = []
            if first != len(self.dsp["levels"]):
                return "fsk ERR inval"
            self.dsp["levels"] += [int(x) for x in vals]
            return f"fsk dlev ok {len(self.dsp['levels'])}"
        if c == "dgo":
            hz, refc = int(w[2]), int(w[3])
            delay = int(w[4]) / 1000 if len(w) > 4 else 0.0
            rep = int(w[5]) if len(w) > 5 else 1
            b = "a" if hz < 400000000 else "b"
            h = self.par[b]["h"]
            if not h:
                return "fsk ERR nocal"
            dur = len(self.dsp["table"]) * rep * self.dsp["period_ns"] / 1e9
            if delay + dur + 0.02 > self.max_s:
                return "fsk ERR toolong"
            start = t + max(delay, 0.02)
            self._key(hz, start + dur)
            self.end_line = "done"
            self.events.append((t, "trim", self._centre(b) + refc))
            # Each symbol's DAC value at its time
            per = self.dsp["period_ns"] / 1e9
            k = 0
            for _ in range(rep):
                for s in self.dsp["table"]:
                    dac = round(self.dsp["levels"][s] / h)
                    self.events.append((start + k * per, "dsp", dac))
                    k += 1
            self.events.append((start + k * per, "dsp", 0))
            return f"fsk dgo ok {int(dur * 1000)}"
        if c == "drel":
            self.dsp["held"] = False
            return "fsk drel ok"
        return "fsk ERR inval"


class SimHackrf:
    """HackrfStream's interface over a SimConsole's carrier log."""

    def __init__(self, console, signal_hz, lna=0, vga=0, amp=False, seed=1):
        self.c = console
        self.signal_hz = signal_hz
        self.t0 = console.clock.now()
        self.rng = np.random.default_rng(seed)
        self.lna, self.vga = lna, vga

    def clip_fraction(self):
        return 0.0

    def _levels(self, t, what):
        """A lever's raw value over time (the last event's, else 0)."""
        ev = [(et, v) for et, w, v in self.c.events if w == what]
        out = np.zeros(len(t))
        for et, v in ev:
            out[t >= et] = v
        return out

    @staticmethod
    def _filter(x, fs, tau, high):
        """First-order low- or high-pass, in the frequency domain."""
        n = len(x)
        m = 1 << int(np.ceil(np.log2(2 * n)))
        pad = np.concatenate([x, np.full(m - n, x[-1] if not high else 0.0)])
        f = np.fft.rfftfreq(m, 1 / fs)
        s = 1j * 2 * np.pi * f * tau
        h = s / (1 + s) if high else 1 / (1 + s)
        return np.fft.irfft(np.fft.rfft(pad) * h, m)[:n]

    def samples(self):
        u = self.c.u
        fs = STAGE1_RATE
        t1 = self.c.clock.now()
        n = int((t1 - self.t0) * fs)
        if n <= 0:
            return np.zeros(0, dtype=np.complex64), None
        t = self.t0 + np.arange(n) / fs
        b = "a" if self.signal_hz < 400000000 else "b"
        keyed = np.zeros(n, dtype=bool)
        warm = np.zeros(n)
        on = None
        spans = []
        for et, w, v in self.c.events:
            if w == "key":
                on = et
            elif w == "unkey" and on is not None:
                spans.append((on, et))
                on = None
        if on is not None:
            spans.append((on, t[-1] + 1))
        for a, e in spans:
            sel = (t >= a) & (t < e)
            keyed[sel] = True
            # The TCXO / PA warming up: the carrier rises while keyed
            warm[sel] = u.warmup_hz * (1 - np.exp(-(t[sel] - a) / u.warmup_tau_s))
        refc = self._levels(t, "trim")
        refc[refc == 0] = u.centre[b]
        cnt = refc - u.centre[b]
        f = u.k_hz[b] * (u.refc_fast[b] * cnt
                         + (1 - u.refc_fast[b]) * self._filter(cnt, fs, u.refc_tau_s[b], False))
        f += self._filter(u.da_hz * self._levels(t, "da"), fs, u.da_tau_s, high=True)
        f += self._filter(u.dsp_hz * self._levels(t, "dsp"), fs, u.dsp_tau_s, high=True)
        f += u.hackrf_err_hz + warm
        ph = 2 * np.pi * np.cumsum(f) / fs
        x = keyed * 0.5 * np.exp(1j * ph)
        sigma = 0.5 * 10 ** (-u.snr_db / 20) * np.sqrt(fs / 2 / 1000) / np.sqrt(2)
        x = x + sigma * (self.rng.standard_normal(n) + 1j * self.rng.standard_normal(n))
        return x.astype(np.complex64), self.t0

    def close(self):
        pass


def parse_par(line):
    """{key: int} from an "fsk par" line."""
    return {k: int(v) for k, v in re.findall(r" ([a-z]) (-?\d+)", line)}
