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

The third signal (call) is a cell that sets a call up, from the tetra_baseband
tool: a text and a status for the station 1001, then a group call to 5000
from 2002 on another carrier, its release, and silence. The same bits go out
on the main carrier and, from the set-up of the call to its release, on
the one of the call, --distance carriers of 25 kHz above, as a base
station sends them at once. With --distance 0 the
call is on the main carrier, a cell of one carrier, sent 6 dB above each
of two: set-up, traffic and release through the attenuators of a bench
without an amplifier. It does not loop
without a jump: the cell starts again. Its speech is a voice tetra_baseband
makes, or the audio of --speech, 16 bit mono at 8 kHz, raw or WAV; with
--decoded the frames sent are written back as OpenACELP decodes them, the
audio a radio that heard them all plays.

A block of signalling sent once is lost about one time in five at about
-109 dBm, where the speech still comes through: for a bench test that
should not depend on it, use --late and --repeat-end 3, as a base station
repeats its signalling to a group.

A radio takes a status sent again as a new one, and beeps for it: with
--status-once the call is written twice, as <out> with the status and as
<out>_repeat.cs8 without it, to play the first once and repeat the second.

usage: tetra_hackrf_signal.py [options] <build dir> <tmo|dmo|call> <out.cs8>
"""
import argparse
import os
import subprocess
import sys

import numpy as np

CHUNK = 1 << 18          # complex samples converted at a time
FULL_SCALE_IN = 16384.0  # the generators peak at half of 16 bit full scale
FULL_SCALE_OUT = 100.0   # of 127: headroom for the HackRF's DAC
SYMBOL_RATE = 18000
ROLL_OFF = 0.35          # of the root raised cosine filter of TETRA
SPAN = 6                 # symbols of the filter on each side
CARRIER_HZ = 25000
CARRIER_SCALE = 60.0     # top of a lone symbol, shared by the carriers
SLOT_SYMBOLS = 255
MULTIFRAME_SLOTS = 72
# The call of tetra_baseband: its set-up after 5 multiframes, then 2 frames
# to the traffic, and a multiframe for the release after the speech
CALL_SETUP_SLOTS = 5 * MULTIFRAME_SLOTS
CALL_EXTRA_SLOTS = 8 + MULTIFRAME_SLOTS
# Each repeat of the end of the call comes at most this much later
CALL_END_SLOTS = 24
# Phase steps of pi/4-DQPSK for the bit pairs 00, 01, 10, 11, in quarters
# of pi: EN 300 392-2, 5.5.2
STEPS = np.array([1, 3, -1, -3])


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


def rrc(t):
    """Root raised cosine pulse at t symbols, one at its top."""
    a = ROLL_OFF
    t = np.asarray(t, dtype=np.float64)
    out = np.empty_like(t)
    zero = np.abs(t) < 1e-9
    edge = np.abs(np.abs(t) - 1.0 / (4.0 * a)) < 1e-9
    rest = ~(zero | edge)
    x = t[rest]
    out[rest] = ((np.sin(np.pi * x * (1.0 - a))
                  + 4.0 * a * x * np.cos(np.pi * x * (1.0 + a)))
                 / (np.pi * x * (1.0 - (4.0 * a * x) ** 2)))
    out[zero] = 1.0 - a + 4.0 * a / np.pi
    out[edge] = (a / np.sqrt(2.0)) * (
        (1.0 + 2.0 / np.pi) * np.sin(np.pi / (4.0 * a))
        + (1.0 - 2.0 / np.pi) * np.cos(np.pi / (4.0 * a)))
    return out / (1.0 - a + 4.0 * a / np.pi)


def scenario(build, multiframes, frequency, distance, late, speech, decoded,
             out, status=True, endings=1):
    """Run tetra_baseband; return the bits of the cell with a call."""
    subprocess.run(["meson", "compile", "-C", build, "tetra_baseband"],
                   check=True, stdout=subprocess.DEVNULL)
    name = out + ".bits"
    cmd = [f"{build}/tetra_baseband", "-B", "-f", str(frequency), "-d",
           str(distance), "-n", str(multiframes), "-r", str(endings)]
    if late:
        cmd.append("-l")
    if not status:
        cmd.append("-S")
    if speech:
        cmd += ["-a", os.path.abspath(speech)]
    if decoded:
        cmd += ["-P", os.path.abspath(decoded)]
    subprocess.run(cmd + [name], check=True, stdout=subprocess.DEVNULL)
    bits = np.fromfile(name, dtype=np.uint8)
    os.remove(name)
    return bits


def modulate(bits, out, rate, carriers):
    """Write the bits as pi/4-DQPSK on each carrier, cs8.

    A carrier is its offset from the centre and the symbols it is on the
    air between, which the bits of the others go on without it.
    """
    pairs = bits.reshape(-1, 2)
    steps = STEPS[2 * pairs[:, 0] + pairs[:, 1]]
    symbols = np.exp(0.25j * np.pi * np.cumsum(steps))
    # Silence either side, for the filter to start and to end in
    symbols = np.concatenate([np.zeros(SPAN), symbols, np.zeros(SPAN + 1)])
    total = (symbols.size - 2 * SPAN) * rate // SYMBOL_RATE
    taps = np.arange(-SPAN, SPAN + 1)
    done = 0
    with open(out, "wb") as dst:
        while done < total:
            n = done + np.arange(min(CHUNK, total - done))
            at = n * (SYMBOL_RATE / rate)
            first = np.floor(at).astype(np.int64)
            part = at - first
            iq = np.zeros(n.size, dtype=np.complex128)
            for tap in taps:
                iq += symbols[first + SPAN + tap] * rrc(part - tap)
            mix = np.zeros(n.size, dtype=np.complex128)
            for offset, first, last in carriers:
                on = np.clip(at - first, 0, 1) * np.clip(last - at, 0, 1)
                mix += on * np.exp(2j * np.pi * offset * n / rate)
            iq *= mix * (CARRIER_SCALE / len(carriers))
            cs8 = np.empty(2 * iq.size, dtype=np.int8)
            cs8[0::2] = np.clip(np.round(iq.real), -127, 127)
            cs8[1::2] = np.clip(np.round(iq.imag), -127, 127)
            cs8.tofile(dst)
            done += n.size
    return total / rate


def call(args, build):
    """The cell that sets a call up, on two carriers."""
    bits = scenario(build, args.multiframes, args.frequency, args.distance,
                    args.late, args.speech, args.decoded, args.out,
                    endings=args.repeat_end)
    repeat = None
    if args.status_once:
        repeat = os.path.splitext(args.out)[0] + "_repeat.cs8"
        again = scenario(build, args.multiframes, args.frequency,
                         args.distance, args.late, args.speech, None, repeat,
                         status=False, endings=args.repeat_end)
    # With --distance 0 the call is on the main carrier, sent once. The
    # carrier of the call is on the air only from its set-up to its
    # release, so that a radio that missed the release finds nothing there
    carriers = [(args.offset, 0, np.inf)]
    if args.distance != 0:
        first = CALL_SETUP_SLOTS * SLOT_SYMBOLS
        slots = (args.multiframes * MULTIFRAME_SLOTS + CALL_EXTRA_SLOTS
                 + (args.repeat_end - 1) * CALL_END_SLOTS)
        last = first + slots * SLOT_SYMBOLS
        carriers.append((args.offset + args.distance * CARRIER_HZ, first,
                         last))
    offsets = [carrier[0] for carrier in carriers]
    seconds = modulate(bits, args.out, args.rate, carriers)
    if repeat:
        modulate(again, repeat, args.rate, carriers)
    centre = args.frequency - args.offset
    carriers = f"main carrier {offsets[0]:+.1f} Hz"
    if len(offsets) > 1:
        carriers += f" and call carrier {offsets[1]:+.1f} Hz"
    print(f"{args.out}: {seconds:.2f} s at {args.rate} S/s, {carriers} "
          "from the centre")
    print("To play it on the bench, into a dummy load or through "
          "attenuators (lowest gain first; -R repeats it, the cell then "
          "starts again every time):")
    play = f"-f {centre:.0f} -s {args.rate} -x 0 -a 0"
    if repeat:
        print(f"  hackrf_transfer -t {args.out} {play}")
        print(f"  hackrf_transfer -t {repeat} {play} -R")
    else:
        print(f"  hackrf_transfer -t {args.out} {play} -R")
    print(f"Tune the radio to {args.frequency} Hz: station 1001, group 5000, "
          "network 901/9999.")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("build", help="Linux build directory")
    parser.add_argument("mode", choices=["tmo", "dmo", "call"])
    parser.add_argument("out", help=".cs8 file to write")
    parser.add_argument("--frequency", type=int, default=438275000,
                        help="frequency of the signal, Hz (the trunked "
                             "cell announces it): 25 kHz raster")
    parser.add_argument("--offset", type=float, default=250000.0,
                        help="signal minus HackRF centre frequency, Hz")
    parser.add_argument("--rate", type=int, default=2000000,
                        help="sample rate")
    parser.add_argument("--multiframes", type=int, default=20,
                        help="length, 1.02 s each (dmo: at least 16; "
                             "call: of the speech)")
    parser.add_argument("--bits", help="also write the bits of one period")
    parser.add_argument("--distance", type=int, default=5,
                        help="call: carriers from the main one to the "
                             "call's, 0 for a cell of one carrier")
    parser.add_argument("--late", action="store_true",
                        help="call: repeat the set-up during the call, for "
                             "a station that comes late")
    parser.add_argument("--repeat-end", type=int, default=1,
                        choices=range(1, 7), metavar="N",
                        help="call: send the end of the call (D-TX CEASED "
                             "and D-RELEASE) N times, 1 to 6, as a base "
                             "station may; sent once, a block is lost about "
                             "one time in five at about -109 dBm")
    parser.add_argument("--speech",
                        help="call: speech of the call, 16 bit mono at 8 kHz, "
                             "raw or WAV (default: a voice made by "
                             "tetra_baseband)")
    parser.add_argument("--status-once", action="store_true",
                        help="call: also write <out>_repeat.cs8, the call "
                             "without the status, to repeat after <out>")
    parser.add_argument("--decoded",
                        help="call: write the speech sent as OpenACELP "
                             "decodes it, 16 bit mono at 8 kHz")
    args = parser.parse_args()

    build = os.path.abspath(args.build)
    if args.mode == "call":
        return call(args, build)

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
