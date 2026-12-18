#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""APRS on the bench with a HackRF: FM between audio and IQ.

  mod   a WAV of AFSK1200 audio (direwolf's gen_packets) to HackRF IQ: FM at
        a peak deviation, 12.5 kHz above the HackRF's centre, 2.4 Msps int8,
        for hackrf_transfer -t (the ID-5100's receive test);
  demod a HackRF capture (hackrf_transfer -r, 2.4 Msps int8) to a WAV of the
        FM discriminator at 48 kHz, for direwolf's atest (its transmit test).

Run with: uv run --with numpy scripts/id5100_aprs_iq.py <command> ...

Receive test, 144.390 MHz:
  gen_packets -r 48000 -o aprs.wav -n 20 2>/dev/null   # or a file of packets
  scripts/id5100_aprs_iq.py mod aprs.wav aprs.iq --dev 3000
  hackrf_transfer -t aprs.iq -f 144377500 -s 2400000 -a 0 -x 20

Transmit test, the ID-5100 at Low into a dummy load, the HackRF near it:
  hackrf_transfer -r tx.iq -f 144377500 -s 2400000 -l 16 -g 20 -n 48000000
  scripts/id5100_aprs_iq.py demod tx.iq tx.wav
  atest tx.wav
"""
import argparse
import sys
import wave

import numpy as np

FS = 2400000  # HackRF sample rate
OFFSET = 12500  # the channel sits this far above the HackRF's centre
AUDIO_FS = 48000


def read_wav(path):
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            sys.exit("16-bit WAV only")
        fs = w.getframerate()
        x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64)
        if w.getnchannels() > 1:
            x = x.reshape(-1, w.getnchannels())[:, 0]
    return x / 32768.0, fs


def mod(args):
    audio, fs = read_wav(args.wav)
    peak = np.max(np.abs(audio)) or 1.0
    audio = audio / peak
    # Up to the IQ rate, linearly: AFSK's tones are far below Nyquist
    n = int(len(audio) * FS / fs)
    t = np.arange(n) * (fs / FS)
    up = np.interp(t, np.arange(len(audio)), audio)
    lead = np.zeros(int(FS * args.lead))
    up = np.concatenate([lead, up, lead])
    phase = 2 * np.pi * np.cumsum(OFFSET + args.dev * up) / FS
    iq = np.empty(2 * len(phase), dtype=np.int8)
    iq[0::2] = np.round(np.cos(phase) * 100).astype(np.int8)
    iq[1::2] = np.round(np.sin(phase) * 100).astype(np.int8)
    iq.tofile(args.iq)
    print(f"{args.iq}: {len(phase) / FS:.1f} s, {args.dev} Hz peak, "
          f"{OFFSET} Hz above the centre")


def demod(args):
    raw = np.fromfile(args.iq, dtype=np.int8).astype(np.float64)
    z = raw[0::2] + 1j * raw[1::2]
    z *= np.exp(-2j * np.pi * OFFSET * np.arange(len(z)) / FS)
    # A 12.5 kHz channel: average down to 48 kHz, then the discriminator
    step = FS // AUDIO_FS
    z = z[:len(z) // step * step].reshape(-1, step).mean(axis=1)
    d = np.angle(z[1:] * np.conj(z[:-1])) * AUDIO_FS / (2 * np.pi)
    d -= np.mean(d)
    pcm = np.clip(d / 5000.0, -1, 1)
    with wave.open(args.wav, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(AUDIO_FS)
        w.writeframes((pcm * 30000).astype("<i2").tobytes())
    print(f"{args.wav}: {len(pcm) / AUDIO_FS:.1f} s, peak deviation "
          f"{np.percentile(np.abs(d), 99.5):.0f} Hz")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("mod")
    p.add_argument("wav")
    p.add_argument("iq")
    p.add_argument("--dev", type=float, default=3000.0, help="peak deviation, Hz")
    p.add_argument("--lead", type=float, default=0.5, help="silence around it, s")
    p.set_defaults(fn=mod)
    p = sub.add_parser("demod")
    p.add_argument("iq")
    p.add_argument("wav")
    p.set_defaults(fn=demod)
    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
