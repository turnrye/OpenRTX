#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""TETRA reception check on the Linux emulator.

Synthetic TETRA signals, taken through the model of the CS7000-PLUS front
end by the tetra_baseband tool, are given to the emulator as its baseband.
The emulator is set to TETRA over CAT and its debug readouts are polled
while the signal plays, once for a trunked cell and once for direct mode.
The messages must reach the inbox, and tetra_capture.py must read a
recording of the baseband back.

Then an emulator in direct mode is keyed over CAT and sends a text. The
baseband it transmits goes through the same front end model, once as a
transmitter that follows the amplitude of the signal would send it and once
as a keyed one would, and a second emulator must hear the call and get the
text. The emulator needs to be built with -Dcat_debug=true.

Each run is in a bubblewrap sandbox with a private /tmp, where the emulator
looks for its baseband, so that runs do not disturb each other.

usage: tetra_emu_check.py <build dir> <work dir>
"""
import math
import os
import shutil
import subprocess
import sys
import time

import serial

POLL_PERIOD = 0.5
CAPTURE_SECONDS = 0.1
CAPTURE_BYTES = 9600  # 0.1 s of 16 bit samples at 48 kHz


def start(binary, work, name, baseband, mic=None):
    """Start the emulator with a baseband file; return it and its CAT port.

    mic is a file of 16 bit samples for its microphone, if it is to have one.
    """
    state = f"{work}/{name}_state"
    shutil.rmtree(state, ignore_errors=True)
    os.makedirs(state)
    tmp = f"{work}/{name}_tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    if mic is not None:
        shutil.copy(mic, f"{tmp}/mic.raw")
    pty = f"{work}/{name}_pty"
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
                           stderr=open(f"{work}/{name}.err", "w"), env=env,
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


def run(binary, work, name, baseband, settings, seconds):
    """Play a baseband into the emulator; return what its readouts showed."""
    seen = {"sync": False, "cell": "", "call": "", "traffic": False,
            "encrypted": False, "audio": [0] * 6, "blocks": 0, "inbox": "",
            "capture": 0}
    emu, pty = start(binary, work, name, baseband)
    try:
        with serial.Serial(pty, 115200, timeout=0.2) as port:
            print(f"{name}:", flush=True)
            for command in [settings, "ZA;", "ZM06;", "ZM;"]:
                print(f"  {command:32s} -> {cat(port, command)}", flush=True)
            for _ in range(int(seconds / POLL_PERIOD)):
                time.sleep(POLL_PERIOD)
                status = cat(port, "ZZTS;")
                receiver = cat(port, "ZZTC;")
                audio = cat(port, "ZZTA;")
                print(f"  {status} {receiver} {audio}", flush=True)
                fields = status.rstrip(";").split()
                if len(fields) != 8:
                    continue
                flags = fields[1]
                seen["sync"] |= flags[0] == "1"
                if flags[1] == "1":
                    seen["cell"] = " ".join(fields[2:5])
                if flags[2] == "1" and int(fields[5], 16) != 0:
                    seen["call"] = (f"{int(fields[5], 16)}>"
                                    f"{'G' if flags[3] == '1' else 'U'}"
                                    f"{int(fields[6], 16)}")
                seen["encrypted"] |= flags[4] == "1"
                seen["traffic"] |= flags[5] == "1"
                seen["audio"] = [int(v, 16)
                                 for v in audio.rstrip(";").split()[1:]]
                seen["blocks"] = int(receiver.split()[1], 16)
            seen["inbox"] = cat(port, "ZI;")
            print(f"  ZI; -> {seen['inbox']}", flush=True)
        seen["capture"] = capture(pty, f"{work}/{name}.s16")
    finally:
        stop(emu)
    return seen


def capture(pty, out):
    """Record the baseband with tetra_capture.py; return the bytes read."""
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                          "tetra_capture.py")
    if os.path.exists(out):
        os.remove(out)
    subprocess.run([sys.executable, script, "--seconds",
                    str(CAPTURE_SECONDS), pty, out], check=False)
    if not os.path.exists(out):
        return 0
    with open(out, "rb") as recording:
        data = recording.read()
    # A recording of a signal is not one value repeated
    return len(data) if len(set(data)) > 16 else 0


def inbox(answer):
    """Number of messages in the answer to ZI."""
    digits = answer.rstrip(";")[2:]
    return int(digits[:len(digits) // 2]) if digits.isdigit() else 0


def transmit(binary, build, work):
    """Key an emulator and send a text; return what it answered to ZS.

    Writes tx_polar.raw and tx_keyed.raw, the receive basebands of what it
    transmitted, in the work directory.
    """
    silence = f"{work}/silence.raw"
    with open(silence, "wb") as out:
        out.write(bytes(2 * 48000))
    text = "Hello from OpenRTX".encode().hex().upper()
    # The microphone of the emulator: a tone that wanders, 8 kHz
    with open(f"{work}/mic.raw", "wb") as out:
        out.write(b"".join(
            int(8000 * math.sin(n * (0.2 + 0.1 * math.sin(n / 900.0))))
            .to_bytes(2, "little", signed=True) for n in range(16000)))
    emu, pty = start(binary, work, "tx", silence, f"{work}/mic.raw")
    try:
        with serial.Serial(pty, 115200, timeout=0.2) as port:
            print("tx:", flush=True)
            # Identity 2002, group 5000, network 901/9999, direct mode
            for command in ["ZA0000200200005000090109999100;", "ZM05;",
                            "TX1;"]:
                print(f"  {command:32s} -> {cat(port, command)}", flush=True)
            time.sleep(3.0)
            cat(port, "TX0;")
            time.sleep(1.5)
            cat(port, "ZW0;")
            for at in range(0, len(text), 16):
                cat(port, f"ZW1{text[at:at + 16]};")
            sent = cat(port, "ZS5000;")
            print(f"  ZS5000; -> {sent}", flush=True)
            time.sleep(3.0)
    finally:
        stop(emu)

    output = f"{work}/tx_tmp/tetra_output.raw"
    for name, flags in (("polar", []), ("keyed", ["-k"])):
        subprocess.run([f"{build}/tetra_baseband", "-t", output, *flags,
                        f"{work}/tx_{name}.raw"], check=False)
    return sent


def heard(name, seen):
    """Conditions for the receiver of what the other emulator sent."""
    slots, bad, played, _, messages, _ = seen["audio"]
    return check(name, [
        ("synchronised", seen["sync"]),
        ("group call 2002>5000", seen["call"] == "2002>G5000"),
        (f"traffic slots {slots}", slots >= 30),
        (f"speech frames with bad parity {bad}", bad <= slots // 10),
        (f"speech frames played {played}", played >= 50),
        (f"messages {messages}", messages >= 1),
        (f"inbox {seen['inbox']}", inbox(seen["inbox"]) >= 1),
    ])


def check(name, conditions):
    """Print the outcome of each condition; return True if all hold."""
    ok = True
    for text, holds in conditions:
        print(f"  {'ok  ' if holds else 'FAIL'} {name}: {text}")
        ok &= holds
    return ok


def main():
    build = os.path.abspath(sys.argv[1])
    work = os.path.abspath(sys.argv[2])
    os.makedirs(work, exist_ok=True)
    binary = f"{build}/openrtx_linux"

    subprocess.run([f"{build}/tetra_baseband", "-m", "tmo", "-c", "150",
                    f"{work}/tmo.raw"], check=True)
    subprocess.run([f"{build}/tetra_baseband", "-m", "dmo", "-c", "-200",
                    f"{work}/dmo.raw"], check=True)

    # Trunked: identity 1001, group 5000, network 901/9999, own calls only
    tmo = run(binary, work, "tmo", f"{work}/tmo.raw",
              "ZA00001001000050000901099990" "00;", 14)
    # Direct: identity 2002, group 1001, network 262/1
    dmo = run(binary, work, "dmo", f"{work}/dmo.raw",
              "ZA00002002000010010262000011" "00;", 8)

    slots, bad, played, _, messages, retunes = tmo["audio"]
    ok = check("trunked", [
        ("synchronised", tmo["sync"]),
        ("cell 901/9999 colour 5", tmo["cell"] == "385 270F 05"),
        ("group call 2002>5000", tmo["call"] == "2002>G5000"),
        ("followed to the traffic channel", tmo["traffic"]),
        ("not encrypted", not tmo["encrypted"]),
        (f"traffic slots {slots}", slots >= 60),
        (f"speech frames with bad parity {bad}", bad <= slots // 10),
        (f"speech frames played {played}", played >= 100),
        (f"messages {messages}", messages >= 2),
        (f"changes of carrier {retunes}", retunes >= 2),
        (f"inbox {tmo['inbox']}", inbox(tmo["inbox"]) >= 2),
        (f"recording read back, {tmo['capture']} bytes",
         tmo["capture"] == CAPTURE_BYTES),
    ])
    slots, bad, played, _, messages, retunes = dmo["audio"]
    ok &= check("direct", [
        ("synchronised", dmo["sync"]),
        ("group call to 1001", dmo["call"].endswith(">G1001")),
        (f"traffic slots {slots}", slots >= 25),
        (f"messages {messages}", messages >= 2),
        ("no change of carrier", retunes == 0),
        (f"inbox {dmo['inbox']}", inbox(dmo["inbox"]) >= 2),
    ])

    # Direct mode transmission, emulator to emulator: the receiver has
    # identity 3003 and the same group
    sent = transmit(binary, build, work)
    ok &= check("transmit", [(f"text accepted, {sent}", sent != "?;")])
    for name in ("polar", "keyed"):
        seen = run(binary, work, f"rx_{name}", f"{work}/tx_{name}.raw",
                   "ZA0000300300005000090109999100;", 14)
        ok &= heard(f"heard, {name} transmitter", seen)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
