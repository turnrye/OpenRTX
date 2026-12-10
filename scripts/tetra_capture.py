#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record the baseband of the TETRA receiver of a radio over CAT.

The radio, running a firmware built with -Dcat_debug=true and set to TETRA,
records the 48 kHz samples its receiver is given and hands them back ten at
a time (debug command ZZBB). The file written is what dqpsk_caltable takes
to build the pi/4-DQPSK calibration of that radio: 16 bit samples, 48 kHz.

usage: tetra_capture.py [--seconds S] <serial port> <out.s16>
"""
import argparse
import struct
import sys
import time

import serial

SAMPLE_RATE = 48000
CHUNK = 10            # samples per answer
MAX_SAMPLES = 96000   # what the radio can hold


def cat(port, command):
    """Send a CAT command and return its answer without the ';'."""
    port.reset_input_buffer()
    port.write(command.encode())
    deadline = time.time() + 2.0
    buf = b""
    while time.time() < deadline and not buf.endswith(b";"):
        buf += port.read_until(b";")
    return buf.decode(errors="replace").rstrip(";")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("port", help="CAT serial port of the radio")
    parser.add_argument("out", help="file to write")
    parser.add_argument("--seconds", type=float, default=2.0)
    args = parser.parse_args()

    wanted = min(int(args.seconds * SAMPLE_RATE), MAX_SAMPLES)
    with serial.Serial(args.port, 115200, timeout=0.2) as port:
        if cat(port, "ZM;") != "ZM06":
            print("Error: the radio is not in TETRA mode (ZM06)")
            return 1
        if cat(port, f"ZZBB {wanted:X};") == "?":
            print("Error: the radio refused the recording")
            return 1

        have = 0
        while have < wanted:
            time.sleep(0.2)
            fields = cat(port, "ZZBB;").split()
            if len(fields) != 4:
                print("Error: no answer to ZZBB")
                return 1
            have = int(fields[1], 16)
            rate = int(fields[3], 16)
            if have and rate != SAMPLE_RATE:
                print(f"Error: the baseband runs at {rate} Hz")
                return 1

        with open(args.out, "wb") as out:
            for offset in range(0, wanted, CHUNK):
                count = min(CHUNK, wanted - offset)
                answer = cat(port, f"ZZBB {offset:X} {count:X};")
                digits = answer[5:]
                if (not answer.startswith("ZZBB ")
                        or len(digits) != 4 * count):
                    print(f"Error: bad answer at sample {offset}: {answer}")
                    return 1
                words = [int(digits[i:i + 4], 16)
                         for i in range(0, len(digits), 4)]
                out.write(struct.pack(f"<{count}H", *words))

    print(f"{args.out}: {wanted} samples, {wanted / SAMPLE_RATE:.2f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
