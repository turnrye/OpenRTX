#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""D-STAR voice reception check on the Linux emulator.

The dstar_signal tool writes the baseband of a transmission carrying voice
frames, at the 24 kHz the emulator's receiver reads, and the emulator plays
it in a loop as its baseband. The emulator is set to D-STAR over CAT and
its ZZXC and ZZXV readouts are polled while the signal plays: the frames
must be received as speech, none past correction, and the codec must
decode them to the speaker.

The frames are synthetic speech made by the tool, or those of a voice file
given as a third argument (9-byte AMBE voice fields after an optional
"AMBE" magic, as ircDDBGateway's announcements are). Such a file need not
be committed: the check only counts frames.

The emulator needs to be built with -Dcat_debug=true, the tool with
`meson compile -C <build dir> dstar_signal`.

The run is in a bubblewrap sandbox with a private /tmp, where the emulator
looks for its baseband, so that runs do not disturb each other.

usage: dstar_emu_check.py <build dir> <work dir> [voice file]
"""
import os
import shutil
import subprocess
import sys
import time

import serial

POLL_PERIOD = 0.5
RUN_SECONDS = 8


def start(binary, work, baseband):
    """Start the emulator with a baseband file; return it and its CAT port."""
    state = f"{work}/state"
    shutil.rmtree(state, ignore_errors=True)
    os.makedirs(state)
    tmp = f"{work}/tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    pty = f"{work}/pty"
    if os.path.lexists(pty):
        os.remove(pty)
    env = {
        **os.environ,
        "XDG_STATE_HOME": state,
        "SDL_VIDEODRIVER": "offscreen",
        "SDL_RENDER_DRIVER": "software",
        "SDL_AUDIODRIVER": "dummy",
        "CAT_PTY": pty,
    }
    cmd = ["bwrap", "--dev-bind", "/", "/", "--tmpfs", "/tmp",
           "--bind", tmp, "/tmp", "--bind", baseband, "/tmp/baseband.raw",
           binary]
    emu = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                           stdout=subprocess.DEVNULL,
                           stderr=open(f"{work}/emulator.err", "w"), env=env,
                           cwd=work, text=True)
    for _ in range(50):
        if os.path.exists(pty):
            break
        time.sleep(0.1)
    time.sleep(3)
    return emu, pty


def stop(emu):
    """Stop an emulator started by start()."""
    emu.terminate()
    try:
        emu.wait(5)
    except subprocess.TimeoutExpired:
        emu.kill()


def cat(port, command):
    """Send a CAT command and return its answer."""
    port.reset_input_buffer()
    port.write(command.encode())
    deadline = time.time() + 2.0
    buf = b""
    while time.time() < deadline and not buf.endswith(b";"):
        buf += port.read_until(b";")
    return buf.decode(errors="replace")


def counters(answer, name):
    """The 4-digit counters of a ZZXC or ZZXV answer, or None."""
    if not answer.startswith(name) or not answer.endswith(";"):
        return None
    return [int(field, 16) for field in answer[len(name):-1].split()]


def run(binary, work, baseband):
    """Play a baseband into the emulator; return its last readouts."""
    rx = None
    voice = None
    emu, pty = start(binary, work, baseband)
    try:
        with serial.Serial(pty, 115200, timeout=0.2) as port:
            for command in ["ZZCL;", "ZM05;", "ZM;"]:
                print(f"  {command:8s} -> {cat(port, command)}", flush=True)
            for _ in range(int(RUN_SECONDS / POLL_PERIOD)):
                time.sleep(POLL_PERIOD)
                rx_answer = cat(port, "ZZXC;")
                voice_answer = cat(port, "ZZXV;")
                print(f"  {rx_answer} {voice_answer}", flush=True)
                rx = counters(rx_answer, "ZZXC") or rx
                voice = counters(voice_answer, "ZZXV") or voice
    finally:
        stop(emu)
    return rx, voice


def check(name, results):
    """Print the results of a run; return whether all passed."""
    ok = True
    print(f"{name}:")
    for text, passed in results:
        print(f"  {'ok  ' if passed else 'FAIL'} {text}")
        ok &= passed
    return ok


def main():
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        return 2

    build = os.path.abspath(sys.argv[1])
    work = os.path.abspath(sys.argv[2])
    os.makedirs(work, exist_ok=True)
    binary = f"{build}/openrtx_linux"
    baseband = f"{work}/baseband.raw"

    tool = [f"{build}/dstar_signal", "-r", "24000"]
    if len(sys.argv) == 4:
        tool += ["-a", os.path.abspath(sys.argv[3])]
    subprocess.run(tool + [baseband], check=True)

    rx, voice = run(binary, work, baseband)
    if (rx is None) or (voice is None) or (len(voice) != 7):
        print("FAIL: no ZZXC or ZZXV readout; built with -Dcat_debug=true "
              "and the D-STAR vocoder?")
        return 1

    headers, _, frames = rx[0], rx[1], rx[2]
    received, speech, silence, tones, bad, refused, decoded = voice
    ok = check("voice", [
        (f"headers {headers}", headers >= 1),
        (f"frames {frames}", frames >= 100),
        (f"voice frames {received}", received >= 100),
        (f"speech frames {speech}", speech >= received * 9 // 10),
        (f"silence {silence}, tones {tones}, bad {bad}",
         bad <= received // 50),
        (f"refused {refused}", refused == 0),
        (f"decoded to the speaker {decoded}", decoded >= speech * 9 // 10),
    ])
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
