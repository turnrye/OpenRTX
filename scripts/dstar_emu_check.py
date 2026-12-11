#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""D-STAR voice check on the Linux emulator, receive then transmit.

Receive: the dstar_signal tool writes the baseband of a transmission
carrying voice frames, at the 24 kHz the emulator's receiver reads, and the
emulator plays it in a loop as its baseband. The emulator is set to D-STAR
over CAT and its ZZXC and ZZXV readouts are polled while the signal plays:
the frames must be received as speech, none past correction, and the codec
must decode them to the speaker.

Transmit: an emulator with a voiced sound as its microphone is keyed in
D-STAR with a callsign and a text message, and its ZZXE readout must show
the voice encoded and sent. The baseband it wrote is taken to 24 kHz and
received by a second emulator as above: the header must name the callsign,
the text must be the message, and the frames must be speech.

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
import math
import os
import shutil
import struct
import subprocess
import sys
import time

import serial

POLL_PERIOD = 0.5
RUN_SECONDS = 8

# The transmission: its length, callsign and text message
TX_SECONDS = 4
TX_CALL = "N0OAT"
TX_MESSAGE = "OAT VOICE TX"

# Microphone sound: a vowel-like tone gliding in pitch, at the 8 kHz the
# emulator reads its microphone file at
MIC_RATE = 8000
MIC_SECONDS = 3
MIC_LEVEL = 6000

# Idle baseband around the transmission received again, seconds
IDLE_SECONDS = 0.2


def start(binary, work, baseband, mic=None):
    """Start the emulator with a baseband file, and a microphone file if
    given; return it and its CAT port."""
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
           "--bind", tmp, "/tmp", "--bind", baseband, "/tmp/baseband.raw"]
    if mic is not None:
        cmd += ["--bind", mic, "/tmp/mic.raw"]
    cmd += [binary]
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
    """Play a baseband into the emulator; return its last readouts: the
    ZZXC and ZZXV counters, and the ZZXS and ZZXM answers."""
    rx = None
    voice = None
    header = ""
    text = ""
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
            header = cat(port, "ZZXS;")
            text = cat(port, "ZZXM;")
            print(f"  {header} {text}", flush=True)
    finally:
        stop(emu)
    return rx, voice, header, text


def write_mic(path):
    """Write the microphone sound: 16-bit samples at MIC_RATE."""
    samples = []
    for n in range(MIC_RATE * MIC_SECONDS):
        t = n / MIC_RATE
        f0 = 120.0 + 40.0 * math.sin(2.0 * math.pi * 0.5 * t)
        v = sum(math.sin(2.0 * math.pi * f0 * h * t) / h for h in (1, 2, 3))
        samples.append(int(MIC_LEVEL * v))
    with open(path, "wb") as f:
        f.write(struct.pack(f"<{len(samples)}h", *samples))


def write_silence(path, seconds, rate):
    """Write a baseband of silence."""
    with open(path, "wb") as f:
        f.write(bytes(2 * int(seconds * rate)))


def to_receiver(tx_path, rx_path):
    """Take the 48 kHz baseband transmitted to the receiver's 24 kHz, the
    average of each pair of samples, with idle baseband around it."""
    with open(tx_path, "rb") as f:
        data = f.read()
    count = len(data) // 2
    tx = struct.unpack(f"<{count}h", data[:2 * count])
    rx = [(tx[i] + tx[i + 1]) // 2 for i in range(0, count - 1, 2)]
    idle = [0] * int(IDLE_SECONDS * 24000)
    rx = idle + rx + idle
    with open(rx_path, "wb") as f:
        f.write(struct.pack(f"<{len(rx)}h", *rx))
    return count


def transmit(binary, work):
    """Key the emulator in D-STAR with the microphone sound; return its last
    ZZXE counters. Its baseband is left in work/tmp/dstar_output.raw."""
    mic = f"{work}/mic.raw"
    quiet = f"{work}/quiet.raw"
    write_mic(mic)
    write_silence(quiet, 1, 24000)

    tx = None
    emu, pty = start(binary, work, quiet, mic)
    try:
        with serial.Serial(pty, 115200, timeout=0.2) as port:
            for command in ["ZZCL;", "ZM05;", f"ZC{TX_CALL};",
                            f"ZQ{TX_MESSAGE};", "TX1;"]:
                print(f"  {command:16s} -> {cat(port, command)}", flush=True)
            time.sleep(TX_SECONDS)
            print(f"  {'TX0;':16s} -> {cat(port, 'TX0;')}", flush=True)
            time.sleep(1.0)
            answer = cat(port, "ZZXE;")
            print(f"  {answer}", flush=True)
            tx = counters(answer, "ZZXE")
    finally:
        stop(emu)
    return tx


def check_transmit(binary, work):
    """Transmit, then receive the transmission; return whether all passed."""
    tx_work = f"{work}/tx"
    rx_work = f"{work}/tx_rx"
    os.makedirs(tx_work, exist_ok=True)
    os.makedirs(rx_work, exist_ok=True)

    print("transmit:", flush=True)
    tx = transmit(binary, tx_work)
    if (tx is None) or (len(tx) != 5):
        print("FAIL: no ZZXE readout; built with -Dcat_debug=true and D-STAR "
              "voice transmit?")
        return False

    sent, speech, silence, encoded, overruns = tx
    ok = check("transmit", [
        (f"voice frames sent {sent}", sent >= 100),
        (f"of which speech {speech}", speech >= sent * 9 // 10),
        (f"of which silence {silence}", silence <= sent // 10),
        (f"encoded {encoded}", encoded >= speech),
        (f"overruns {overruns}", overruns <= encoded // 20),
    ])

    baseband = f"{rx_work}/baseband.raw"
    samples = to_receiver(f"{tx_work}/tmp/dstar_output.raw", baseband)
    print(f"  {samples} samples transmitted", flush=True)

    print("transmission received:", flush=True)
    rx, voice, header, text = run(binary, rx_work, baseband)
    if (rx is None) or (voice is None) or (len(voice) != 7):
        print("FAIL: no ZZXC or ZZXV readout")
        return False

    message = text[5:-1] if text.startswith("ZZXM ") else ""
    fields = message.split()
    received_text = ""
    if len(fields) == 2:
        received_text = bytes.fromhex(fields[1]).rstrip(b"\0").decode(
            errors="replace")
    headers = rx[0]
    received, speech_rx, silence_rx, tones, bad, refused, decoded = voice
    ok &= check("transmission received", [
        (f"headers {headers}", headers >= 1),
        (f"header {header.strip()}",
         header.startswith("ZZXS 1 ") and header[7:].startswith(TX_CALL)),
        (f"text {received_text!r}", received_text.strip() == TX_MESSAGE),
        (f"voice frames {received}", received >= 100),
        (f"speech frames {speech_rx}", speech_rx >= received * 9 // 10),
        (f"silence {silence_rx}, tones {tones}, bad {bad}",
         bad <= received // 50),
    ])
    return ok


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

    rx, voice, _, _ = run(binary, work, baseband)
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
    ok &= check_transmit(binary, work)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
