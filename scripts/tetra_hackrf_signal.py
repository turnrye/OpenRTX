#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a synthetic TETRA signal as a HackRF .cs8 file.

The signal comes from the generators of libtetra, built in the Linux build
directory: a trunked cell with speech on a traffic slot (tmo) or a direct
mode call (dmo). It loops without a jump, so hackrf_transfer can repeat it
for as long as needed. This script only writes files: it transmits nothing,
and prints the hackrf_transfer command to run on the bench.

The file is offset from the HackRF's centre frequency, to keep the signal
away from the DC spike of the HackRF; the offset is rounded so that the
loop stays seamless.

With --bits the bits of one period are written too, as dqpsk_caltable
takes them to build the calibration of a radio from a capture.

usage: tetra_hackrf_signal.py [options] <build dir> <tmo|dmo> <out.cs8>
"""
import argparse
import os
import subprocess
import sys

import numpy as np

CHUNK = 1 << 18          # complex samples converted at a time
FULL_SCALE_IN = 16384.0  # the generators peak at half of 16 bit full scale
FULL_SCALE_OUT = 100.0   # of 127: headroom for the HackRF's DAC


def generate(build, mode, rate, multiframes, frequency, bits, out):
    """Run libtetra's generator; return the name of the cs16 file."""
    tool = "tetra_tmo_gen" if mode == "tmo" else "tetra_dmo_gen"
    subprocess.run(["meson", "compile", "-C", build, tool], check=True,
                   stdout=subprocess.DEVNULL)
    cmd = [f"{build}/subprojects/libtetra/{tool}", "-n", str(multiframes),
           "-r", str(rate)]
    if mode == "tmo":
        cmd += ["-f", str(frequency)]
    if bits:
        cmd += ["-b", bits]
    cs16 = out + ".cs16"
    subprocess.run(cmd + [cs16], check=True)
    return cs16


def convert(cs16, out, rate, offset):
    """Shift a cs16 file by offset Hz and write it as cs8, in chunks."""
    total = os.path.getsize(cs16) // 4
    # A whole number of turns over the file keeps the loop seamless
    turns = round(offset * total / rate)
    step = 2.0 * np.pi * turns / total
    done = 0
    with open(cs16, "rb") as src, open(out, "wb") as dst:
        while done < total:
            raw = np.fromfile(src, dtype=np.int16, count=2 * CHUNK)
            iq = raw[0::2] + 1j * raw[1::2]
            phase = step * (done + np.arange(iq.size))
            iq = iq * np.exp(1j * phase) * (FULL_SCALE_OUT / FULL_SCALE_IN)
            cs8 = np.empty(2 * iq.size, dtype=np.int8)
            cs8[0::2] = np.clip(np.round(iq.real), -127, 127)
            cs8[1::2] = np.clip(np.round(iq.imag), -127, 127)
            cs8.tofile(dst)
            done += iq.size
    return turns * rate / total, total / rate


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("build", help="Linux build directory")
    parser.add_argument("mode", choices=["tmo", "dmo"])
    parser.add_argument("out", help=".cs8 file to write")
    parser.add_argument("--frequency", type=int, default=438275000,
                        help="frequency of the signal, Hz (the trunked "
                             "cell announces it): 25 kHz raster")
    parser.add_argument("--offset", type=float, default=250000.0,
                        help="signal minus HackRF centre frequency, Hz")
    parser.add_argument("--rate", type=int, default=2000000,
                        help="sample rate")
    parser.add_argument("--multiframes", type=int, default=20,
                        help="length, 1.02 s each (dmo: at least 16)")
    parser.add_argument("--bits", help="also write the bits of one period")
    args = parser.parse_args()

    build = os.path.abspath(args.build)
    cs16 = generate(build, args.mode, args.rate, args.multiframes,
                    args.frequency, args.bits, args.out)
    offset, seconds = convert(cs16, args.out, args.rate, args.offset)
    os.remove(cs16)

    centre = args.frequency - offset
    print(f"{args.out}: {seconds:.2f} s at {args.rate} S/s, signal "
          f"{offset:+.1f} Hz from the centre")
    print("To play it on the bench, into a dummy load or through "
          "attenuators (lowest gain first):")
    print(f"  hackrf_transfer -t {args.out} -f {centre:.0f} "
          f"-s {args.rate} -x 0 -a 0 -R")
    print(f"Tune the radio to {args.frequency} Hz.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
