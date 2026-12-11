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
bursts it transmits go through the same front end model, once as a
transmitter that follows the amplitude of the signal would send them and
once as a keyed one would, and a second emulator must hear the call and get
the text.

Then two emulators share a direct mode channel, which the tetra_air tool
stands for, in step with both: each receives the bursts of the other, at
the time it sent them. One calls the group and the other hears it, they
take the talk in turns in that call, one sends the other a text that is
acknowledged, and one takes the channel from the other with an emergency
call. Every burst must lie in the slots of the one before it, and every
speech frame must be good.

Last, an emulator is a station on a trunked cell whose base station is the
tetra_swmi tool, in step with it: the tool writes the downlink into the
FIFO the emulator reads its baseband from, reads the bursts the emulator
sends, and answers them. The station must register and attach its group,
hear a group call, be granted the talk and be heard, send a text and get
the report of its delivery, receive one, leave a call whose release is
lost, and take and make an individual call. The base station must find
every burst in its slot and on the uplink frequency, and every speech frame
good.

The emulator needs to be built with -Dcat_debug=true.

Each run is in a bubblewrap sandbox with a private /tmp, where the emulator
looks for its baseband, so that runs do not disturb each other.

With TETRA_RX_PATH=c62 in the environment the signals go through the model
of the C62's receive path instead, the emulator receives with its
calibration, and only the reception is checked: the C62 does not transmit
TETRA.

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
    """Key an emulator alone on a channel, then have it send a text.

    Writes tx_polar.raw and tx_keyed.raw, the receive basebands of what it
    transmitted, in the work directory.
    """
    air = Air(binary, build, work, ["tx"])
    radio = air.radios[0]
    ok = True
    try:
        print("tx:", flush=True)
        # Identity 2002, group 5000, network 901/9999, direct mode
        for command in ["ZA0000200200005000090109999100;", "ZM06;", "TX1;"]:
            radio.cat(command)
        ok &= wait("tx", "talking", lambda: radio.state(Air.TALKING))
        ok &= wait("tx", "speech sent",
                   lambda: radio.station()["bursts"] >= 50)
        radio.cat("TX0;")
        ok &= wait("tx", "channel reserved after the talk",
                   lambda: radio.state(Air.HOLDING))
        sent = radio.send("Hello from OpenRTX", 5000)
        ok &= check("tx", [(f"text accepted, {sent}", sent != "?;")])
        ok &= wait("tx", "text sent when the channel is free",
                   lambda: radio.station()["delivered"] == 1, 60)
        time.sleep(1.0)
    finally:
        air.close()

    output = f"{work}/tx_tmp/tetra_uplink.raw"
    for name, flags in (("polar", []), ("keyed", ["-k"])):
        subprocess.run([f"{build}/tetra_baseband", "-t", output, *flags,
                        f"{work}/tx_{name}.raw"], check=False)
    return ok


def direct_pair(binary, build, work):
    """Two emulators on one direct mode channel."""
    air = Air(binary, build, work, ["a", "b"])
    a, b = air.radios
    ok = True
    try:
        print("pair:", flush=True)
        # Identities 2002 and 3003, group 5000, network 901/9999
        for radio, issi in ((a, 2002), (b, 3003)):
            radio.cat(f"ZA0000{issi}00005000090109999100;")
            radio.cat("ZM06;")

        def over(talker, listener, name):
            """One over: the talk taken, heard, and given back."""
            done = True
            before = listener.audio()[2]
            talker.cat("TX1;")
            done &= wait("pair", f"{talker.name} talks",
                         lambda: talker.state(Air.TALKING))
            done &= wait("pair", f"{listener.name} hears {name}",
                         lambda: listener.state(Air.LISTENING)
                         and listener.call() == name)
            done &= wait("pair", f"{listener.name} plays the speech",
                         lambda: listener.audio()[2] >= before + 50)
            talker.cat("TX0;")
            done &= wait("pair", f"{talker.name} keeps the channel reserved",
                         lambda: talker.state(Air.HOLDING))
            return done

        # The call, then the talk taken in turns while it is reserved
        ok &= over(a, b, "2002>G5000")
        ok &= over(b, a, "3003>G5000")
        ok &= over(a, b, "2002>G5000")
        ok &= over(b, a, "3003>G5000")
        requests = [radio.station()["call"] for radio in (a, b)]
        ok &= check("pair", [
            (f"requests for the talk sent: a {requests[0]}, b {requests[1]}",
             requests[0] >= 1 and requests[1] >= 2),
        ])

        # A text to the other unit, which acknowledges it, once the
        # reservation is over
        sent = a.send("Hello from OpenRTX", 3003)
        ok &= check("pair", [(f"text accepted, {sent}", sent != "?;")])
        ok &= wait("pair", "text acknowledged",
                   lambda: a.station()["delivered"] == 1, 90)
        ok &= wait("pair", "in the inbox of b",
                   lambda: inbox(cat(b.port, "ZI;")) >= 1, 10)

        # An emergency call takes the channel from the one who talks
        b.cat("ZZTP 3;")
        a.cat("TX1;")
        ok &= wait("pair", "a talks", lambda: a.state(Air.TALKING))
        ok &= wait("pair", "b hears it", lambda: b.state(Air.LISTENING))
        b.cat("TX1;")
        ok &= wait("pair", "b talks in its emergency call",
                   lambda: b.state(Air.TALKING))
        ok &= wait("pair", "a gave way and listens",
                   lambda: a.state(Air.LISTENING)
                   and a.call() == "3003>G5000")
        ok &= wait("pair", "a shows an emergency call", a.emergency, 10)
        a.cat("TX0;")
        b.cat("TX0;")
        ok &= wait("pair", "b keeps the channel reserved",
                   lambda: b.state(Air.HOLDING))

        for radio in (a, b):
            slots, bad, played, _, _, _ = radio.audio()
            ok &= check(f"pair {radio.name}", [
                (f"traffic slots {slots}", slots >= 60),
                (f"speech frames with bad parity {bad}", bad == 0),
                (f"speech frames played {played}", played >= 100),
            ])
    finally:
        air.close()

    stats = air.stats()
    print(f"  {stats}")
    ok &= check("pair", [
        (f"bursts sent {stats['bursts']}", min(stats["bursts"]) >= 100),
        ("every burst in the slots of the one before",
         stats["offgrid"] == 0),
    ])
    return ok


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


class Radio:
    """An emulator whose TETRA station is polled over CAT."""

    def __init__(self, binary, work, name, baseband):
        self.name = name
        self.emu, self.pty = start(binary, work, name, baseband,
                                   f"{work}/mic.raw")
        self.port = serial.Serial(self.pty, 115200, timeout=0.2)

    def close(self):
        self.port.close()
        stop(self.emu)

    def cat(self, command):
        answer = cat(self.port, command)
        print(f"  {self.name}: {command:34s} -> {answer}", flush=True)
        return answer

    def ask(self, command):
        """The fields of a readout. The RTX thread answers between two
        blocks of baseband, and may be late for it: ask again."""
        for _ in range(10):
            answer = cat(self.port, command)
            if answer not in ("?;", ""):
                return answer.rstrip(";").split()
        return []

    def station(self):
        """The station's readout: state, delivery, attached, talking, call
        (in direct mode the requests for the channel), bursts, speech
        frames, texts delivered."""
        fields = self.ask("ZZTM;")
        if len(fields) != 7:
            return None
        flags = fields[1]
        return {"state": int(flags[0], 16), "delivery": int(flags[1], 16),
                "attached": flags[2] == "1", "talking": flags[3] == "1",
                "call": int(fields[2], 16), "bursts": int(fields[3], 16),
                "speech": int(fields[4], 16),
                "delivered": int(fields[5], 16),
                "dynamic": int(fields[6], 16)}

    def audio(self):
        """Traffic slots, bad frames, played, concealed, messages, carrier
        changes."""
        fields = self.ask("ZZTA;")[1:]
        return [int(v, 16) for v in fields] if len(fields) == 6 else [0] * 6

    def emergency(self):
        """True while the call heard is an emergency call."""
        fields = self.ask("ZZTS;")
        return len(fields) == 8 and fields[1][2] == "1" and fields[1][6] == "1"

    def call(self):
        """The call heard, as 2002>G5000, or nothing."""
        fields = self.ask("ZZTS;")
        if len(fields) != 8 or fields[1][2] != "1":
            return ""
        return (f"{int(fields[5], 16)}>{'G' if fields[1][3] == '1' else 'U'}"
                f"{int(fields[6], 16)}")

    def state(self, wanted):
        station = self.station()
        return station is not None and station["state"] == wanted

    def send(self, text, dst):
        """Give a text to send; return the answer."""
        data = text.encode().hex().upper()
        cat(self.port, "ZW0;")
        for at in range(0, len(data), 16):
            cat(self.port, f"ZW1{data[at:at + 16]};")
        return self.cat(f"ZS{dst};")


def wait(name, what, holds, seconds=30):
    """Poll until a condition holds; print and return whether it did."""
    deadline = time.time() + seconds
    ok = False
    while time.time() < deadline and not ok:
        time.sleep(POLL_PERIOD)
        try:
            ok = bool(holds())
        except (TypeError, IndexError, ValueError):
            ok = False
    print(f"  {'ok  ' if ok else 'FAIL'} {name}: {what}", flush=True)
    return ok


def make_fifo(path):
    """Make a FIFO, in place of what was there."""
    if os.path.lexists(path):
        os.remove(path)
    os.mkfifo(path)
    return path


def end(tool):
    """Stop a tool that feeds emulators."""
    tool.terminate()
    try:
        tool.wait(5)
    except subprocess.TimeoutExpired:
        tool.kill()


def microphone(work):
    """The microphone of the emulators: a tone that wanders, 8 kHz."""
    with open(f"{work}/mic.raw", "wb") as out:
        out.write(b"".join(
            int(8000 * math.sin(n * (0.2 + 0.1 * math.sin(n / 900.0))))
            .to_bytes(2, "little", signed=True) for n in range(16000)))


class Air:
    """Emulators on one direct mode channel, which tetra_air stands for."""

    # States of TETRA::DirectStation
    IDLE, TALKING, HOLDING, LISTENING = 0, 2, 4, 6

    def __init__(self, binary, build, work, names):
        self.log = f"{work}/{names[0]}_air.log"
        open(self.log, "w").close()
        command = [f"{build}/tetra_air", "-l", self.log]
        fifos = []
        for name in names:
            fifos.append(make_fifo(f"{work}/{name}.fifo"))
            command += ["-r", fifos[-1], "-u",
                        f"{work}/{name}_tmp/tetra_uplink.raw"]
        self.tool = subprocess.Popen(command)
        self.radios = [Radio(binary, work, name, fifo)
                       for name, fifo in zip(names, fifos)]

    def close(self):
        for radio in self.radios:
            radio.close()
        end(self.tool)

    def heard(self, text):
        """Lines of the channel's log with a text in them."""
        with open(self.log) as log:
            return [line for line in log if text in line]

    def stats(self):
        """The last statistics of the channel: the tool writes them when
        the emulators are gone."""
        fields = self.heard("stats ")[-1].split()
        bursts = [int(fields[i + 1]) for i, field in enumerate(fields)
                  if field == "bursts"]
        return {"bursts": bursts,
                "offgrid": int(fields[fields.index("offgrid") + 1]),
                "collided": int(fields[fields.index("collided") + 1])}


class Cell(Radio):
    """An emulator as a station on the cell of tetra_swmi."""

    # States of TETRA::Mobile
    IDLE, RINGING, IN_CALL, TALKING = 3, 5, 7, 9

    def __init__(self, binary, build, work):
        fifo = make_fifo(f"{work}/cell.fifo")
        self.commands = f"{work}/cell.cmd"
        open(self.commands, "w").close()
        self.log = f"{work}/cell.log"
        open(self.log, "w").close()
        self.swmi = subprocess.Popen(
            [f"{build}/tetra_swmi", "-d", fifo, "-u",
             f"{work}/cell_tmp/tetra_uplink.raw", "-c", self.commands,
             "-l", self.log])
        super().__init__(binary, work, "cell", fifo)

    def close(self):
        super().close()
        end(self.swmi)

    def tell(self, line):
        """Give the base station a command."""
        print(f"  cell: {line}", flush=True)
        with open(self.commands, "a") as out:
            out.write(line + "\n")

    def heard(self, text):
        """Lines of the base station's log with a text in them."""
        with open(self.log) as log:
            return [line for line in log if text in line]

    def wait(self, what, holds, seconds=30):
        return wait("cell", what, holds, seconds)


def trunked_station(binary, build, work):
    """A station on a cell, the base station in step with it."""
    cell = Cell(binary, build, work)
    ok = True
    try:
        print("cell:", flush=True)
        # Identity 1001, group 5000, network 901/9999
        for command in ["ZA0000100100005000090109999000;", "ZM06;"]:
            cell.cat(command)
        ok &= cell.wait("registered, group attached",
                        lambda: cell.station()["attached"]
                        and cell.state(Cell.IDLE))
        ok &= cell.wait("the cell heard the registration and attachment",
                        lambda: cell.heard("location 1001")
                        and cell.heard("attach 1001"), 5)

        # A group call from 2002, with speech
        cell.tell("groupcall 2002 100")
        ok &= cell.wait("in the group call 2002>G5000",
                        lambda: cell.state(Cell.IN_CALL)
                        and "0007D2 001388" in cat(cell.port, "ZZTS;"))
        ok &= cell.wait("its speech sent", lambda: cell.heard("speech sent"))
        slots, bad, played, _, _, _ = cell.audio()
        ok &= check("cell", [
            (f"traffic slots {slots}", slots >= 45),
            (f"speech frames with bad parity {bad}", bad == 0),
            (f"speech frames played {played}", played >= 90),
        ])

        # Key up in it: the talk is asked, granted, used and given back
        cell.cat("TX1;")
        ok &= cell.wait("granted the talk",
                        lambda: cell.station()["talking"]
                        and cell.state(Cell.TALKING))
        ok &= cell.wait("speech sent to the cell",
                        lambda: cell.station()["speech"] >= 60)
        cell.cat("TX0;")
        ok &= cell.wait("the talk given back",
                        lambda: cell.heard("ceased 1001")
                        and cell.state(Cell.IN_CALL))
        ok &= check("cell", [("the cell heard the demand",
                              bool(cell.heard("demand 1001")))])
        cell.tell("release")
        ok &= cell.wait("call released", lambda: cell.state(Cell.IDLE))

        # A text to 2002, and the report of its delivery
        sent = cell.send("Hello from OpenRTX", 2002)
        ok &= check("cell", [(f"text accepted, {sent}", sent != "?;")])
        ok &= cell.wait("the cell got the text", lambda: cell.heard(
            "text 1001 to 2002 ref 1: Hello from OpenRTX"))
        ok &= cell.wait("delivery reported",
                        lambda: cell.station()["delivered"] == 1)

        # A text from 2002, then one whose receipt 2002 wants reported
        cell.tell("text 2002 Hello mobile")
        ok &= cell.wait("text received", lambda: cell.audio()[4] >= 1)
        ok &= cell.wait("in the inbox",
                        lambda: inbox(cat(cell.port, "ZI;")) >= 1, 10)
        cell.tell("ask 2002 Got it?")
        ok &= cell.wait("second text received",
                        lambda: cell.audio()[4] >= 2)
        ok &= cell.wait("its receipt reported to the cell",
                        lambda: cell.heard("first 821000"), 20)

        # A group of the scan list, and one the cell assigns: their calls
        # are heard, the call of a group that is neither is not
        cell.cat("ZJ100007000;")
        ok &= cell.wait("registered with the scan list",
                        lambda: len(cell.heard("location 1001")) == 2
                        and cell.state(Cell.IDLE))
        cell.tell("assign 6000 0")
        ok &= cell.wait("group 6000 assigned by the cell",
                        lambda: cell.station()["dynamic"] == 6000
                        and cell.heard("groupack 1001"))
        for group, heard in ((8000, False), (7000, True), (6000, True)):
            spoken = len(cell.heard("speech sent"))
            cell.tell(f"callto {group} 2002")
            if heard:
                ok &= cell.wait(f"call to group {group} heard",
                                lambda: cell.call() == f"2002>G{group}")
            cell.wait("its speech sent",
                      lambda: len(cell.heard("speech sent")) > spoken)
            if not heard:
                ok &= check("cell", [(f"call to group {group} not ours",
                                      cell.call() == "")])
            # The receiver takes a moment to be back on the main carrier
            cell.tell("release")
            ok &= cell.wait("back from the call", lambda: cell.call() == "")
            time.sleep(8.0)
        cell.tell("assign 6000 1")
        ok &= cell.wait("group 6000 taken back",
                        lambda: cell.station()["dynamic"] == 0)

        # An emergency call to our group
        cell.tell("priority 15")
        cell.tell("groupcall 2002 40")
        ok &= cell.wait("emergency call shown", cell.emergency)
        cell.tell("priority 0")
        cell.tell("release")
        ok &= cell.wait("call released", lambda: cell.state(Cell.IDLE))

        # A call whose release is lost: the station leaves it once it has
        # been quiet for 10 s, of the cell's baseband, which goes slower
        # than the wall clock, back to the main carrier, where it registers
        # again
        spoken = len(cell.heard("speech sent"))
        cell.tell("groupcall 2002 100")
        ok &= cell.wait("in the call 2002>G5000",
                        lambda: cell.call() == "2002>G5000")
        ok &= cell.wait("its speech sent",
                        lambda: len(cell.heard("speech sent")) > spoken)
        moves = cell.audio()[5]
        attached = len(cell.heard("attach 1001"))
        cell.tell("drop")
        ok &= cell.wait("the call left, its release lost",
                        lambda: cell.audio()[5] > moves, 90)
        ok &= cell.wait("registered and idle on the cell again",
                        lambda: len(cell.heard("attach 1001")) > attached
                        and cell.state(Cell.IDLE))
        time.sleep(4.0)

        # An individual call from 2002: the PTT answers it
        cell.tell("ring 2002")
        ok &= cell.wait("individual call rings",
                        lambda: cell.state(Cell.RINGING))
        cell.cat("TX1;")
        ok &= cell.wait("answered", lambda: cell.heard("answer 1001")
                        and cell.state(Cell.IN_CALL))
        cell.cat("TX0;")
        before = cell.audio()[2]
        cell.tell("speech 60")
        ok &= cell.wait("the caller heard",
                        lambda: cell.audio()[2] >= before + 50)
        cell.cat("ZZTH;")
        ok &= cell.wait("hung up", lambda: cell.heard("disconnect 1001")
                        and cell.state(Cell.IDLE))

        # An individual call to 2002
        registrations = len(cell.heard("location 1001"))
        cell.cat("ZA0000100100002002090109999010;")
        ok &= cell.wait("registered again",
                        lambda: len(cell.heard("location 1001"))
                        > registrations and cell.state(Cell.IDLE))
        cell.cat("TX1;")
        ok &= cell.wait("call to 2002 connected", lambda: cell.heard(
            "setup 1001 to 2002 unit") and cell.state(Cell.TALKING))
        spoken = cell.station()["speech"]
        ok &= cell.wait("speech sent in it",
                        lambda: cell.station()["speech"] >= spoken + 40)
        cell.cat("TX0;")
        ok &= cell.wait("the talk given back",
                        lambda: len(cell.heard("ceased 1001")) == 2)
        cell.cat("ZZTH;")
        ok &= cell.wait("hung up",
                        lambda: len(cell.heard("disconnect 1001")) == 2
                        and cell.state(Cell.IDLE))

        # The cell tells of a neighbour, then goes off the air: the
        # station looks for it there, and registers when it is back
        cell.tell("neighbour 3720")
        time.sleep(4.0)
        moves = cell.audio()[5]
        registrations = len(cell.heard("location 1001"))
        cell.tell("silent 1")
        ok &= cell.wait("the neighbour cell tried",
                        lambda: cell.audio()[5] > moves, 60)
        cell.tell("silent 0")
        ok &= cell.wait("registered on the cell found",
                        lambda: len(cell.heard("location 1001"))
                        > registrations and cell.state(Cell.IDLE))

        # What the base station made of the uplink
        cell.tell("stats")
        ok &= cell.wait("statistics of the cell",
                        lambda: cell.heard(" stats "), 10)
        fields = cell.heard(" stats ")[-1].split()
        stats = dict(zip(fields[2::2], fields[3::2]))
        print(f"  {' '.join(fields[1:])}")
        ok &= check("cell", [
            (f"bursts heard {stats['bursts']}", int(stats["bursts"]) >= 60),
            ("every burst in its slot", stats["mistimed"] == "0"),
            (f"worst timing {stats['worst']} samples",
             abs(float(stats["worst"])) <= 1.0),
            ("every burst on the uplink frequency",
             stats["offfrequency"] == "0"),
            (f"speech frames heard {stats['frames']}",
             int(stats["frames"]) >= 100),
            (f"of which bad {stats['bad']}", stats["bad"] == "0"),
        ])
        cell.tell("quit")
    finally:
        cell.close()
    return ok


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
    c62 = os.environ.get("TETRA_RX_PATH") == "c62"
    radio = ["-R", "c62"] if c62 else []

    subprocess.run([f"{build}/tetra_baseband", *radio, "-m", "tmo", "-c",
                    "150", f"{work}/tmo.raw"], check=True)
    subprocess.run([f"{build}/tetra_baseband", *radio, "-m", "tmo", "-c",
                    "150", "-d", "0", f"{work}/tmo_single.raw"], check=True)
    subprocess.run([f"{build}/tetra_baseband", *radio, "-m", "dmo", "-c",
                    "-200", f"{work}/dmo.raw"], check=True)

    # Trunked: identity 1001, group 5000, network 901/9999, own calls only
    tmo = run(binary, work, "tmo", f"{work}/tmo.raw",
              "ZA00001001000050000901099990" "00;", 14)
    # The same cell with the call on its main carrier
    single = run(binary, work, "tmo_single", f"{work}/tmo_single.raw",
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
    slots, bad, played, _, messages, retunes = single["audio"]
    ok &= check("single carrier", [
        ("group call 2002>5000", single["call"] == "2002>G5000"),
        (f"traffic slots {slots}", slots >= 60),
        (f"speech frames with bad parity {bad}", bad <= slots // 10),
        (f"speech frames played {played}", played >= 100),
        (f"messages {messages}", messages >= 2),
        ("no change of carrier", retunes == 0),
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

    if c62:
        print("  skip transmission: the C62 receives only")
        print("PASS" if ok else "FAIL")
        return 0 if ok else 1

    # Direct mode transmission, emulator to emulator: the receiver has
    # identity 3003 and the same group
    microphone(work)
    ok &= transmit(binary, build, work)
    for name in ("polar", "keyed"):
        seen = run(binary, work, f"rx_{name}", f"{work}/tx_{name}.raw",
                   "ZA0000300300005000090109999100;", 20)
        ok &= heard(f"heard, {name} transmitter", seen)

    ok &= direct_pair(binary, build, work)
    ok &= trunked_station(binary, build, work)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
