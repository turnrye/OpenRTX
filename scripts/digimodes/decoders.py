# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Receivers for the direct-FSK modes, to check what modes.py makes.

- what a receiver hears from a carrier offset trace: usb_audio_from_trace()
  (an SSB receiver: a tone at offset + audio_hz) and disc_audio_from_trace()
  (an FM discriminator), either with noise at a given SNR;
- thin wrappers around the independent decoders: WSJT-X's jt9 (FT4, MSK144)
  and wsprd, multimon-ng (POCSAG), direwolf's atest (AX.25 9600 bd); each
  takes audio and its rate and returns the decoded messages, [] when the
  tool is missing or finds nothing;
- pure-Python decoders: PSK31, G3RUH/AX.25 (to cross-check direwolf's
  gen_packets against modes.py's conventions) and FSK441.

Needs numpy only.
"""
import os
import re
import shutil
import subprocess
import tempfile

import numpy as np

from . import core
from . import modes

# ---- what a receiver hears ---------------------------------------------------


def resample(x, rate, out_rate):
    """Band-limited resampling (FFT: truncate or zero-pad the spectrum)."""
    if rate == out_rate:
        return np.asarray(x, dtype=float)
    n = len(x)
    m = int(round(n * out_rate / rate))
    spec = np.fft.rfft(x)
    out = np.zeros(m // 2 + 1, dtype=complex)
    k = min(len(spec), len(out))
    out[:k] = spec[:k]
    return np.fft.irfft(out, m) * (m / n)


def _noise_sigma(snr_db, bw_hz, rate, signal_power):
    """Per-sample sigma of real white noise giving `snr_db` in `bw_hz`."""
    return np.sqrt(signal_power / 10 ** (snr_db / 10) * (rate / 2) / bw_hz)


def usb_audio_from_trace(trace_hz, rate, audio_hz, out_rate=core.AUDIO_RATE, snr_db=None,
                         bw_hz=2500.0, seed=0, lead_s=0.0, total_s=None):
    """What a USB receiver hears from a direct-FSK carrier: a unit tone at
    `audio_hz` + the trace (Hz), phase-continuous, at `out_rate`, `lead_s`
    into a recording `total_s` long (silence around: the carrier off); with
    `snr_db`, white noise throughout at that SNR in `bw_hz` (WSJT-X's
    2500 Hz)."""
    tr = np.asarray(trace_hz, dtype=float)
    ph = 2 * np.pi * np.cumsum(tr + audio_hz) / rate
    if rate != out_rate:
        t = np.arange(int(round(len(tr) * out_rate / rate))) * rate / out_rate
        ph = np.interp(t, np.arange(len(tr)), ph)
    a = np.cos(ph)
    if lead_s or total_s:
        n = int(round((total_s or (lead_s + len(a) / out_rate)) * out_rate))
        out = np.zeros(n)
        i = int(round(lead_s * out_rate))
        seg = a[:max(0, n - i)]
        out[i:i + len(seg)] = seg
        a = out
    if snr_db is not None:
        rng = np.random.default_rng(seed)
        a = a + rng.normal(0, _noise_sigma(snr_db, bw_hz, out_rate, 0.5), len(a))
    return a


def disc_audio_from_trace(trace_hz, rate, out_rate, full_scale_hz, snr_db=None,
                          bw_hz=None, seed=0):
    """What an FM discriminator outputs: the trace (Hz) / `full_scale_hz` at
    `out_rate`. With `snr_db`, the carrier (at `rate`, complex) gets complex
    white noise at that carrier-to-noise ratio in the IF bandwidth `bw_hz`
    (default 2.5 x full scale), is filtered to it and discriminated: the
    clicks and the parabolic noise of a real FM receiver."""
    tr = np.asarray(trace_hz, dtype=float)
    if snr_db is None:
        f = tr
    else:
        bw = bw_hz or 2.5 * full_scale_hz
        if bw >= rate:
            raise ValueError("the IF bandwidth needs a higher trace rate")
        rng = np.random.default_rng(seed)
        z = np.exp(1j * 2 * np.pi * np.cumsum(tr) / rate)
        sigma = np.sqrt(1 / 10 ** (snr_db / 10) * rate / bw / 2)
        z = z + sigma * (rng.normal(size=len(z)) + 1j * rng.normal(size=len(z)))
        spec = np.fft.fft(z)
        spec[np.abs(np.fft.fftfreq(len(z), 1 / rate)) > bw / 2] = 0
        z = np.fft.ifft(spec)
        d = np.angle(z[1:] * np.conj(z[:-1])) * rate / (2 * np.pi)
        f = np.concatenate([[d[0]], d])
    return resample(f, rate, out_rate) / full_scale_hz


def highpass(x, rate, corner_hz):
    """A first-order high-pass (an AC-coupled lever's low corner)."""
    if corner_hz <= 0:
        return np.asarray(x, dtype=float)
    a = 1 / (1 + 2 * np.pi * corner_hz / rate)
    x = np.asarray(x, dtype=float)
    y = np.empty_like(x)
    prev_x = prev_y = 0.0
    for i, v in enumerate(x):              # short traces only: plain loop is fine
        prev_y = a * (prev_y + v - prev_x)
        prev_x = v
        y[i] = prev_y
    return y


def ac_coupled(trace_hz, rate, corner_hz):
    """The carrier offset an AC-coupled lever makes of a table's trace: the
    levels' variation through a first-order high-pass at `corner_hz`, about
    the rest carrier, which the host sets at tone 0 + the table's mean
    (modes.mean_offset_hz) so the tones land where meant."""
    tr = np.asarray(trace_hz, dtype=float)
    m = tr.mean()
    return highpass(tr - m, rate, corner_hz) + m


def _pcm16(audio, peak=0.5):
    a = np.asarray(audio, dtype=float)
    m = np.max(np.abs(a)) if len(a) else 0.0
    if m > 0:
        a = a * (peak * 32767 / m)
    return np.clip(np.round(a), -32767, 32767).astype("<i2")


def _tool(name, *dirs):
    for d in dirs:
        p = os.path.join(d, name)
        if os.access(p, os.X_OK):
            return p
    return shutil.which(name)


def _jt9():
    try:
        return core.wsjtx_tool("jt9")
    except FileNotFoundError:
        return None


# ---- WSJT-X ------------------------------------------------------------------

def jt9_audio(audio, flags, rate=core.AUDIO_RATE, period=None, rx_hz=1500, tol_hz=200,
              depth=3, timeout=120):
    """jt9 with `flags` (e.g. ["-5"] FT4, ["-k"] MSK144) on 12 kHz audio;
    list of (snr, dt, freq, message), [] when jt9 is missing."""
    jt9 = _jt9()
    if not jt9:
        return []
    if rate != core.AUDIO_RATE:
        audio = resample(audio, rate, core.AUDIO_RATE)
    args = list(flags)
    if period:
        args += ["-p", str(int(period))]
    args += ["-d", str(depth), "-f", str(int(rx_hz)), "-F", str(int(tol_hz))]
    with tempfile.TemporaryDirectory() as d:
        name = os.path.join(d, "000000_000000.wav")
        core.write_wav(name, audio)
        out = subprocess.run([jt9, *args, name], cwd=d, capture_output=True, text=True,
                             timeout=timeout).stdout
    res = []
    for line in out.splitlines():
        m = core.JT9_LINE.match(line.strip())
        if m and "DecodeFinished" not in line:
            msg = re.split(r"\s{2,}", m.group(5).strip())[0]
            res.append((int(m.group(2)), float(m.group(3)), int(m.group(4)), msg))
    return res


def ft4_decode(audio, rate=core.AUDIO_RATE, rx_hz=1500):
    """FT4 messages (jt9 -5) in a 7.5 s period of USB audio."""
    return [r[3] for r in jt9_audio(audio, ["-5"], rate, period=7.5, rx_hz=rx_hz)]


def msk144_decode(audio, rate=core.AUDIO_RATE, rx_hz=1500):
    """MSK144 messages (jt9 -k) in a 15 s period of USB audio."""
    return [r[3] for r in jt9_audio(audio, ["-k"], rate, period=15, rx_hz=rx_hz)]


def wspr_decode(audio, rate=core.AUDIO_RATE, dial_mhz=144.489, timeout=180):
    """WSPR messages (wsprd) in a 2-minute period of USB audio: list of
    (snr, dt, freq MHz, drift, message)."""
    try:
        wsprd = core.wsjtx_tool("wsprd")
    except FileNotFoundError:
        return []
    if rate != core.AUDIO_RATE:
        audio = resample(audio, rate, core.AUDIO_RATE)
    with tempfile.TemporaryDirectory() as d:
        name = os.path.join(d, "000000_0000.wav")
        core.write_wav(name, audio)
        out = subprocess.run([wsprd, "-f", f"{dial_mhz:.6f}", name], cwd=d,
                             capture_output=True, text=True, timeout=timeout).stdout
    res = []
    for line in out.splitlines():
        w = line.split()
        if len(w) >= 7 and w[0].isdigit() and "<DecodeFinished>" not in line:
            try:
                res.append((int(w[1]), float(w[2]), float(w[3]), int(w[4]), " ".join(w[5:])))
            except ValueError:
                continue
    return res


# ---- multimon-ng (POCSAG) ----------------------------------------------------

MULTIMON_RATE = 22050
POCSAG_LINE = re.compile(r"^(POCSAG\d+):\s+Address:\s*(\d+)\s+Function:\s*(\d)\s*"
                         r"(?:(Alpha|Numeric|Skyper):\s?(.*))?$")


def pocsag_decode(disc_audio, rate=MULTIMON_RATE, baud=1200, polarity="normal", timeout=60):
    """POCSAG pages (multimon-ng -a POCSAG<baud>) in FM discriminator audio
    (positive = higher carrier): list of (address, function, kind, text),
    [] when multimon-ng is missing. multimon-ng's "normal" polarity is a
    binary 1 = the lower frequency (ITU-R M.584); "auto" takes either."""
    mm = _tool("multimon-ng", "/usr/local/bin", "/opt/homebrew/bin")
    if not mm:
        return []
    if rate != MULTIMON_RATE:
        disc_audio = resample(disc_audio, rate, MULTIMON_RATE)
    out = subprocess.run([mm, "-q", "-e", "-P", polarity, "-t", "raw", "-a", f"POCSAG{baud}",
                          "-"], input=_pcm16(disc_audio).tobytes(), capture_output=True,
                         timeout=timeout).stdout
    res = []
    for line in out.decode("latin-1").splitlines():
        m = POCSAG_LINE.match(line.strip())
        if m:
            res.append((int(m.group(2)), int(m.group(3)), m.group(4) or "",
                        (m.group(5) or "").strip()))
    return res


def afsk1200_multimon(disc_audio, rate=MULTIMON_RATE, timeout=60):
    """AX.25 on 1200 bd AFSK (multimon-ng -a AFSK1200) in FM discriminator
    audio: list of "SRC>DST[,DIGI]:text" (multimon's APRS lines), [] when
    multimon-ng is missing. A second opinion beside ax25_decode(baud=1200)."""
    mm = _tool("multimon-ng", "/usr/local/bin", "/opt/homebrew/bin")
    if not mm:
        return []
    if rate != MULTIMON_RATE:
        disc_audio = resample(disc_audio, rate, MULTIMON_RATE)
    out = subprocess.run([mm, "-q", "-t", "raw", "-a", "AFSK1200", "-A", "-"],
                         input=_pcm16(disc_audio).tobytes(), capture_output=True,
                         timeout=timeout).stdout.decode("latin-1")
    res = []
    for line in out.splitlines():
        m = re.match(r"APRS: (\S+?)>(\S+?):(.*)$", line.strip())
        if m:
            res.append(f"{m.group(1)}>{m.group(2)}:{m.group(3)}")
    return res


# ---- direwolf (AX.25) --------------------------------------------------------

def _atest():
    return _tool("atest", "/opt/homebrew/bin", "/usr/local/bin")


def ax25_decode(disc_audio, rate=48000, baud=9600, timeout=60):
    """AX.25 frames (direwolf's atest -B <baud>) in FM discriminator audio:
    list of "SRC>DST[,DIGI]:text", [] when atest is missing."""
    atest = _atest()
    if not atest:
        return []
    with tempfile.TemporaryDirectory() as d:
        name = os.path.join(d, "ax25.wav")
        core.write_wav(name, disc_audio, rate, rms=6000.0)
        out = subprocess.run([atest, "-B", str(baud), name], cwd=d, capture_output=True,
                             timeout=timeout).stdout.decode("latin-1")
    out = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", out)     # its colours
    res = []
    for line in out.splitlines():
        m = re.match(r"^\[\d+(?:\.\d+)?\]\s+(\S+>\S+?):(.*)$", line.strip())
        if m:
            res.append(f"{m.group(1)}:{m.group(2)}")
    return res


def gen_packets_9600(text_line, rate=48000):
    """direwolf's gen_packets -B 9600 for one "SRC>DST:text" frame: its
    baseband (what it would feed an FM modulator), or None when missing."""
    gp = _tool("gen_packets", "/opt/homebrew/bin", "/usr/local/bin")
    if not gp:
        return None
    import wave
    with tempfile.TemporaryDirectory() as d:
        name = os.path.join(d, "ref.wav")
        src = os.path.join(d, "in.txt")
        with open(src, "w") as f:
            f.write(text_line)
        subprocess.run([gp, "-B", "9600", "-r", str(rate), "-o", name, src], cwd=d,
                       capture_output=True, timeout=60)
        with wave.open(name) as w:
            raw = w.readframes(w.getnframes())
            ch = w.getnchannels()
    return np.frombuffer(raw, dtype="<i2")[::ch].astype(float) / 32768.0


def g3ruh_decode(disc_audio, rate, baud=9600):
    """A plain G3RUH AX.25 receiver: slice at the bit centres (timing from
    the zero crossings), descramble (x ^ y[n-12] ^ y[n-17]), NRZI-decode,
    find flags, unstuff, check the FCS. Returns "SRC>DST[,DIGI]:text" per
    good frame; polarity-blind like the real thing."""
    x = np.asarray(disc_audio, dtype=float)
    x = x - np.median(x)
    sps = rate / baud
    zc = np.nonzero(np.diff(np.signbit(x)))[0] + 0.5
    phase = np.angle(np.mean(np.exp(2j * np.pi * zc / sps)))
    first = (phase / (2 * np.pi)) * sps + sps / 2   # half a bit from the crossings
    pos = np.arange(first % sps, len(x) - 1, sps)
    y = (np.interp(pos, np.arange(len(x)), x) > 0).astype(int)
    d = y.copy()
    d[17:] = y[17:] ^ y[5:-12] ^ y[:-17]
    bits = (d[1:] == d[:-1]).astype(int)          # NRZI: same level = 1
    s = "".join(map(str, bits))
    out = []
    for chunk in s.split("01111110"):
        if len(chunk) < 136:
            continue
        unstuffed = chunk.replace("111110", "11111")
        if len(unstuffed) % 8:
            continue
        frame = bytes(int(unstuffed[i:i + 8][::-1], 2) for i in range(0, len(unstuffed), 8))
        if modes.crc16_x25(frame[:-2]) != frame[-2] | (frame[-1] << 8):
            continue
        out.append(_ax25_text(frame[:-2]))
    return out


def _ax25_text(frame):
    calls, i = [], 0
    while i + 7 <= len(frame):
        call = "".join(chr(b >> 1) for b in frame[i:i + 6]).strip()
        ssid = (frame[i + 6] >> 1) & 15
        calls.append(call + (f"-{ssid}" if ssid else ""))
        i += 7
        if frame[i - 1] & 1:
            break
    text = frame[i + 2:].decode("latin-1")
    return f"{calls[1]}>{','.join([calls[0]] + calls[2:])}:{text}"


# ---- PSK31 -------------------------------------------------------------------

def _baseband(audio, rate, audio_hz, bw_hz):
    """Mixed to 0 Hz and brickwall low-passed to +-bw_hz."""
    a = np.asarray(audio, dtype=float)
    z = a * np.exp(-2j * np.pi * audio_hz * np.arange(len(a)) / rate)
    spec = np.fft.fft(z)
    spec[np.abs(np.fft.fftfreq(len(z), 1 / rate)) > bw_hz] = 0
    return np.fft.ifft(spec)


def psk31_decode(audio, rate=core.AUDIO_RATE, audio_hz=1000.0, baud=modes.PSK31_BAUD):
    """BPSK31 from USB audio with the carrier near `audio_hz`: complex
    baseband, AFC on the squared signal, +-40 Hz, differential phase one bit
    apart, the bit-centre timing that
    makes it most decisive, a reversal (Re < 0) = 0, then varicode (codes
    between "00"s)."""
    # AFC, as a PSK31 receiver's: the carrier's offset is the mean of its
    # instantaneous frequency over 8 bits (the reversals' phase pulses come
    # in alternating signs and cancel; squaring would not take them off, as
    # they are a continuous half-cycle rotation, not a jump), then taken
    # out. A transmitter's carrier can move tens of Hz over its first half
    # second (the ID-5100's DV path settling after its key-up, bench
    # 2026-12-18): with a fixed frequency the preamble's reversals were lost
    z = _baseband(audio, rate, audio_hz, 90.0)
    fi = np.angle(z[1:] * np.conj(z[:-1])) * rate / (2 * np.pi)
    fi = np.concatenate([fi[:1], fi])
    w = np.abs(z) + 1e-12
    win = np.hanning(max(3, int(round(12 * rate / baud))))
    off_hz = (np.convolve(fi * w, win, mode="same")
              / np.convolve(w, win, mode="same"))
    z = z * np.exp(-2j * np.pi * np.cumsum(off_hz) / rate)
    spec = np.fft.fft(z)
    spec[np.abs(np.fft.fftfreq(len(z), 1 / rate)) > 40.0] = 0
    z = np.fft.ifft(spec)
    spb = int(round(rate / baud))
    d = z[spb:] * np.conj(z[:-spb])
    score = [np.mean(np.abs(d[o::spb].real) / (np.abs(d[o::spb]) + 1e-12))
             for o in range(spb)]
    o = int(np.argmax(score))
    bits = "".join("0" if v.real < 0 else "1" for v in d[o::spb])
    return "".join(modes.PSK31_DECODE.get(c, "") for c in re.split("00+", bits) if c)


# ---- FSK441 ------------------------------------------------------------------

def fsk441_decode(audio, rate=core.AUDIO_RATE, audio_hz=882.0):
    """FSK441 from USB audio (tone 0 at `audio_hz`, 441 Hz apart): per-symbol
    tone energies at the best symbol timing, then character alignment by the
    fewest unused codes; returns the text (one copy per repeat)."""
    a = np.asarray(audio, dtype=float)
    sps = rate / modes.FSK441_BAUD
    t = np.arange(len(a)) / rate
    env = [np.abs(_boxcar(a * np.exp(-2j * np.pi * (audio_hz + 441 * k) * t), sps))
           for k in range(4)]
    env = np.array(env)
    best = None
    for o in np.arange(0, sps, sps / 8):
        pos = np.arange(o + sps - 1, env.shape[1], sps).astype(int)
        e = env[:, pos]
        q = np.sum(np.max(e, axis=0) - np.sort(e, axis=0)[-2])
        if best is None or q > best[0]:
            best = (q, np.argmax(e, axis=0))
    tones = best[1]
    texts = []
    for ph in range(3):
        cs = [16 * tones[i] + 4 * tones[i + 1] + tones[i + 2]
              for i in range(ph, len(tones) - 2, 3)]
        txt = "".join(modes.FSK441_CHARS[c]
                      if c < len(modes.FSK441_CHARS) and c not in modes.FSK441_UNUSED
                      else "_" for c in cs)
        texts.append(txt)
    bad = [s.count("_") for s in texts]
    return texts[int(np.argmin(bad))]


def _boxcar(x, n):
    """Sum over the last n samples (one symbol)."""
    n = int(round(n))
    c = np.cumsum(np.concatenate([[0], x]))
    out = np.zeros(len(x), dtype=complex)
    out[n - 1:] = c[n:] - c[:-n]
    return out
