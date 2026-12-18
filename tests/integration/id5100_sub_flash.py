#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The SUB CPU's update through the main unit, in QEMU (sub_update.md).

The main unit (openrtx_id5100_main_full.bin) runs in the id5100-rx610 QEMU
machine with its SUB stand-in's loader mode (-M sub-loader=, qemu-id5100
patch 17): FB 02 FE, or a reset with no application, hands the port-H link
to a model of Icom's boot block loader here, a byte at a time. The model
runs the loader's handshake as its code does (0x127C, 0x13EA: "ICOM3484S",
00, the key, the generation code, the version, the length, the descramble),
erases 0x4000-0x17FFF, and then, if what it was sent is OpenRTX's RAM
flasher (sub_flasher_blob.h), plays that flasher's protocol on a flash
model. It records what a SUB must never be sent: a program below 0x4000 or
over bytes not erased, a command 08, a byte sent while the SUB asks to send
(the loader drops it), and the order pages are written in. No Icom bytes:
the boot block area is a pattern, the image a dummy one.

Checked, in OUT/report.txt:
  - subfw check reads the application's hello; subfw probe runs the
    loader's handshake up to the length and erases nothing;
  - a full subfw write of a dummy image (W lines from here; and through the
    flasher CLI's id5100 flash-sub --check, then --write, when FLASHER_CLI is set): the
    flash holds the image, pages in order, the signature page last, the
    boot block untouched, nothing dropped, no 08, nothing below 0x4000;
  - a session ABORTed mid-way leaves no signature: the SUB comes up in the
    loader, subfw check gets no hello, and the next write recovers it;
  - the 34 84 01 relay: AA, then the PC runs the loader's handshake,
    uploads the flasher and gets its HELLO answered, through the main;
    an "ERROR" from the loader ends the relay with a reset of the main.

Environment:
  MAIN_IMAGE  main full image (openrtx_id5100_main_full.bin)
  QEMU_RX     qemu-system-rx with the id5100-rx610 machine and sub-loader
  OUT         output directory (default: ./id5100_sub_flash)
  PORT_BASE   first of the three TCP ports (default: 7055)
  MAIN_ICOUNT -icount (default: shift=4)
  FLASHER_CLI openrtx-flasher's cli/dist/openrtx-flasher.mjs (optional)
  SUB_IMAGE   a SUB image to write instead of the dummy one: a whole 96 KB flash
              image (only 0x4000-0x17FFF is used) or the 80 KB area; for a local
              run with the e7 updater's image (never commit its bytes)
  NODE        node (default: from PATH)

usage: MAIN_IMAGE=... QEMU_RX=... tests/integration/id5100_sub_flash.py
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
MAIN_IMAGE = os.environ["MAIN_IMAGE"]
QEMU_RX = os.environ["QEMU_RX"]
OUT = os.path.abspath(os.environ.get("OUT", "id5100_sub_flash"))
PORT_BASE = int(os.environ.get("PORT_BASE", "7055"))
CONSOLE_PORT, LOADER_PORT = PORT_BASE + 1, PORT_BASE + 2
MAIN_ICOUNT = os.environ.get("MAIN_ICOUNT", "shift=4")
FLASHER_CLI = os.environ.get("FLASHER_CLI")
SUB_IMAGE = os.environ.get("SUB_IMAGE")
NODE = os.environ.get("NODE", shutil.which("node") or "node")
MON = os.path.join(OUT, "monitor.sock")

APP, END, SIG_PAGE = 0x4000, 0x18000, 0x17F00
SIG = b"Icom Inc\x00"

results = []


def check(what, ok, detail=""):
    results.append((what, bool(ok), detail))
    print(("PASS " if ok else "FAIL ") + what + (f"  ({detail})" if detail and not ok else ""), flush=True)


def flasher_blob():
    """OpenRTX's RAM flasher, from the header the main unit is built with."""
    text = open(os.path.join(ROOT, "platform/targets/ID5100_main/sub_flasher_blob.h")).read()
    body = text[text.index("{", text.index("subFlasherBlob")) + 1:text.index("};")]
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", body))


def crc16(data, c=0xFFFF):
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def test_image():
    """SUB_IMAGE's application area, or the dummy one."""
    if not SUB_IMAGE:
        return dummy_image()
    data = open(SUB_IMAGE, "rb").read()
    return data[APP:END] if len(data) == END else data


def dummy_image():
    """A signed application area: a reset vector, code-like bytes, a gap."""
    img = bytearray(b"\xFF" * (END - APP))
    img[0:4] = (0x41D6).to_bytes(4, "big")
    for i in range(4, 0x1700):
        img[i] = ((i * 29) ^ (i >> 7)) & 0xFF
    for i in range(0x8000, 0x8123):
        img[i] = (i * 3) & 0xFF
    img[0x17FF0 - APP:0x17FF9 - APP] = SIG
    img[0x17FFC - APP:0x18000 - APP] = (APP).to_bytes(4, "big")
    return bytes(img)


# ---- the SUB: Icom's loader and OpenRTX's RAM flasher, modelled ---------------------

class SubModel:
    """The SUB behind QEMU's sub-loader chardev (events 'B' 'D' 'R' 'L'; it sends 'B' 'A')."""

    def __init__(self, sock, blob):
        self.sock = sock
        self.blob = blob
        self.lock = threading.Lock()
        self.flash = bytearray(b"\xFF" * END)
        for i in range(APP):
            self.flash[i] = (i * 7 + 3) & 0xFF
        self.boot = bytes(self.flash[:APP])
        old = dummy_image()
        self.flash[APP:] = bytes(b ^ 0x5A if b != 0xFF else 0xFF for b in old)  # another app
        self.flash[0x17FF0:0x17FF9] = SIG
        self.flash[0x17FFC:0x18000] = (APP).to_bytes(4, "big")
        self.violations = []
        self.pages = []          # pages programmed, in order, all sessions
        self.from_main = bytearray()
        self.mode = "app"
        self.events = []
        self.loader_entries = 0
        self.erases = 0
        self.reset_loader()
        self.stop = False
        self.last = time.time()
        threading.Thread(target=self.run, daemon=True).start()
        threading.Thread(target=self.watch, daemon=True).start()
        self.send_app()

    def signed(self):
        return self.flash[0x17FF0:0x17FF9] == SIG

    def send_app(self):
        self.sock.sendall(b"A" + bytes([1 if self.signed() else 0]))

    def say(self, data):
        self.sock.sendall(b"".join(b"B" + bytes([x]) for x in data))

    def reset_loader(self):
        self.window = b""
        self.synced = False
        self.state = 0
        self.ram = bytearray()
        self.cmd = bytearray()

    def watch(self):
        """0x1244: about two seconds without a handshake byte, then ERROR and a hang."""
        while not self.stop:
            time.sleep(0.1)
            with self.lock:
                if self.mode == "loader" and self.synced and time.time() - self.last > 2.0:
                    self.events.append("loader timeout: ERROR")
                    self.say(b"ERROR")
                    self.mode = "hung"

    def run(self):
        buf = b""
        while not self.stop:
            try:
                data = self.sock.recv(4096)
            except OSError:
                return
            if not data:
                return
            buf += data
            while len(buf) >= 2:
                kind, b = chr(buf[0]), buf[1]
                buf = buf[2:]
                with self.lock:
                    self.event(kind, b)

    def event(self, kind, b):
        if kind == "R":
            self.events.append("reset")
            self.mode = "app" if self.signed() else "reset"
            self.reset_loader()
        elif kind == "L":
            self.events.append("loader" + (" (no app)" if b else ""))
            self.loader_entries += 1
            self.mode = "loader"
            self.reset_loader()
        elif kind == "D":
            self.violations.append(f"byte {b:02X} sent while the SUB asked to send: dropped")
        elif kind == "B":
            self.last = time.time()
            self.from_main.append(b)
            if self.mode == "loader":
                self.loader_byte(b)
            elif self.mode == "flasher":
                self.flasher_byte(b)

    def refuse(self):
        self.say(b"\xFF" + b"ERROR")
        self.mode = "hung"

    def loader_byte(self, b):
        if not self.synced:
            self.window = (self.window + bytes([b]))[-9:]
            if self.window == b"ICOM3484S":
                self.synced = True
                self.state = 0
                self.say(b"\x55")
            return
        if self.state == 0:
            if b == 0:
                self.say(b"\x00")
                self.state = 1
        elif self.state == 1:
            self.key = b
            self.say(bytes([~b & 0xFF]))
            self.state = 2
        elif self.state == 2:
            self.key ^= b
            self.counter = 0x54
            if b not in (0x63, 0x1E):
                self.refuse()
                return
            self.say(b"\xAA")
            self.ver = 0
            self.state = 3
        elif self.state == 3:
            self.ver += 1
            if self.ver == 8:
                self.say(b"\xAA")
                self.state = 4
        elif self.state == 4:
            self.len_hi = b
            self.state = 5
        elif self.state == 5:
            self.length = (self.len_hi << 8) | b
            self.say(bytes([self.len_hi, b]))
            self.ram = bytearray()
            self.state = 6
        elif self.state == 6:
            plain = b ^ ((self.key + self.counter) & 0xFF)
            self.key = plain
            self.counter = (self.counter + 1) & 0xFF
            self.ram.append(plain)
            if len(self.ram) >= self.length:
                self.downloaded()

    def downloaded(self):
        if self.length > 0x500:
            self.violations.append("download over the loader's erase table")
        self.flash[APP:END] = b"\xFF" * (END - APP)
        self.erases += 1
        self.send_app()
        self.say(b"\xAA")
        self.mode = "flasher" if bytes(self.ram) == self.blob else "hung"
        if self.mode == "hung":
            self.violations.append("the loader was sent something other than OpenRTX's flasher")
        self.cmd = bytearray()

    def reply(self, op, status, data=b""):
        body = bytes([op, status]) + data
        c = crc16(body)
        self.say(b"\x5A" + body + bytes([c >> 8, c & 0xFF]))

    def flasher_byte(self, b):
        if not self.cmd and b != 0xA5:
            return
        self.cmd.append(b)
        if len(self.cmd) < 2:
            return
        op = self.cmd[1]
        if op == 0x08:
            self.violations.append("a command 08")
        args = {0x01: 0, 0x02: 3 + 256, 0x03: 6}.get(op)
        if args is None:
            self.reply(op, 0x06)
            self.cmd = bytearray()
            return
        if len(self.cmd) < 2 + args + 2:
            return
        c = bytes(self.cmd[1:])
        self.cmd = bytearray()
        if crc16(c) != 0:
            self.reply(op, 0x01)
            return
        a = int.from_bytes(c[1:4], "big") if args else 0
        if op == 0x01:
            self.reply(op, 0, b"ORTX\x01\x00")
        elif op == 0x02:
            self.reply(op, self.program(a, c[4:4 + 256]))
        else:
            end = int.from_bytes(c[4:7], "big")
            if a >= end or end > END:
                self.reply(op, 0x02)
            else:
                self.reply(op, 0, zlib.crc32(bytes(self.flash[a:end])).to_bytes(4, "big"))

    def program(self, a, data):
        if a < APP:
            self.violations.append(f"a program at 0x{a:05X}, below 0x4000")
        if a < APP or a >= END or a % 256:
            return 0x02
        if any(x != 0xFF for x in self.flash[a:a + 256]):
            self.violations.append(f"a program at 0x{a:05X} over bytes not erased")
            return 0x03
        self.flash[a:a + 256] = data
        self.pages.append(a)
        if a == SIG_PAGE:
            self.send_app()
        return 0


# ---- QEMU and the console ---------------------------------------------------------------

class Console:
    def __init__(self, port):
        for _ in range(100):
            try:
                self.s = socket.create_connection(("127.0.0.1", port))
                break
            except OSError:
                time.sleep(0.1)
        self.s.settimeout(0.2)
        self.buf = b""
        self.log = open(os.path.join(OUT, "console.txt"), "ab")

    def read(self):
        try:
            data = self.s.recv(65536)
        except socket.timeout:
            return
        self.log.write(data)
        self.log.flush()
        self.buf += data

    def line(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                return line.decode("latin-1").strip()
            self.read()
        return None

    def answer(self, prefixes, timeout):
        end = time.time() + timeout
        while time.time() < end:
            line = self.line(max(0.05, end - time.time()))
            if line is None:
                return None
            if line == "?" or any(line.startswith(p) for p in prefixes):
                return line
        return None

    def close(self):
        self.s.close()

    def send(self, text):
        self.s.sendall(text.encode() + b"\r")

    def raw(self, data):
        self.s.sendall(data)

    def byte(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if self.buf:
                b, self.buf = self.buf[0], self.buf[1:]
                return b
            self.read()
        return None

    def drain(self, t=0.5):
        end = time.time() + t
        while time.time() < end:
            self.read()
        self.buf = b""


def start_qemu():
    for p in (MON,):
        if os.path.exists(p):
            os.unlink(p)
    loader = socket.socket()
    loader.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    loader.bind(("127.0.0.1", LOADER_PORT))
    loader.listen(1)
    machine = (f"id5100-rx610,sub-log={OUT}/sub.log,pin-p3=0x83,pin-p8=0x0C,sub-loader=subl")
    proc = subprocess.Popen(
        [QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none", "-icount", MAIN_ICOUNT,
         "-monitor", f"unix:{MON},server,nowait",
         "-chardev", f"socket,id=subl,host=127.0.0.1,port={LOADER_PORT}"]
        + ["-serial", "null"] * 5 + ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"],
        stdout=open(os.path.join(OUT, "qemu.txt"), "w"), stderr=subprocess.STDOUT)
    loader.settimeout(10)
    conn, _ = loader.accept()
    return proc, conn


def monitor(cmd):
    s = socket.socket(socket.AF_UNIX)
    s.connect(MON)
    s.sendall(cmd.encode() + b"\n")
    time.sleep(0.3)
    s.close()


def write_session(con, img, abort_after=None):
    """subfw CCCCCCCC, the lines, END; returns the answers."""
    crc = zlib.crc32(img)
    con.send(f"subfw {crc:08X}")
    ready = con.answer(["SUBFW READY", "SUBFW ERR"], 40)
    if not ready or not ready.startswith("SUBFW READY"):
        return ready, None
    sent = 0
    for off in range(0, len(img), 64):
        data = img[off:off + 64]
        if data == b"\xFF" * 64:
            continue
        if abort_after is not None and sent == abort_after:
            con.send("ABORT")
            return ready, con.answer(["SUBFW ABORTED", "SUBFW ERR"], 20)
        addr = APP + off
        con.send(f"W {addr:05X} {data.hex().upper()} {crc16(data):04X}")
        ok = con.answer([f"OK {addr:05X}", f"ERR {addr:05X}", "SUBFW ERR"], 10)
        if ok != f"OK {addr:05X}":
            return ready, ok
        sent += 1
    con.send("END")
    return ready, con.answer(["SUBFW DONE", "SUBFW ERR"], 60)


def session_ok(sub, img, pages_before, label):
    pages = sub.pages[pages_before:]
    check(f"{label}: the flash holds the image", bytes(sub.flash[APP:END]) == img)
    check(f"{label}: pages in order, the signature page last",
          pages == sorted(pages) and pages and pages[-1] == SIG_PAGE, str(pages[-3:]))
    check(f"{label}: erased pages left alone",
          all(any(b != 0xFF for b in img[p - APP:p - APP + 256]) for p in pages))


def relay_handshake(con, blob):
    """Through 34 84 01: the loader's handshake and our flasher, then its HELLO."""
    con.drain()
    con.raw(b"\x34\x84\x01")
    got = [con.byte(5)]
    con.raw(b"ICOM3484S")
    got.append(con.byte(5))
    for out in (0x00, 0x5A, 0x63):
        con.raw(bytes([out]))
        got.append(con.byte(5))
    con.raw(b"0.00-000")
    got.append(con.byte(5))
    con.raw(bytes([len(blob) >> 8, len(blob) & 0xFF]))
    got += [con.byte(5), con.byte(5)]
    key, counter, enc = 0x5A ^ 0x63, 0x54, bytearray()
    for b in blob:
        enc.append(b ^ ((key + counter) & 0xFF))
        key, counter = b, (counter + 1) & 0xFF
    con.raw(bytes(enc))
    got.append(con.byte(30))  # the erase
    hello = bytes([0x01]) + bytes([crc16(b"\x01") >> 8, crc16(b"\x01") & 0xFF])
    con.raw(b"\xA5" + hello)
    reply = bytes(filter(lambda x: x is not None, (con.byte(5) for _ in range(11))))
    return got, reply


def main():
    os.makedirs(OUT, exist_ok=True)
    open(os.path.join(OUT, "console.txt"), "wb").close()
    blob = flasher_blob()
    img = test_image()
    proc, conn = start_qemu()
    sub = SubModel(conn, blob)
    try:
        con = Console(CONSOLE_PORT)
        con.answer(["ID-5100 main"], 10)
        time.sleep(3)  # the first tune, the SUB's ping and register image
        con.drain()

        con.send("subfw check")
        a = con.answer(["SUBFW CHECK", "SUBFW ERR"], 10)
        check("subfw check reads the application's hello", a == "SUBFW CHECK APP 3.01-E00/1.00-E00", a)

        # 0: the probe: the loader's handshake up to the length, then a reset; nothing erased
        erases = sub.erases
        con.send("subfw probe trace gap 300")
        lines = []
        while True:
            a = con.line(15)
            if a is None or a.startswith("SUBFW PROBE ") or a == "?":
                break
            lines.append(a)
        check("subfw probe: the loader's handshake, no erase, the application back",
              a == "SUBFW PROBE OK APP 3.01-E00/1.00-E00" and sub.erases == erases and sub.signed(), a)
        trace = "\n".join(lines)
        open(os.path.join(OUT, "probe_trace.txt"), "w").write(trace + "\n" + str(a) + "\n")
        check("subfw probe trace: FB 02 FE acked, the 9 sync bytes, 55 back, the length echoed",
              "frame [3] x02 acked" in trace and trace.count("> 49") >= 1 and "< 55" in trace
              and f"< {len(blob) >> 8:02X}" in trace and f"< {len(blob) & 0xFF:02X}" in trace
              and "gap 300 us" in trace, trace[-400:])

        # 1: a whole write, line by line
        before = len(sub.pages)
        ready, done = write_session(con, img)
        check("subfw: READY after the loader's handshake and erase", ready and ready.startswith("SUBFW READY 04000"),
              ready)
        want = f"SUBFW DONE {zlib.crc32(img):08X} "
        check("subfw: DONE with the image's CRC, and the new application answers",
              done is not None and done.startswith(want) and done.endswith("3.01-E00/1.00-E00"), done)
        session_ok(sub, img, before, "subfw")

        # 2: cut short: no signature, the SUB waits in its loader, the next write recovers
        before = len(sub.pages)
        ready, ab = write_session(con, img, abort_after=20)
        check("abort: SUBFW ABORTED", ab == "SUBFW ABORTED", ab)
        con.answer(["SUBFW the SUB waits"], 5)
        check("abort: no signature, the SUB came up in Icom's loader",
              not sub.signed() and "loader (no app)" in sub.events[-1:][0], str(sub.events[-3:]))
        con.send("subfw check")
        a = con.answer(["SUBFW CHECK", "SUBFW ERR"], 10)
        check("abort: subfw check gets no hello", a == "SUBFW CHECK NOREPLY", a)
        img2 = bytearray(img)
        img2[0x100:0x140] = bytes(range(0x40))
        img2 = bytes(img2)
        before = len(sub.pages)
        ready, done = write_session(con, img2)
        check("abort: the next write starts at the loader and finishes",
              done is not None and done.startswith(f"SUBFW DONE {zlib.crc32(img2):08X}"), done)
        session_ok(sub, img2, before, "recovery")

        # 3: the flasher CLI, end to end
        if FLASHER_CLI:
            path = os.path.join(OUT, "dummy_sub_area.bin")
            open(path, "wb").write(img)
            before = len(sub.pages)
            con.close()  # QEMU's tcp serial takes one client at a time
            time.sleep(0.5)
            erases = sub.erases
            r = subprocess.run([NODE, FLASHER_CLI, "id5100", "flash-sub", path, "--check", "--yes",
                                "--experimental", "--port", f"tcp://127.0.0.1:{CONSOLE_PORT}"],
                               capture_output=True, text=True, timeout=300)
            open(os.path.join(OUT, "cli_check.txt"), "w").write(r.stdout + r.stderr)
            check("flash-sub --check: the version and the loader's probe, nothing erased",
                  r.returncode == 0 and "nothing was erased" in r.stdout and sub.erases == erases,
                  r.stdout[-300:])
            r = subprocess.run([NODE, FLASHER_CLI, "id5100", "flash-sub", path, "--write", "--yes", "--experimental",
                                "--port", f"tcp://127.0.0.1:{CONSOLE_PORT}"],
                               capture_output=True, text=True, timeout=600)
            open(os.path.join(OUT, "cli.txt"), "w").write(r.stdout + r.stderr)
            check("flash-sub --write through the CLI", r.returncode == 0, r.stdout[-300:] + r.stderr[-300:])
            session_ok(sub, img, before, "flash-sub")
            con = Console(CONSOLE_PORT)  # the CLI closed its connection; QEMU takes a new one

        # 4a: the PC-side relay probe script: the handshake at 38400, no program;
        # the loader's ERROR ends the relay, the main resets, the application is back
        con.close()
        time.sleep(0.5)
        erases = sub.erases
        r = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "id5100_sub_relay_probe.py"),
                            f"tcp://127.0.0.1:{CONSOLE_PORT}"], capture_output=True, text=True, timeout=60)
        open(os.path.join(OUT, "relay_probe.txt"), "w").write(r.stdout + r.stderr)
        check("relay probe script: the handshake through 34 84 01, ERROR, the main restarts, nothing erased",
              r.returncode == 0 and "ERROR came back" in r.stdout and "the main restarted" in r.stdout
              and sub.erases == erases, r.stdout[-400:])
        time.sleep(3)
        con = Console(CONSOLE_PORT)
        con.drain(2)
        con.send("subfw check")
        a = con.answer(["SUBFW CHECK", "SUBFW ERR"], 10)
        check("relay probe: the application answers afterwards", a == "SUBFW CHECK APP 3.01-E00/1.00-E00", a)

        # 4: the 34 84 01 relay: the PC runs the loader itself
        con.drain()
        got, reply = relay_handshake(con, blob)
        check("relay: AA, 55, the handshake's replies, the length echoed, AA after the erase",
              got == [0xAA, 0x55, 0x00, 0xA5, 0xAA, 0xAA, len(blob) >> 8, len(blob) & 0xFF, 0xAA],
              " ".join("--" if x is None else f"{x:02X}" for x in got))
        check("relay: the flasher's HELLO answered through the main",
              reply[:3] == b"\x5A\x01\x00" and reply[3:7] == b"ORTX", reply.hex())
        monitor("system_reset")
        time.sleep(4)
        con = Console(CONSOLE_PORT)
        con.drain(2)
        # The loader's ERROR ends the relay: the main resets
        con.raw(b"\x34\x84\x01")
        aa = con.byte(5)
        con.raw(b"ICOM3484S")
        sync = con.byte(5)
        con.raw(b"\x00")
        con.byte(5)
        con.raw(b"\x5A")
        con.byte(5)
        con.raw(b"\x10")  # no generation code the loader takes
        err = bytes(filter(lambda x: x is not None, (con.byte(5) for _ in range(6))))
        banner = con.answer(["ID-5100 main"], 10)
        check("relay: the loader's ERROR comes through, the main resets 2 s later",
              aa == 0xAA and sync == 0x55 and err == b"\xFFERROR" and banner is not None,
              f"{aa} {sync} {err!r} {banner}")

        # 5: back to a signed application, natively, after the relay erased it
        time.sleep(3)
        con.drain()
        before = len(sub.pages)
        ready, done = write_session(con, img)
        check("after the relay: subfw writes the application again",
              done is not None and done.startswith(f"SUBFW DONE {zlib.crc32(img):08X}"), done)
        session_ok(sub, img, before, "final")

        check("nothing a SUB must never be sent (no 08, nothing below 0x4000, no byte dropped)",
              not sub.violations, "; ".join(sub.violations[:5]))
        check("the boot block 0x0000-0x3FFF untouched", bytes(sub.flash[:APP]) == sub.boot)
        check("never FE FE 08 (Icom's compare frame) to the SUB", b"\xFE\xFE\x08" not in sub.from_main)
    finally:
        sub.stop = True
        proc.terminate()
        proc.wait(10)
    with open(os.path.join(OUT, "report.txt"), "w") as f:
        for what, ok, detail in results:
            f.write(("PASS " if ok else "FAIL ") + what + (f"  ({detail})" if detail and not ok else "") + "\n")
        f.write(f"loader entries {sub.loader_entries}, erases {sub.erases}, pages {len(sub.pages)}, "
                f"bytes from the main {len(sub.from_main)}\n")
    failed = [w for w, ok, _ in results if not ok]
    print(f"RESULT {'PASS' if not failed else 'FAIL'} {len(results) - len(failed)}/{len(results)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
