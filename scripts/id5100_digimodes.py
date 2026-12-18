# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""ID-5100 direct-carrier FSK: the host side.

Shared by id5100_digi.py (drives the radio's console), id5100_fsk_cal.py
(calibrates the levers with a HackRF) and id5100_hackrf.py (captures,
demodulates and decodes with a HackRF, or generates signals for the radio
to receive):

- encoders: FT8, Q65 and JT65 through WSJT-X's own ft8code / q65code /
  jt65code; RTTY (ITA2 Baudot) and QRSS / DFCW (Morse) here;
- the table the radio plays (tone, units) and the REFC mapping its
  firmware applies (a mirror of platform/drivers/baseband/Id5100Fsk.cpp);
- the console protocol (fsk ... commands, see fsk.h);
- DSP: FSK IQ synthesis, HackRF capture, USB demodulation to 12 kHz WAV,
  carrier and frequency-trace measurement, jt9 decoding, RTTY and Morse
  decoders.

Needs numpy; the console needs pyserial:
  uv run --with pyserial --with numpy scripts/id5100_digi.py ...
"""
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import wave
from dataclasses import dataclass

import numpy as np

# ---- modes -----------------------------------------------------------------

AUDIO_RATE = 12000                      # WSJT-X's sample rate

# JT65's pseudo-random sync vector (WSJT-X gen65 / setup65, 126 symbols,
# 63 sync): 1 = sync tone, 0 = the next data symbol
JT65_SYNC = [int(c) for c in (
    "10011000111111010100"
    "01011001000111001111"
    "01101111000110101011"
    "00110101010010000001"
    "10000000110100101101"
    "01010011001001000011"
    "111111")]
assert len(JT65_SYNC) == 126 and sum(JT65_SYNC) == 63

# Q65 symbol length (samples at 12 kHz) by T/R period, WSJT-X q65 modes
Q65_NSPS = {15: 1800, 30: 3600, 60: 7200, 120: 16000, 300: 41472}


@dataclass
class Table:
    """What the radio plays: tones and durations, and how to read them."""
    mode: str
    tones: list                 # tone index per symbol
    units: list                 # duration per symbol, in unit_us
    unit_us: int                # time unit, us
    spacing_mhz: int            # tone spacing, mHz
    ramp_ms: int = 0            # transition time
    period_s: float = 0.0       # T/R period for the UTC schedule, 0 = none
    start_s: float = 0.0        # start within the period
    message: str = ""
    audio_hz: float = 1500.0    # where tone 0 sits in a USB receiver

    def merged(self):
        """Consecutive equal tones merged, units capped at 255."""
        tones, units = [], []
        for t, u in zip(self.tones, self.units):
            if tones and tones[-1] == t and units[-1] + u <= 255:
                units[-1] += u
            else:
                tones.append(t)
                units.append(u)
        return Table(**{**self.__dict__, "tones": tones, "units": units})

    def duration_s(self):
        return sum(self.units) * self.unit_us / 1e6

    def symbol_bytes(self):
        return bytes(b for t, u in zip(self.tones, self.units) for b in (t, u))

    def crc(self):
        return crc16_ccitt_false(self.symbol_bytes())

    def freq_trace(self, rate, ramp=True):
        """Tone offset from tone 0 (Hz) at `rate` samples per second, with the
        firmware's linear transitions (Id5100Fsk.cpp update())."""
        n = int(round(self.duration_s() * rate))
        f = np.zeros(n)
        t0 = 0.0
        prev = None
        sp = self.spacing_mhz / 1000.0
        ramp_s = (self.ramp_ms / 1000.0) if ramp else 0.0
        for tone, u in zip(self.tones, self.units):
            d = u * self.unit_us / 1e6
            a, b = int(round(t0 * rate)), int(round((t0 + d) * rate))
            f[a:b] = tone * sp
            if prev is not None and ramp_s > 0:
                r = min(b, a + int(round(ramp_s * rate)))
                if r > a:
                    f[a:r] = prev * sp + (tone - prev) * sp * (np.arange(r - a) / (r - a))
            prev = tone
            t0 += d
        return f


def crc16_ccitt_false(data):
    """CRC-16/CCITT-FALSE, as the firmware's crc_ccittFalse()."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def wsjtx_tool(name):
    """A WSJT-X command-line tool: $WSJTX_BIN, /usr/local/bin, the app, PATH."""
    dirs = [os.environ.get("WSJTX_BIN", ""), "/usr/local/bin",
            "/Applications/wsjtx.app/Contents/MacOS", "/usr/bin"]
    for d in dirs:
        p = os.path.join(d, name) if d else ""
        if p and os.access(p, os.X_OK):
            return p
    p = shutil.which(name)
    if not p:
        raise FileNotFoundError(f"WSJT-X's {name} not found (set WSJTX_BIN)")
    return p


def _run(tool, *args):
    with tempfile.TemporaryDirectory() as d:
        return subprocess.run([wsjtx_tool(tool), *args], cwd=d, capture_output=True,
                              text=True, timeout=60).stdout


def ft8_tones(message):
    """79 FT8 tones from WSJT-X's ft8code."""
    out = _run("ft8code", message)
    lines = out.splitlines()
    for i, l in enumerate(lines):
        if l.startswith("Channel symbols"):
            for m in lines[i + 1:i + 4]:
                digits = m.replace(" ", "")
                if digits.isdigit() and len(digits) == 79:
                    return [int(c) for c in digits]
    raise ValueError(f"ft8code gave no tones for {message!r}:\n{out}")


def _ints_after(out, header, n):
    lines = out.splitlines()
    for i, l in enumerate(lines):
        if l.strip().startswith(header):
            vals = []
            for m in lines[i + 1:]:
                if not m.strip() and vals:
                    break
                vals += [int(x) for x in m.split() if x.lstrip("-").isdigit()]
                if len(vals) >= n:
                    return vals[:n]
    raise ValueError(f"no {header!r} ({n} values) in:\n{out}")


def q65_tones(message):
    """85 Q65 tones (0 = sync) from WSJT-X's q65code."""
    return _ints_after(_run("q65code", message), "Channel symbols", 85)


def jt65_tones(message):
    """126 JT65 tones: the sync vector with jt65code's 63 data symbols + 2."""
    data = _ints_after(_run("jt65code", message), "Information-carrying channel symbols", 63)
    it = iter(data)
    return [0 if s else next(it) + 2 for s in JT65_SYNC]


def ft8_table(message, ramp_ms=20, audio_hz=1500.0):
    return Table("ft8", ft8_tones(message), [1] * 79, 160000, 6250, ramp_ms,
                 15.0, 0.5, message, audio_hz)


def q65_table(message, period=30, submode="A", ramp_ms=20, audio_hz=1500.0):
    nsps = Q65_NSPS[period]
    unit_us = round(nsps / AUDIO_RATE * 1e6)
    spacing = round(AUDIO_RATE / nsps * 1000 * (1 << "ABCDE".index(submode)))
    return Table("q65", q65_tones(message), [1] * 85, unit_us, spacing, ramp_ms,
                 float(period), 0.5, message, audio_hz)


def jt65_table(message, submode="B", ramp_ms=20, audio_hz=1270.0):
    spacing = round(11025 / 4096 * 1000 * {"A": 1, "B": 2, "C": 4}[submode])
    return Table("jt65", jt65_tones(message), [1] * 126, round(4096 / 11025 * 1e6),
                 spacing, ramp_ms, 60.0, 1.0, message, audio_hz)


# ITA2 (Baudot) letters and figures, bit 0 sent first; US TTY figures
ITA2_LTRS = {"\0": 0x00, "E": 0x01, "\n": 0x02, "A": 0x03, " ": 0x04, "S": 0x05, "I": 0x06,
             "U": 0x07, "\r": 0x08, "D": 0x09, "R": 0x0A, "J": 0x0B, "N": 0x0C, "F": 0x0D,
             "C": 0x0E, "K": 0x0F, "T": 0x10, "Z": 0x11, "L": 0x12, "W": 0x13, "H": 0x14,
             "Y": 0x15, "P": 0x16, "Q": 0x17, "O": 0x18, "B": 0x19, "G": 0x1A, "M": 0x1C,
             "X": 0x1D, "V": 0x1E}
ITA2_FIGS = {"3": 0x01, "-": 0x03, "'": 0x05, "8": 0x06, "7": 0x07, "$": 0x09, "4": 0x0A,
             ",": 0x0C, "!": 0x0D, ":": 0x0E, "(": 0x0F, "5": 0x10, '"': 0x11, ")": 0x12,
             "2": 0x13, "#": 0x14, "6": 0x15, "0": 0x16, "1": 0x17, "9": 0x18, "?": 0x19,
             "&": 0x1A, ".": 0x1C, "/": 0x1D, ";": 0x1E}
FIGS, LTRS = 0x1B, 0x1F
ITA2_LTRS_REV = {v: k for k, v in ITA2_LTRS.items()}
ITA2_FIGS_REV = {v: k for k, v in ITA2_FIGS.items()}
for _c in (" ", "\r", "\n"):
    ITA2_FIGS_REV[ITA2_LTRS[_c]] = _c


def baudot_codes(text):
    """Text to ITA2 codes with LTRS/FIGS shifts; unknown characters dropped."""
    codes, figs = [LTRS, LTRS], False
    for ch in text.upper():
        if ch in (" ", "\r", "\n"):
            codes.append(ITA2_LTRS[ch])
        elif ch in ITA2_LTRS:
            if figs:
                codes.append(LTRS)
                figs = False
            codes.append(ITA2_LTRS[ch])
        elif ch in ITA2_FIGS:
            if not figs:
                codes.append(FIGS)
                figs = True
            codes.append(ITA2_FIGS[ch])
    return codes


def rtty_table(text, baud=45.45, shift_hz=170, stop_bits=1.5, idle_s=0.3, ramp_ms=2,
               audio_hz=1000.0):
    """RTTY F1B: half-bit units; tone 0 = space (lower), tone 1 = mark (shift
    above, as amateur FSK has mark the higher RF frequency); mark idle
    around the text."""
    unit_us = round(1e6 / baud / 2)
    tones, units = [1], [max(1, round(idle_s * 1e6 / unit_us))]
    for code in baudot_codes(text):
        tones.append(0)
        units.append(2)
        for i in range(5):
            tones.append((code >> i) & 1)
            units.append(2)
        tones.append(1)
        units.append(round(stop_bits * 2))
    tones.append(1)
    units.append(max(1, round(idle_s * 1e6 / unit_us)))
    return Table("rtty", tones, units, unit_us, round(shift_hz * 1000), ramp_ms,
                 0.0, 0.0, text, audio_hz).merged()


MORSE = {"A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "E": ".", "F": "..-.", "G": "--.",
         "H": "....", "I": "..", "J": ".---", "K": "-.-", "L": ".-..", "M": "--", "N": "-.",
         "O": "---", "P": ".--.", "Q": "--.-", "R": ".-.", "S": "...", "T": "-", "U": "..-",
         "V": "...-", "W": ".--", "X": "-..-", "Y": "-.--", "Z": "--..", "0": "-----",
         "1": ".----", "2": "..---", "3": "...--", "4": "....-", "5": ".....", "6": "-....",
         "7": "--...", "8": "---..", "9": "----.", "/": "-..-.", "?": "..--..", "=": "-...-"}
MORSE_REV = {v: k for k, v in MORSE.items()}


def qrss_table(text, dit_s=3.0, shift_hz=5.0, dual=False, ramp_ms=50, audio_hz=1000.0):
    """QRSS as FSCW (key down = tone 1, `shift_hz` above the key-up tone 0),
    or DFCW (`dual`): dots on tone 1, dashes on tone 2, each one unit, the
    gaps on tone 0. The carrier never goes off: the APC is not keyed."""
    tones, units = [0], [2]
    for wi, word in enumerate(text.upper().split()):
        if wi:
            tones.append(0)
            units.append(7 if not dual else 5)
        for ci, ch in enumerate(word):
            if ci:
                tones.append(0)
                units.append(3 if not dual else 2)
            for ei, el in enumerate(MORSE.get(ch, "")):
                if ei:
                    tones.append(0)
                    units.append(1)
                if dual:
                    tones.append(1 if el == "." else 2)
                    units.append(1)
                else:
                    tones.append(1)
                    units.append(1 if el == "." else 3)
    tones.append(0)
    units.append(2)
    return Table("dfcw" if dual else "qrss", tones, units, round(dit_s * 1e6),
                 round(shift_hz * 1000), ramp_ms, 0.0, 0.0, text, audio_hz).merged()


def make_table(mode, message, **kw):
    """A table by mode name: ft8, q65[-period][submode] (q65-30a), jt65[a|b|c],
    rtty, qrss, dfcw."""
    m = mode.lower()
    if m == "ft8":
        return ft8_table(message, **kw)
    if m.startswith("q65"):
        mm = re.fullmatch(r"q65(?:-(\d+))?([a-e])?", m)
        if not mm:
            raise ValueError(f"bad Q65 mode {mode}")
        return q65_table(message, int(mm.group(1) or 30), (mm.group(2) or "a").upper(), **kw)
    if m.startswith("jt65"):
        return jt65_table(message, (m[4:] or "b").upper(), **kw)
    if m == "rtty":
        return rtty_table(message, **kw)
    if m in ("qrss", "dfcw"):
        return qrss_table(message, dual=(m == "dfcw"), **kw)
    raise ValueError(f"unknown mode {mode}")


# ---- the firmware's lever mapping (Id5100Fsk.cpp) ----------------------------

def div_round(a, b):
    """Divide, rounding half away from zero (Id5100Fsk.cpp divRound())."""
    q = abs(a) // abs(b)
    r = abs(a) - q * abs(b)
    if 2 * r >= abs(b):
        q += 1
    return q if (a < 0) == (b < 0) else -q


def refc_for(offset_mhz, k_mhz):
    """REFC counts from the centre for an offset, nearest (no DA0)."""
    return div_round(int(offset_mhz), int(k_mhz))


def refc_range_ok(table, offset_hz, k_mhz, centre):
    """The firmware's -ERANGE check, for the host to pick an offset first."""
    lo = offset_hz * 1000 + min(table.tones) * table.spacing_mhz
    hi = offset_hz * 1000 + max(table.tones) * table.spacing_mhz
    a, b = sorted((refc_for(lo, k_mhz), refc_for(hi, k_mhz)))
    return centre + a >= 0 and centre + b <= 255


def radio_freq_trace(table, offset_hz, k_mhz, rate):
    """The carrier offset (Hz) the radio produces over time with REFC alone:
    each tone rounded to a REFC count, the ramp walked count by count."""
    n = int(round(table.duration_s() * rate))
    out = np.zeros(n)
    t0, prev = 0.0, None
    k = k_mhz / 1000.0
    for tone, u in zip(table.tones, table.units):
        d = u * table.unit_us / 1e6
        a, b = int(round(t0 * rate)), int(round((t0 + d) * rate))
        c = refc_for(offset_hz * 1000 + tone * table.spacing_mhz, k_mhz)
        out[a:b] = c * k
        if prev is not None and table.ramp_ms > 0:
            r = min(b, a + int(round(table.ramp_ms / 1000 * rate)))
            if r > a:
                steps = np.array([prev + div_round((c - prev) * i, r - a) for i in range(r - a)])
                out[a:r] = steps * k
        prev = c
        t0 += d
    return out


def best_offset(table, target_hz, k_mhz, centre, grid=5000):
    """The PLL grid point and the REFC offset that put tone 0 nearest
    `target_hz`, within REFC's range; (carrier_hz, offset_hz)."""
    best = None
    for g in (math.floor(target_hz / grid) * grid + d * grid for d in (-1, 0, 1, 2)):
        off = int(round(target_hz - g))
        if refc_range_ok(table, off, k_mhz, centre):
            if best is None or abs(off) < abs(best[1]):
                best = (g, off)
    if best is None:
        raise ValueError("no PLL grid point puts that within REFC's range: "
                         "move the audio frequency or the dial")
    return best


# ---- the radio's console ---------------------------------------------------

class Radio:
    """The ID-5100 main's [DATA] console (38400 8N1), the fsk commands."""

    def __init__(self, port, log=None):
        import serial  # pyserial, only needed here
        # A device, or socket://host:port (the QEMU main's console)
        self.s = serial.serial_for_url(port, baudrate=38400, timeout=0.1)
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
            d = self.s.read(4096)
            if d:
                self.buf += d
                end = time.time() + timeout
            while b"\n" in self.buf:
                l, self.buf = self.buf.split(b"\n", 1)
                l = l.decode(errors="replace").strip()
                if self.log:
                    self.log.write(f"<< {l}\n")
                if l:
                    yield l

    def cmd(self, line, want="fsk ", timeout=2.0):
        """Send a command, return the first reply line starting with `want`."""
        self._w(line + "\r")
        end = time.time() + timeout
        for l in self.lines(0.3):
            if l.startswith(want) or l.startswith("fsk ERR") or l == "?":
                return l
            if time.time() > end:
                break
        for l in self.lines(timeout):
            if l.startswith(want) or l.startswith("fsk ERR") or l == "?":
                return l
        raise TimeoutError(f"no reply to {line!r}")

    def check(self, line, want="fsk "):
        r = self.cmd(line, want)
        if "ERR" in r or r == "?":
            raise RuntimeError(f"{line!r}: {r}")
        return r

    def set_params(self, band, cal):
        """Send a band's calibration (a dict from the cal JSON)."""
        for key, name in (("k", "k_mhz"), ("c", "centre"), ("d", "da_mhz"), ("t", "tau_ms"),
                          ("g", "deviation")):
            if name in cal and cal[name] is not None:
                self.check(f"fsk par {band} {key} {int(cal[name])}", "fsk par")

    def upload(self, table, per_line=32):
        self.check(f"fsk load {table.mode} {table.unit_us} {table.spacing_mhz} "
                   f"{len(table.tones)} {table.ramp_ms}")
        pairs = list(zip(table.tones, table.units))
        for i in range(0, len(pairs), per_line):
            hexs = "".join(f"{t:02X}{u:02X}" for t, u in pairs[i:i + per_line])
            self.check(f"fsk sym {hexs}")
        r = self.check("fsk sum")
        m = re.search(r"(\d+)/(\d+) ([0-9A-F]{4})", r)
        if not m or int(m.group(1)) != len(pairs) or int(m.group(3), 16) != table.crc():
            raise RuntimeError(f"upload check failed: {r} (want {len(pairs)} {table.crc():04X})")

    def go(self, carrier_hz, offset_hz, delay_ms):
        """Key and play; returns the reply. Send nothing until wait_end():
        any byte stops the table."""
        r = self.cmd(f"fsk go {carrier_hz} {offset_hz} {delay_ms}", "fsk go")
        if "ERR" in r:
            raise RuntimeError(f"fsk go: {r}")
        return int(r.split()[-1])

    def wait_end(self, timeout):
        for l in self.lines(timeout):
            if l.startswith("FSK END"):
                return l
        raise TimeoutError("no FSK END")

    def stop(self):
        """Stop a run with a lone CR (the byte and its line are dropped)."""
        self._w("\r")


def utc_next_start(period_s, start_s, lead_s):
    """Wall time of the next period start (+ start offset) at least
    `lead_s` away."""
    now = time.time()
    t = math.floor(now / period_s) * period_s + start_s
    while t - now < lead_s:
        t += period_s
    return t


# ---- DSP ---------------------------------------------------------------------

def fsk_iq(freq_hz, rate, amplitude=1.0):
    """Phase-continuous complex carrier following an instantaneous frequency
    trace (Hz, one value per sample)."""
    ph = 2 * np.pi * np.cumsum(freq_hz) / rate
    return (amplitude * np.exp(1j * ph)).astype(np.complex64)


def gfsk_trace(tones, sps, spacing_hz, bt=2.0):
    """FT8-style Gaussian-smoothed frequency trace (WSJT-X gen_ft8wave's
    gfsk_pulse), `sps` samples per symbol, in Hz above tone 0."""
    c = math.pi * math.sqrt(2 / math.log(2))
    t = (np.arange(3 * sps) - 1.5 * sps) / sps
    erf = np.vectorize(math.erf)
    pulse = 0.5 * (erf(c * bt * (t + 0.5)) - erf(c * bt * (t - 0.5)))
    n = len(tones) * sps
    f = np.zeros(n + 2 * sps)
    for i, tone in enumerate(tones):
        f[i * sps:i * sps + 3 * sps] += tone * pulse
    # The first and last half symbols held, as WSJT-X does
    f[:sps] += tones[0] * (1 - pulse[sps:2 * sps] - pulse[2 * sps:])[: sps]
    f = f[sps:sps + n]
    return f * spacing_hz


def to_int8_iq(x, scale=100.0):
    out = np.empty(2 * len(x), dtype=np.int8)
    out[0::2] = np.clip(np.round(x.real * scale), -127, 127)
    out[1::2] = np.clip(np.round(x.imag * scale), -127, 127)
    return out


def from_int8_iq(raw):
    a = np.frombuffer(raw, dtype=np.int8).astype(np.float32)
    return (a[0::2] + 1j * a[1::2]).astype(np.complex64) / 128.0


class Decimator:
    """Streaming mixer and boxcar decimator: `fs` complex in, centred on
    `shift_hz` above the input's centre, `fs / factor` out."""

    def __init__(self, fs, shift_hz, factor):
        self.fs, self.factor = fs, factor
        self.w = -2 * np.pi * shift_hz / fs
        self.n = 0
        self.rest = np.zeros(0, dtype=np.complex64)

    def feed(self, x):
        idx = np.arange(self.n, self.n + len(x), dtype=np.float64)
        self.n += len(x)
        y = x * np.exp(1j * (self.w * idx)).astype(np.complex64)
        y = np.concatenate([self.rest, y])
        m = len(y) // self.factor * self.factor
        self.rest = y[m:]
        return y[:m].reshape(-1, self.factor).mean(axis=1).astype(np.complex64)


def usb_audio(bb, fs, lo_hz=100.0, hi_hz=4000.0, out_rate=AUDIO_RATE):
    """USB demodulation of a complex baseband with the dial at 0 Hz: the
    0..4 kHz side, as real audio at `out_rate`."""
    n = len(bb)
    spec = np.fft.fft(bb)
    f = np.fft.fftfreq(n, 1 / fs)
    m = int(round(n * out_rate / fs))
    keep = np.zeros(m, dtype=np.complex128)
    sel = (f >= lo_hz) & (f <= min(hi_hz, out_rate / 2 - 1))
    bins = np.nonzero(sel)[0]
    keep[bins] = spec[bins]                     # positive bins keep their index
    z = np.fft.ifft(keep) * (m / n)
    return np.real(z)


def write_wav(path, audio, rate=AUDIO_RATE, rms=3000.0):
    a = np.asarray(audio, dtype=np.float64)
    s = np.sqrt(np.mean(a * a)) if len(a) else 0.0
    if s > 0:
        a = a * (rms / s)
    pcm = np.clip(np.round(a), -32767, 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())


def peak_freq(x, fs, lo=None, hi=None, pad=8):
    """The strongest spectral line (Hz), refined by parabolic interpolation;
    (freq, level in dB)."""
    n = len(x)
    win = np.hanning(n)
    spec = np.abs(np.fft.fft(x * win, n * pad))
    f = np.fft.fftfreq(n * pad, 1 / fs)
    sel = np.ones(len(f), dtype=bool)
    if lo is not None:
        sel &= f >= lo
    if hi is not None:
        sel &= f <= hi
    idx = np.nonzero(sel)[0]
    i = idx[np.argmax(spec[idx])]
    a, b, c = (np.log(spec[(i + d) % len(spec)] + 1e-20) for d in (-1, 0, 1))
    p = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) != 0 else 0.0
    return f[i] + p * fs / (n * pad), 20 * np.log10(spec[i] + 1e-20)


def freq_trace(bb, fs, centre_hz, bw_hz=300.0, out_rate=1000, magnitude=False):
    """Instantaneous frequency (Hz) of the signal near `centre_hz` in a
    complex baseband: shifted to 0, low-passed to +-bw, phase-differenced;
    with `magnitude`, also its envelope."""
    n = len(bb)
    t = np.arange(n) / fs
    y = bb * np.exp(-2j * np.pi * centre_hz * t)
    spec = np.fft.fft(y)
    f = np.fft.fftfreq(n, 1 / fs)
    spec[np.abs(f) > bw_hz] = 0
    m = int(round(n * out_rate / fs))
    keep = np.zeros(m, dtype=np.complex128)
    pos = np.nonzero((f >= 0) & (f <= bw_hz))[0]
    neg = np.nonzero((f < 0) & (f >= -bw_hz))[0]
    keep[pos] = spec[pos]
    keep[neg + (m - n)] = spec[neg]
    z = np.fft.ifft(keep)
    d = np.angle(z[1:] * np.conj(z[:-1])) * out_rate / (2 * np.pi)
    f = centre_hz + np.concatenate([[d[0]], d])
    return (f, np.abs(z)) if magnitude else f


def present(mag, rate, frac=0.5, hold_s=0.05):
    """Where a carrier is on: the envelope over `frac` of its 90th
    percentile, smoothed over `hold_s`."""
    k = max(1, int(hold_s * rate))
    m = np.convolve(mag, np.ones(k) / k, mode="same")
    return m > frac * np.percentile(m, 90)


def _runs(levels, n_unit, min_units):
    """Run lengths in units, runs shorter than `min_units` merged into the
    one before (a transition passing through a level)."""
    runs = []
    cur, cnt = levels[0], 0
    for v in levels:
        if v == cur:
            cnt += 1
        else:
            runs.append([cur, cnt])
            cur, cnt = v, 1
    runs.append([cur, cnt])
    merged = []
    for v, c in runs:
        if merged and (c < min_units * n_unit or merged[-1][0] == v):
            merged[-1][1] += c
        else:
            merged.append([v, c])
    # A short first run is the carrier's start, not an element
    if len(merged) > 1 and merged[0][1] < min_units * n_unit:
        merged[1][1] += merged.pop(0)[1]
    return [(v, c / n_unit) for v, c in merged]


# ---- jt9 ---------------------------------------------------------------------

JT9_LINE = re.compile(r"^(\d{4,6})\s+(-?\d+)\s+(-?[\d.]+)\s+(\d+)\s+\S\s+(.*?)\s*(q\d)?\s*$")


def jt9_decode(wav_path, mode, depth=3, rx_hz=1500, tol_hz=100, submode="A", period=None):
    """Run jt9 on a 12 kHz WAV; list of (snr, dt, freq, message)."""
    args = {"ft8": ["-8"], "q65": ["-3", "-b", submode], "jt65": ["-6", "-b", submode]}[mode]
    if period:
        args += ["-p", str(int(period))]
    args += ["-d", str(depth), "-f", str(int(rx_hz)), "-F", str(int(tol_hz))]
    if mode == "jt65":
        args += ["-L", "200", "-H", "4000"]
    with tempfile.TemporaryDirectory() as d:
        name = os.path.join(d, "000000_000000.wav")
        shutil.copy(wav_path, name)
        out = subprocess.run([wsjtx_tool("jt9"), *args, name], cwd=d, capture_output=True,
                             text=True, timeout=300).stdout
    res = []
    for l in out.splitlines():
        m = JT9_LINE.match(l.strip())
        if m and "DecodeFinished" not in l:
            # The message, without jt9's trailing flags ("? a1": a priori)
            msg = re.split(r"\s{2,}", m.group(5).strip())[0]
            res.append((int(m.group(2)), float(m.group(3)), int(m.group(4)), msg))
    return res


# ---- RTTY and Morse from a frequency trace ----------------------------------

def slice_levels(trace):
    """Two-level threshold for an FSK frequency trace: midway between the
    10th and 90th percentiles."""
    lo, hi = np.percentile(trace, [10, 90])
    return (lo + hi) / 2, hi - lo


def rtty_decode(trace, rate, baud=45.45, mark_high=True):
    """ITA2 RTTY from a frequency trace (any units): smoothed over a third of
    a bit, start bit on a mark-to-space edge, each bit the mean of its middle
    half, 1.5+ stop bits."""
    spb = rate / baud
    k = max(1, int(spb / 3))
    tr = np.convolve(trace, np.ones(k) / k, mode="same")
    thr, _ = slice_levels(tr)
    soft = (tr - thr) if mark_high else (thr - tr)                # > 0 = mark

    def bit(pos):
        a, b = int(pos - spb / 4), int(pos + spb / 4) + 1
        return soft[max(a, 0):b].mean() > 0

    out, figs, i = [], False, 1
    n = len(soft)
    while i < n - int(7.5 * spb):
        if soft[i - 1] > 0 >= soft[i]:
            mid = i + spb / 2
            if bit(mid):
                i += 1
                continue
            code = sum(1 << b for b in range(5) if bit(mid + (b + 1) * spb))
            if bit(mid + 6 * spb):
                if code == FIGS:
                    figs = True
                elif code == LTRS:
                    figs = False
                else:
                    out.append((ITA2_FIGS_REV if figs else ITA2_LTRS_REV).get(code, "_"))
                i = int(mid + 6.25 * spb)
            else:
                i += 1                          # no stop bit: not a start
        else:
            i += 1
    return "".join(c for c in out if c != "\0")


def morse_decode(trace, rate, dit_s, dual=False, on=None):
    """FSCW (two levels: key down high) or DFCW (three: gap, dot, dash) from
    a frequency trace; `on` masks where the carrier is (off = gap)."""
    if on is not None and on.any():
        idx = np.nonzero(on)[0]
        trace, on = trace[idx[0]:idx[-1] + 1], on[idx[0]:idx[-1] + 1]
    lo, hi = np.percentile(trace, [5, 95])
    if dual:
        levels = np.clip(np.round((trace - lo) / ((hi - lo) / 2)), 0, 2).astype(int)
    else:
        levels = (trace > (lo + hi) / 2).astype(int)
    if on is not None:
        levels = np.where(on, levels, 0)
    text, sym = [], ""
    for v, u in _runs(levels, dit_s * rate, 0.4):
        if v == 0:
            if u >= (4.5 if not dual else 3.5) and sym:
                text.append(MORSE_REV.get(sym, "_"))
                text.append(" ")
                sym = ""
            elif u >= (2 if not dual else 1.5) and sym:
                text.append(MORSE_REV.get(sym, "_"))
                sym = ""
        elif dual:
            sym += "." if v == 1 else "-"
        else:
            sym += "." if u < 2 else "-"
    if sym:
        text.append(MORSE_REV.get(sym, "_"))
    return "".join(text).strip()


def spectrogram_png(path, x, rate, nfft, hop, fmin, fmax, flip=True):
    """A grayscale waterfall (time across, frequency up) as PNG, numpy and
    zlib only."""
    import struct
    import zlib
    win = np.hanning(nfft)
    cols = []
    for i in range(0, len(x) - nfft, hop):
        s = np.abs(np.fft.fft(x[i:i + nfft] * win))
        f = np.fft.fftfreq(nfft, 1 / rate)
        sel = (f >= fmin) & (f <= fmax)
        order = np.argsort(f[sel])
        cols.append(20 * np.log10(s[sel][order] + 1e-12))
    img = np.array(cols).T
    if flip:
        img = img[::-1]
    top = img.max()
    img = np.clip((img - (top - 50)) / 50 * 255, 0, 255).astype(np.uint8)
    h, w = img.shape
    raw = b"".join(b"\x00" + bytes(r) for r in img)

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


# ---- HackRF ------------------------------------------------------------------

HACKRF_RATE = 2400000           # 2.4 MS/s: /20 = 120 kHz, /200 = 12 kHz
IF_OFFSET = 200000              # the HackRF tunes this far below: its DC spike stays out
STAGE1 = 20                     # 2.4 MS/s -> 120 kHz
STAGE1_RATE = HACKRF_RATE // STAGE1


class HackrfStream:
    """hackrf_transfer -r - in the background, mixed and decimated to 120 kHz
    as it arrives, each block stamped with its arrival time. The radio's
    signal at `signal_hz` lands at 0 Hz (the HackRF tunes IF_OFFSET below)."""

    def __init__(self, signal_hz, lna=16, vga=20, amp=False, ppm=0.0, extra=()):
        self.fc = int(signal_hz - IF_OFFSET)
        corr = signal_hz * ppm * 1e-6           # the HackRF's error, if known
        self.dec = Decimator(HACKRF_RATE, IF_OFFSET + corr, STAGE1)
        cmd = ["hackrf_transfer", "-r", "-", "-f", str(self.fc), "-s", str(HACKRF_RATE),
               "-l", str(lna), "-g", str(vga), "-a", "1" if amp else "0", *extra]
        self.p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  bufsize=0)
        self.blocks = []                        # (arrival time, samples at 120 kHz)
        self.lock = threading.Lock()
        self.t = threading.Thread(target=self._read, daemon=True)
        self.t.start()

    def _read(self):
        chunk = 2 * HACKRF_RATE // 20           # 50 ms
        pend = b""
        while True:
            d = self.p.stdout.read(chunk)
            if not d:
                break
            now = time.time()
            pend += d
            m = len(pend) // 2 * 2
            x = from_int8_iq(pend[:m])
            pend = pend[m:]
            y = self.dec.feed(x)
            with self.lock:
                self.blocks.append((now, y))

    def samples(self):
        """All samples so far and the wall time of the first one."""
        with self.lock:
            blocks = list(self.blocks)
        if not blocks:
            return np.zeros(0, dtype=np.complex64), None
        x = np.concatenate([b for _, b in blocks])
        # Each block's last sample arrived at its stamp: the median of the
        # implied start times is the stream's
        ends = np.cumsum([len(b) for _, b in blocks])
        starts = [t - e / STAGE1_RATE for (t, _), e in zip(blocks, ends)]
        return x, float(np.median(starts))

    def window(self, t0, t1):
        """Samples between two wall times."""
        x, start = self.samples()
        if start is None:
            return np.zeros(0, dtype=np.complex64)
        a = max(0, int(round((t0 - start) * STAGE1_RATE)))
        b = max(a, int(round((t1 - start) * STAGE1_RATE)))
        return x[a:b]

    def close(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.p.kill()


def hackrf_iq_file(path, x, lead_s=0.0):
    """Write int8 IQ for hackrf_transfer -t, after `lead_s` of silence."""
    pad = np.zeros(int(lead_s * HACKRF_RATE), dtype=np.complex64)
    to_int8_iq(np.concatenate([pad, x]), scale=100.0).tofile(path)


def upsample_trace(trace, rate_in, rate_out):
    """A slow frequency trace at a faster rate (linear interpolation)."""
    n = int(round(len(trace) * rate_out / rate_in))
    return np.interp(np.arange(n) * rate_in / rate_out, np.arange(len(trace)), trace)


def log(msg):
    print(msg, flush=True, file=sys.stderr)
