#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""ID-5100 head + main integration test, both CPUs emulated.

The main unit (openrtx_id5100_main_full.bin) runs in the id5100-rx610 QEMU
machine, the head (openrtx_id5100_head ELF) in qemu-system-arm netduino2 with
a stand-in for Icom's loader. The head's USART3 connects to the main's SCI1
(the link), the head's USART2 gets synthetic NMEA (generated here, not a real
capture). The head UI is driven through gdb by injecting key presses.

Checked, in OUT/report.txt:
  - tuning the head VFO to 146.520 then 446.000 MHz reaches the SUB CPU
    (main sub.log tune frames);
  - RTX_STATUS reaches the head: squelch opened from the main's monitor
    (L_SQL, P3 bit 1) shows on the head;
  - the main's TIME shows on the head;
  - a GPS time sync on the head sends SET_TIME to the main (debug console);
  - the DSP update relay (dspfw): with no DSP it answers NONE and NODSP and
    refuses an empty image, one past the marker and a malformed request,
    and leaves no session open;
  - the DSP's M17 self-test command: with no DSP it answers -ENODEV;
  - the DSP vocoder's commands: with no DSP they answer -ENODEV (AMBE+2's
    self-test and set-up too); the CPU load bench answers;
  - M17's Codec 2: with no DSP to run it (codec 4), the main's own runs the
    call (codec dsp fails, the decoder's stream on the speaker);
  - storage: on a stock-formatted EEPROM the main writes nothing and the head shows
    "not initialised"; eeinit is refused before a backup; eedump returns the image
    unchanged (CRC checked); after eeinit a codeplug written over the link shows in
    the head's channel list, and picking a channel brings its own squelch, M17
    destination and meta text; a setting changed on the head reaches the main's NVM
    area once it settles, and one changed just before a POWER_OFF is saved by the
    head's shutdown; both are in the EEPROM (read back with eedump);
  - after restarting both CPUs on that EEPROM image (QEMU does not save EEPROM
    writes, so the dump stands in for the chip), the main comes on at DC connect and
    the head boots with the changed settings and lists the same channels, with their
    own fields;
  - the tuners: tuner A on a channel from memory, its VFO elsewhere, comes back after
    the restart as it was saved (channel, VFO, mode), still selected, with no selection
    counted at boot; after F2 and a third start on that EEPROM, tuner B is selected and
    both tuners are intact;
  - power key: a long press sends POWER_OFF, a setting changed just before reaches the
    main's EEPROM, the head answers SHUTDOWN and the main drops PCON, holds the SUB in
    reset and idles; a short press leaves it off, a long one brings it back and the
    head (reset, as its 8 V returns) links and reads the setting back; a supply failure
    (PDV low) drops PCON without POWER_OFF and the radio comes back on with the supply;
  - on an EEPROM left by a power-off with the key, the main stays off at DC connect
    until the key is held;
  - direct-carrier FSK (fsk console commands): a TX main refuses carriers outside
    144-148 / 420-450 MHz, off the 5 kHz grid, past REFC's range or past its ceiling;
    a table plays with REFC (SUB reg 0x1C) following it symbol by symbol, the mic
    off the modulator while keyed, REFC and the mic back at unkey; a data carrier
    keys at Low with the High power asked; the ceiling unkeys a calibration
    carrier; a console byte stops a table. A receive-only main refuses to key and
    never sends the SUB TX mode. Both stream the discriminator (fsk rx).
    The DSP path (fsk dload / dgo / drx) refuses with no DSP and keys nothing.
    MAIN_TX=1/0 says which main this is; unset, the main's answer to fsk cal is
    taken.
  - dmr dump (a main with the digital modes): nothing kept before on or after
    off, with no call heard an empty dump while on, bad arguments refused;
  - the SUB link's bench tools (sub console command): pins show the SUB released and
    idle, hello reads the stand-in's version, a raw frame reaches the SUB and shows in
    the trace, raw refuses the loader entry and TX mode, sync sends the whole image
    again, rate changes the pace and a frame still lands, rate 0 restores it.
QEMU does not model software standby: the main waits in WAIT for the key's IRQ0.
Screenshots (PNG) and logs go to OUT.

Environment:
  HEAD_ELF    head ELF (meson target openrtx_id5100_head, cross_cm3.txt)
  MAIN_IMAGE  main full image (openrtx_id5100_main_full.bin)
  QEMU_RX     qemu-system-rx with the id5100-rx610 machine
  QEMU_ARM    qemu-system-arm (default: from PATH)
  GDB_ARM     ARM gdb (default: arm-miosix-eabi-gdb from PATH, else gdb-multiarch)
  HEAD_SYSCLK_HZ
              SysTick clock of the head's QEMU machine, Hz (default: 120000000,
              netduino2's; 0 leaves SysTick alone). The head image computes its
              core clock from the RCC registers, which netduino2 does not model,
              and gets 8 MHz, so its tick would run 15 times fast: every firmware
              timeout (a 400 ms link reply, the 30 s backlight timer) would be
              15 times shorter than the bytes and keys that reach the head in
              real time. SysTick is retuned to 1 kHz at boot.
  OUT         output directory (default: ./id5100_integration)
  PORT_BASE   first of the five TCP ports the run listens on (default: 5755)
  MAIN_ICOUNT main QEMU -icount value (default: shift=4). With sleep=off the
              main's clock races ahead while it idles and floods the head
              with TIME and RTX_STATUS frames, so keep sleep on.

usage: HEAD_ELF=... MAIN_IMAGE=... QEMU_RX=... tests/integration/id5100_qemu.py
"""
import os
import queue
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))
import id5100_peer as peer  # noqa: E402

HEAD_ELF = os.environ["HEAD_ELF"]
MAIN_IMAGE = os.environ["MAIN_IMAGE"]
QEMU_RX = os.environ["QEMU_RX"]
QEMU_ARM = os.environ.get("QEMU_ARM", shutil.which("qemu-system-arm") or "qemu-system-arm")
GDB_ARM = os.environ.get("GDB_ARM", shutil.which("arm-miosix-eabi-gdb")
                       or shutil.which("gdb-multiarch") or "arm-miosix-eabi-gdb")
HEAD_SYSCLK_HZ = int(os.environ.get("HEAD_SYSCLK_HZ", "120000000"))
OUT = os.path.abspath(os.environ.get("OUT", "id5100_integration"))
MAIN_ICOUNT = os.environ.get("MAIN_ICOUNT", "shift=4")

PORT_BASE = int(os.environ.get("PORT_BASE", "5755"))
LINK_PORT, CONSOLE_PORT, NMEA_PORT, TAP_PORT, GDB_PORT = range(PORT_BASE, PORT_BASE + 5)
MON = os.path.join(OUT, "main_monitor.sock")

KEY_ENTER, KEY_ESC, KEY_UP, KEY_DOWN = 0x1000, 0x2000, 0x4000, 0x8000
KEY_5, KEY_MONI, KEY_F2 = 1 << 5, 1 << 18, 1 << 20
# Main menu rows (MenuView.cpp MAIN_MENU, head with CONFIG_GPS) and ViewIds.
MENU_ROW_CHANNELS, MENU_ROW_HEARD, MENU_ROW_GPS, MENU_ROW_SETTINGS = 1, 3, 4, 5
VIEW_TUNER, VIEW_MAIN_MENU, VIEW_SETTINGS_MENU, VIEW_CHANNELS, VIEW_HEARD = 0, 1, 2, 13, 27
PEER_MODES = 11  # enum peerValue
EE_SIZE, CAL_ADDR, CAL_LEN, NVM_ADDR = 0x40000, 0x3FB80, 588, 0x200
TEST_CODEPLUG = [{"name": "Simplex 2m", "rx": 146520000, "mode": "FM", "bw": 25, "power": 5000,
                  "sql": 6, "m17_dest": "K0RET", "meta": "Per-channel meta"},
                 {"name": "Simplex 70cm", "rx": 446000000, "mode": "FM", "bw": 25, "power": 5000, "sql": 1},
                 {"name": "W4BS rpt", "rx": 146820000, "tx": 146220000, "mode": "FM", "bw": 25,
                  "power": 5000, "tx_tone": 107.2, "sql": 9}]

report = []
checks = []
tuners_saved = {}               # the main's st tuners line as saved, by phase


def check(name, ok):
    checks.append((name, ok))
    note(f"{'PASS' if ok else 'FAIL'}: {name}")


def note(line):
    print(line, flush=True)
    report.append(line)


# ---- head: stand-in for the Icom loader ------------------------------------

def fake_loader(path):
    """Vector table and a stub that calls *(0x080BF7FC), as the loader does."""
    code = struct.pack("<HHHH", 0x4801, 0x6800, 0x4780, 0xE7FE)  # ldr, ldr, blx, b .
    code += struct.pack("<I", 0x080BF7FC)
    open(path, "wb").write(struct.pack("<II", 0x20014000, 0x08000009) + code)


# ---- synthetic NMEA ----------------------------------------------------------

def nmea(body):
    c = 0
    for ch in body.encode():
        c ^= ch
    return f"${body}*{c:02X}\r\n"


def nmea_burst(t):
    hms = time.strftime("%H%M%S", t) + ".00"
    dmy = time.strftime("%d%m%y", t)
    return "".join([
        nmea(f"GPRMC,{hms},A,3508.4560,N,08953.1230,W,0.5,90.0,{dmy},,,A"),
        nmea(f"GPGGA,{hms},3508.4560,N,08953.1230,W,1,08,0.9,95.0,M,-29.6,M,,"),
        nmea("GPGSA,A,3,02,05,07,09,13,15,20,30,,,,,1.6,0.9,1.3"),
        nmea("GPGSV,2,1,08,02,45,050,40,05,30,120,38,07,60,200,42,09,15,300,30"),
        nmea("GPGSV,2,2,08,13,70,010,45,15,25,250,35,20,10,180,28,30,50,330,41"),
    ])


def gps_feeder(stop, log):
    try:
        feed_gps(stop, log)
    except OSError:
        pass                                    # head QEMU went away


def feed_gps(stop, log):
    s = connect(NMEA_PORT)
    s.settimeout(0.01)
    nxt, buf = 0.0, b""
    while not stop.is_set():
        if time.time() >= nxt:
            nxt = time.time() + 1.0
            for ch in nmea_burst(time.gmtime()).encode():  # ~9600 baud
                s.sendall(bytes([ch]))
                time.sleep(0.00104)
        try:
            buf += s.recv(256)
        except (socket.timeout, BlockingIOError):
            pass
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            log.write("HEAD->GPS " + line.decode(errors="replace").strip() + "\n")
            log.flush()


# ---- link tap: forwards head <-> main and logs every frame ---------------------

class Tap:
    """Frames the test sends through the tap, and the main's storage replies."""

    def __init__(self):
        self.out = queue.Queue()
        self.to_head = queue.Queue()
        self.replies = queue.Queue()

    def request(self, write, kind, index, data=b"", length=0, timeout=10.0):
        """A storage request to the main, as the head makes them; the reply (the head sees it too)."""
        while not self.replies.empty():
            self.replies.get()
        self.out.put(peer.store_req(write, kind, index, data, length))
        end = time.time() + timeout
        while time.time() < end:
            try:
                r = self.replies.get(timeout=0.5)
            except queue.Empty:
                continue
            if (r.kind, r.index) != (kind, index):
                continue
            # Replies carry no request id: the answer to a write the head made
            # just before has no data, and is not the answer to this read
            if not write and length and r.status == peer.pb().STORE_OK and not r.data:
                continue
            return r
        raise RuntimeError(f"no reply to the {'write' if write else 'read'} of {kind}/{index}")

    def area(self, tries=3):
        """The head's settings area as the main holds it. The main answers
        after the EEPROM writes queued before the read (a head's shutdown
        writes its whole area back): on a loaded host that can outlast one
        request's wait, so the read is asked again."""
        for t in range(tries):
            try:
                r = self.request(False, peer.K_NVM, 0, length=peer.AREA_SIZE)
                break
            except RuntimeError:
                if t == tries - 1:
                    raise
        return bytes(r.data) if r.status == peer.pb().STORE_OK and len(r.data) == peer.AREA_SIZE else None

    def send_head(self, f):
        """Send a frame to the head, as the main would."""
        self.to_head.put(f)


def link_tap(stop, log, tap):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", TAP_PORT))
    srv.listen(1)
    srv.settimeout(1.0)
    while not stop.is_set():
        try:
            head, _ = srv.accept()
            break
        except socket.timeout:
            pass
    srv.close()
    if stop.is_set():
        return
    main = connect(LINK_PORT)
    peers = {head: (main, "head>main"), main: (head, "main>head")}
    rxs = {head: peer.Rx(), main: peer.Rx()}
    t0 = time.time()
    last = {}
    pb = peer.pb()
    import select
    while not stop.is_set():
        # Frames of the test go in between whole forwarded frames only
        while not tap.out.empty() and not rxs[head].buf:
            f = tap.out.get()
            main.sendall(f)
            log.write(f"{time.time() - t0:8.2f} tap>main {peer.describe(f[1], f[4:-2])}\n")
        while not tap.to_head.empty() and not rxs[main].buf:
            f = tap.to_head.get()
            head.sendall(f)
            log.write(f"{time.time() - t0:8.2f} tap>head {peer.describe(f[1], f[4:-2])}\n")
        ready, _, _ = select.select([head, main], [], [], 0.2)
        for s in ready:
            try:
                d = s.recv(4096)
            except ConnectionResetError:            # a QEMU went away
                d = b""
            if not d:
                head.close()
                main.close()
                return
            peers[s][0].sendall(d)
            for port, payload in rxs[s].feed(d):
                text = peer.describe(port, payload)
                if s is main and port == peer.PORT_STORE:
                    m = pb.StoreMsg.FromString(payload)
                    if m.WhichOneof("msg") == "reply":
                        tap.replies.put(m.reply)
                key = (peers[s][1], port)
                if port in (peer.PORT_VALUES, peer.PORT_STORE) and last.get(key) == text[:60]:
                    continue                       # repeated readings or storage state
                last[key] = text[:60]
                log.write(f"{time.time() - t0:8.2f} {peers[s][1]} {text}\n")
                log.flush()


# ---- helpers -----------------------------------------------------------------

def connect(port, tries=50):
    for _ in range(tries):
        try:
            return socket.create_connection(("127.0.0.1", port))
        except OSError:
            time.sleep(0.1)
    raise RuntimeError(f"no listener on {port}")


def monitor(cmd):
    m = socket.socket(socket.AF_UNIX)
    m.connect(MON)
    m.sendall((cmd + "\n").encode())
    time.sleep(0.3)
    m.close()
    note(f"main monitor: {cmd}")


def monitor_out(cmd):
    """Run a monitor command and return its output."""
    m = socket.socket(socket.AF_UNIX)
    m.connect(MON)
    m.settimeout(0.5)
    time.sleep(0.2)
    try:
        m.recv(4096)                            # banner and prompt
    except socket.timeout:
        pass
    m.sendall((cmd + "\n").encode())
    out, end = b"", time.time() + 1.0
    while time.time() < end:
        try:
            out += m.recv(4096)
        except socket.timeout:
            pass
    m.close()
    lines = [l for l in out.decode(errors="replace").splitlines()
             if l.strip() and not l.startswith("(qemu)") and cmd not in l]
    return " ".join(l.strip() for l in lines)


def main_byte(addr):
    """One byte of the main's address space (an I/O register) through the monitor."""
    return int(monitor_out(f"xp /1bx {addr:#x}").split()[-1], 16)


def main_pc():
    return monitor_out("info registers").split("pc=")[1].split()[0]


def press_key(ms):
    """Hold the main's power key (P30 low) for ms, on one monitor connection."""
    m = socket.socket(socket.AF_UNIX)
    m.connect(MON)
    time.sleep(0.2)
    m.sendall(b"qom-set /machine pin-p3 0x82\n")
    time.sleep(ms / 1000)
    m.sendall(b"qom-set /machine pin-p3 0x83\n")
    time.sleep(0.2)
    m.close()
    note(f"main power key held {ms} ms")


def main_on():
    """PCON (P55) high: the radio's supply is on."""
    return bool(main_byte(0x8C025) & 0x20)


def main_off_state(label):
    """PCON low, the SUB held in reset (PH7 low output), the CPU waiting."""
    pc = main_pc()
    time.sleep(0.5)
    off = (not main_on() and main_byte(0x8C011) & 0x80 and not main_byte(0x8C031) & 0x80
           and main_pc() == pc)
    note(f"{label}: PCON {main_byte(0x8C025):#04x}, PH DDR/DR {main_byte(0x8C011):#04x}/"
         f"{main_byte(0x8C031):#04x}, pc {pc}")
    return bool(off)


def link_log(phase):
    return open(os.path.join(OUT, f"link{phase}.txt")).read().splitlines()


def main_sci1_state():
    """SCI1 registers and the ICU request/enable bits of its RXI (vector 219)."""
    return (f"SCI1 SMR..SEMR {monitor_out('xp /8bx 0x88248')} | "
            f"IR219 {monitor_out('xp /1bx 0x870db')} | "
            f"IER1B {monitor_out('xp /1bx 0x8721b')}")


class Console:
    """Main unit [DATA] debug console on SCI5."""

    def __init__(self):
        self.s = connect(CONSOLE_PORT)
        self.s.settimeout(0.2)
        self.log = open(os.path.join(OUT, "main_console.txt"), "w")

    def cmd(self, c, wait=1.0):
        self.log.write(f"\n>>> {c}\n")
        self.s.sendall((c + "\r").encode())
        out, end = "", time.time() + wait
        while time.time() < end:
            try:
                out += self.s.recv(4096).decode(errors="replace")
            except socket.timeout:
                pass
        self.log.write(out)
        self.log.flush()
        return out.strip()

    def send(self, raw):
        """Bytes as they are, no CR."""
        self.log.write(f"\n>>> {raw!r}\n")
        self.s.sendall(raw.encode())

    def until(self, text, timeout):
        """Read until a whole line with `text` has come, or the timeout."""
        out, end = "", time.time() + timeout
        while time.time() < end and not (text in out and "\r\n" in out[out.find(text):]):
            try:
                out += self.s.recv(4096).decode(errors="replace")
            except socket.timeout:
                pass
        self.log.write(out)
        self.log.flush()
        return out

    def dump(self):
        """eedump: the whole EEPROM, CRC-32 checked (framing: main README)."""
        self.log.write("\n>>> eedump\n")
        self.s.sendall(b"eedump\r")
        # 256 KB at 38400 baud is 68 s; an emulated main on a loaded host
        # took 207-238 s (2026-12-18, load ~29), so 240 s was no margin
        buf, end = b"", time.time() + 480
        while time.time() < end:
            try:
                buf += self.s.recv(65536)
            except socket.timeout:
                pass
            i = buf.find(b"EEDUMP 00000 40000\r\n")
            if i >= 0:
                tail = buf[i + 20 + EE_SIZE:]
                if b"\r\n" in tail:
                    data = buf[i + 20:i + 20 + EE_SIZE]
                    line = tail.split(b"\r\n")[0].decode()
                    self.log.write(f"<{len(data)} bytes> {line}\n")
                    if line != f"EEDUMP CRC32 {zlib.crc32(data):08X}":
                        raise RuntimeError(f"eedump CRC: {line}")
                    return data
        raise RuntimeError("eedump timed out")


def stock_eeprom(path):
    """A stock-formatted stand-in: unknown data, and a calibration block."""
    img = bytearray(b"\xff" * EE_SIZE)
    for a in range(0, 0x8000, 64):
        img[a:a + 16] = b"ICOM 5100 DATA..".replace(b"..", struct.pack("<H", a >> 6))
    for a in range(CAL_ADDR, CAL_ADDR + CAL_LEN):
        img[a] = (a * 7) & 0xFF
    open(path, "wb").write(img)
    return bytes(img)


def settings_in(img):
    """The head's settings in its area of an EEPROM image (newer valid copy), unpacked."""
    return peer.area_settings(img[NVM_ADDR:NVM_ADDR + peer.AREA_SIZE])


class Gdb:
    """gdb on the head, one command at a time."""

    MARK = "@@done@@"

    def __init__(self):
        self.p = subprocess.Popen([GDB_ARM, "-q", "-nx", HEAD_ELF],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, bufsize=1)
        self.lines = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        self.log = open(os.path.join(OUT, "head_gdb.txt"), "w")
        for c in ["set pagination off", "set confirm off",
                  f"target remote :{GDB_PORT}", "break kbd_getKeys"]:
            self.run(c)
        if HEAD_SYSCLK_HZ > 0:
            self.retune_systick()

    def retune_systick(self):
        """SysTick at 1 kHz on the head's machine (see HEAD_SYSCLK_HZ), before
        any firmware timing runs: stopped at the first tick interrupt, after
        bspInit and Miosix's IRQinitialize have both set SysTick up (one
        67 us tick has run by then). Called at attach and after a reset,
        which starts the 8 MHz-based tick again.

        Written through the Cortex-M3 addresses: SysTick has no symbol here.
        """
        self.run("disable 1")
        out = self.run("break SysTick_Handler")
        n = out.split("Breakpoint ", 1)[1].split()[0]
        self.run("continue")
        self.run(f"delete {n}")
        self.run(f"set *(unsigned int *)0xE000E014 = {HEAD_SYSCLK_HZ // 1000}")  # LOAD
        self.run("set *(unsigned int *)0xE000E018 = 0")                          # VAL
        load = self.num("*(unsigned int *)0xE000E014")
        if load != HEAD_SYSCLK_HZ // 1000:
            raise RuntimeError(f"SysTick LOAD is {load}, not {HEAD_SYSCLK_HZ // 1000}")
        self.run("enable 1")
        note(f"head SysTick retuned for a {HEAD_SYSCLK_HZ // 1000000} MHz clock")

    def _read(self):
        for line in self.p.stdout:
            self.lines.put(line)

    def run(self, c, timeout=120):
        self.start(c)
        return self.wait(c, timeout)

    def start(self, c):
        """Send a command without waiting for it (continue while the test acts)."""
        self.log.write(f"(gdb) {c}\n")
        self.p.stdin.write(c + "\necho " + self.MARK + "\\n\n")
        self.p.stdin.flush()

    def wait(self, c, timeout=120):
        """The output of the command sent by start()."""
        out, end = [], time.time() + timeout
        while time.time() < end:
            try:
                line = self.lines.get(timeout=1)
            except queue.Empty:
                continue
            if self.MARK in line:
                break
            out.append(line)
        else:
            raise RuntimeError(f"gdb timeout on: {c}")
        text = "".join(out)
        self.log.write(text)
        self.log.flush()
        return text

    def value(self, expr):
        out = self.run(f"print {expr}")
        return out.split("=", 1)[1].strip() if "=" in out else out.strip()

    def num(self, expr):
        """An integer value; gdb prints uint8_t as 37 '%'."""
        return int(self.value(expr).split()[0])

    def wait_polls(self, n):
        """Let the head run for n keyboard polls (25ms each)."""
        self.run(f"ignore 1 {n}")
        self.run("continue")

    def key(self, mask):
        """Inject one key press: the next poll returns it, the following 0.

        The backlight timer is running (its default is 30 s, and a whole
        EEPROM dump takes longer), so a press may only wake the display:
        one is sent first then, and the view gets the next.
        """
        if self.value("standby") == "true":
            self.inject(mask)
        self.inject(mask)

    def inject(self, mask):
        self.run("finish")
        self.run(f"set $r0 = {mask:#x}")
        self.run("continue")
        self.wait_polls(6)

    def screenshot(self, name):
        raw = os.path.join(OUT, name + ".fb")
        self.run(f"dump binary memory {raw} &framebuffer ((char*)&framebuffer)+5120")
        fb_to_png(raw, os.path.join(OUT, name + ".png"))
        os.unlink(raw)
        note(f"screenshot {name}.png")

    def node(self, field):
        """A field of the head's core/peer node (core/peer/peer.cpp)."""
        return self.value(f"'peer.cpp'::node->{field}")

    def relink(self):
        """Let the head run long enough for the main to hear it again.

        The head stands at a breakpoint between the harness's commands, its
        clock with it, and the main drops a link silent for 2 s: before
        something the main sends must reach the head, the head pings.
        """
        self.wait_polls(60)

    def link_up(self):
        return self.node("lnk._M_elems[0].up") == "true"

    def peer_value(self, index):
        """A value the radio sent (enum peerValue)."""
        return int(self.node(f"rxValues._M_elems[{index}]").split()[0])

    def store_state(self):
        return int(self.node("storeSt").split()[0])

    def applied(self, group=1):
        """The head's changes to a group (1: the channel) are all confirmed by the radio."""
        fields = int(self.node(f"mirror._M_elems[{group}].proposeFields").split()[0])
        pending = self.node(f"mirror._M_elems[{group}].pending._M_elems")
        return fields == 0 and all(v.strip() == "0" for v in pending.strip("{}").replace("<repeats 32 times>", "").split(",")
                                   if v.strip())

    def settle(self):
        """Let the head run until its link is up. Held in gdb for longer than
        the link's liveness timeout (a screenshot, a run of gdb commands), it
        relinks when it resumes, and the relink's full resync overwrites a
        change made meanwhile: a KEY_UP stepping from a VFO set by gdb was
        lost that way, the head left one step below."""
        for _ in range(10):
            self.wait_polls(40)
            if self.link_up():
                return

    def tune(self, hz):
        """Set the VFO one step below hz, then step up with KEY_UP."""
        self.settle()
        step = int(self.value("freq_steps[state.step_index]"))
        self.run(f"set var state.channel.rx_frequency = {hz - step}")
        self.run(f"set var state.channel.tx_frequency = {hz - step}")
        self.key(KEY_UP)


def fb_to_png(raw, png, w=320, h=128, scale=2):
    d = open(raw, "rb").read()
    rows = []
    for y in range(h):
        row = bytearray()
        for x in range(w):
            i = x + y * w
            row += bytes([0 if (d[i >> 3] >> (i & 7)) & 1 else 255]) * scale
        rows += [b"\x00" + bytes(row)] * scale

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)

    open(png, "wb").write(b"\x89PNG\r\n\x1a\n"
                          + chunk(b"IHDR", struct.pack(">IIBBBBB", w * scale, h * scale, 8, 0, 0, 0, 0))
                          + chunk(b"IDAT", zlib.compress(b"".join(rows)))
                          + chunk(b"IEND", b""))


def tune_frames():
    """The SUB's receiver A frequency after each register frame in sub.log.

    The main sends only the registers that changed, so a frame may carry part
    of the frequency: the register file is replayed, A is regs 0x08..0x0B.
    """
    try:
        lines = [l.strip() for l in open(os.path.join(OUT, "main_sub.log")) if " FC " in l]
    except FileNotFoundError:
        return []
    regs, out = bytearray(0x20), []
    for l in lines:
        b = bytes.fromhex(l.split(" FC ", 1)[1].split(" FE", 1)[0])
        regs[b[0]:b[0] + len(b) - 1] = b[1:]
        if b[0] <= 0x0B and b[0] + len(b) - 1 > 0x08:
            out.append(f"{l.split()[0]} A={int.from_bytes(regs[8:12], 'big')} Hz")
    return out


# ---- test ----------------------------------------------------------------------

class System:
    """Both QEMUs, the link tap, the GPS feeder, the console and gdb, for one run."""

    def __init__(self, eeprom, phase):
        if os.path.exists(MON):
            os.unlink(MON)
        loader = os.path.join(OUT, "head_loader_stub.bin")
        fake_loader(loader)
        self.procs = []
        self.stop = threading.Event()

        # The link tap logs the link; sci-log would only add every TDR byte.
        machine = (f"id5100-rx610,sub-log={OUT}/main_sub{phase}.log,pin-p3=0x83,pin-p8=0x0C,"
                   f"eeprom={eeprom}")
        serial = ["-serial", "null", "-serial", f"tcp::{LINK_PORT},server=on,wait=off"]
        serial += ["-serial", "null"] * 3
        serial += ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"]
        self.procs.append(subprocess.Popen(
            [QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none",
             "-icount", MAIN_ICOUNT, "-monitor", f"unix:{MON},server,nowait"] + serial,
            stdout=open(os.path.join(OUT, f"main_qemu{phase}.txt"), "w"), stderr=subprocess.STDOUT))
        time.sleep(1.0)

        self.tap = Tap()
        linklog = open(os.path.join(OUT, f"link{phase}.txt"), "w")
        threading.Thread(target=link_tap, args=(self.stop, linklog, self.tap), daemon=True).start()

        self.procs.append(subprocess.Popen(
            [QEMU_ARM, "-M", "netduino2", "-nographic", "-monitor", "none",
             "-kernel", HEAD_ELF, "-device", f"loader,file={loader},addr=0x08000000",
             "-serial", "null",
             "-serial", f"tcp:127.0.0.1:{NMEA_PORT},server=on,wait=off",
             "-serial", f"tcp:127.0.0.1:{TAP_PORT}",
             "-S", "-gdb", f"tcp::{GDB_PORT}"],
            stdout=open(os.path.join(OUT, f"head_qemu{phase}.txt"), "w"), stderr=subprocess.STDOUT))
        time.sleep(1.0)

        gpslog = open(os.path.join(OUT, f"head_gps_uart{phase}.txt"), "w")
        threading.Thread(target=gps_feeder, args=(self.stop, gpslog), daemon=True).start()
        self.console = Console()
        self.gdb = Gdb()

    def close(self):
        """Stop what this run started: only these PIDs, never by name."""
        self.stop.set()
        self.gdb.p.kill()
        self.gdb.p.wait()
        self.console.s.close()
        for p in self.procs:
            p.terminate()
        for p in self.procs:
            p.wait()
        time.sleep(1.5)                         # tap and feeder threads see stop


def channel_names(gdb, tries=10):
    """Channel names in the head's record cache, once every one came: the
    view reads them a record at a time, and a request the head repeats
    after its time-out takes seconds on a loaded host. A settings write
    just before bumps the store's generation and the head drops its cache,
    maybe between two records of the list: halfway, the view is opened
    again, which reads the list anew."""
    for i in range(tries):
        out = gdb.run("print cache")
        names = [c["name"] for c in TEST_CODEPLUG if c["name"] in out]
        if len(names) == len(TEST_CODEPLUG):
            break
        if i == tries // 2:
            note(f"channel list incomplete ({names}): the view opened again")
            while gdb.num("nav.depth") > 1:
                gdb.key(KEY_ESC)
            open_channels(gdb)
        gdb.wait_polls(40)
    return names


def open_menu_row(gdb, row):
    """Open a main menu row from the home screen.

    The menu reopens on the row it was left on, so its saved position is
    reset first and the path starts from row 0.
    """
    for _ in range(4):
        if gdb.num("nav.depth") == 1 and gdb.num("(int)nav.stack._M_elems[0]") == VIEW_TUNER:
            break
        gdb.key(KEY_ESC)
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_MAIN_MENU}].selected = 0")
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_MAIN_MENU}].top = 0")
    for k in [KEY_ENTER] + [KEY_DOWN] * row + [KEY_ENTER]:
        gdb.key(k)
    gdb.wait_polls(40)


def open_channels(gdb):
    open_menu_row(gdb, MENU_ROW_CHANNELS)


def pick_channel(gdb, row):
    """Pick a channel from the Channels view: it becomes the radio's channel.

    The view is left first, so its saved position can be reset to row 0.
    """
    while gdb.num("nav.depth") > 1:
        gdb.key(KEY_ESC)
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_CHANNELS}].selected = 0")
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_CHANNELS}].top = 0")
    open_channels(gdb)
    for k in [KEY_DOWN] * row + [KEY_ENTER]:
        gdb.key(k)
    gdb.wait_polls(40)


def channel_fields(gdb, label):
    """Pick each test channel and check the per-channel fields it brings."""
    for i, ch in enumerate(TEST_CODEPLUG):
        pick_channel(gdb, i)
        sql = gdb.num("state.channel.sqlLevel")
        dest = gdb.value("(char *)state.channel.m17_dest")
        meta = gdb.value("(char *)state.channel.M17_meta_text")
        note(f"{label}: channel {i} picked: index {gdb.value('state.channel_index')}, "
             f"sql {sql}, dest {dest}, meta {meta}")
        check(f"{label}: channel {i} ({ch['name']}) brings its squelch, destination and meta text",
              sql == ch["sql"] and dest.endswith(f'"{ch.get("m17_dest", "")}"')
              and meta.endswith(f'"{ch.get("meta", "")}"'))


def dual_checks(console, gdb):
    """The second receiver: on the other tuner's channel, off in the single-tuner mode, and
    selecting the other tuner gives the rtx its receiver."""
    def head_write_until(writes, want):
        """Write the head's state as the UI would, once the link is settled
        (a resync would overwrite a write made during it), and read the
        main's st until it shows the change: up to three writes."""
        for _ in range(3):
            gdb.settle()
            for w in writes:
                gdb.run(f"set var {w}")
            for _ in range(4):
                gdb.wait_polls(30)
                st = console.cmd("st").replace("\r\n", " | ")
                if want(st):
                    return st
        return st

    st = head_write_until(["state.alt.channel.rx_frequency = 433500000",
                           "state.alt.channel.tx_frequency = 433500000"],
                          lambda st: "B 433500000 " in st)
    note("main st, the other tuner on 433.5 MHz: " + st)
    check("receiver B on the other tuner's channel", "B 433500000 " in st and "active A dual 1" in st)

    st = head_write_until(["state.dualRx = 0"], lambda st: "B 0 " in st and "dual 0" in st)
    check("single-tuner mode: receiver B off", "B 0 " in st and "dual 0" in st)
    gdb.settle()  # a relink would overwrite the write below
    gdb.run("set var state.dualRx = 1")
    gdb.wait_polls(60)

    while gdb.num("nav.depth") > 1:              # the tuner screen takes F2
        gdb.key(KEY_ESC)
    a0 = gdb.num("state.channel.rx_frequency")
    gdb.key(KEY_F2)
    gdb.wait_polls(60)
    st = console.cmd("st").replace("\r\n", " | ")
    note(f"after F2: head selected {gdb.value('state.selected')}, channel "
         f"{gdb.value('state.channel.rx_frequency')}; main st: {st}")
    check("F2 selects the other tuner, and the rtx moves to receiver B",
          gdb.num("state.selected") == 1 and gdb.num("state.channel.rx_frequency") == 433500000
          and "active B" in st and f"A {a0} " in st and "B 433500000 " in st)
    gdb.key(KEY_F2)
    gdb.wait_polls(60)
    st = console.cmd("st").replace("\r\n", " | ")
    note(f"after F2 again: head selected {gdb.value('state.selected')}, channel "
         f"{gdb.value('state.channel.rx_frequency')}, alt {gdb.value('state.alt.channel.rx_frequency')}; "
         f"main st: {st}")
    check("F2 again gives the rtx receiver A back, each tuner on its own channel",
          gdb.num("state.selected") == 0 and "active A" in st and f"A {a0} " in st
          and "B 433500000 " in st)

    # The other tuner changed on the main side reaches the head, and a swap then uses it
    # The console selects as the head would: B, then A back, each counted
    n0 = int(re.search(r"changed (\d+) times", console.cmd("st")).group(1))
    sb = console.cmd("sel b")
    gdb.wait_polls(40)
    st_b = console.cmd("st").replace("\r\n", " | ")
    sa = console.cmd("sel a")
    gdb.wait_polls(40)
    st_a = console.cmd("st").replace("\r\n", " | ")
    n1 = int(re.search(r"changed (\d+) times", st_a).group(1))
    check("sel b and sel a move the rtx between the receivers, counted in st",
          "sel ok" in sb and "active B" in st_b and "sel ok" in sa
          and "active A" in st_a and n1 == n0 + 2
          and "sel same" in console.cmd("sel a"))

    console.cmd("alt 435000000")
    gdb.wait_polls(60)
    note(f"main set the other tuner to 435 MHz: head alt {gdb.value('state.alt.channel.rx_frequency')}")
    check("the main's change to the other tuner reaches the head",
          gdb.num("state.alt.channel.rx_frequency") == 435000000)
    gdb.key(KEY_F2)
    gdb.wait_polls(60)
    st = console.cmd("st").replace("\r\n", " | ")
    note(f"after F2: head channel {gdb.value('state.channel.rx_frequency')}, "
         f"alt {gdb.value('state.alt.channel.rx_frequency')}; main st: {st}")
    check("F2 then moves the rtx to it", "active B" in st and "B 435000000 " in st
          and f"A {a0} " in st)
    gdb.key(KEY_F2)
    gdb.wait_polls(60)


def radio_checks(sys_, console, gdb):
    """Tuning, squelch, time and GPS (the checks from before storage)."""
    for hz, name in [(146520000, "02_tune_146520"), (446000000, "03_tune_446000")]:
        gdb.tune(hz)
        gdb.wait_polls(80)
        note(f"head VFO {gdb.value('state.channel.rx_frequency')} Hz, "
             f"channel group v{gdb.node('mirror._M_elems[1].version')} applied {gdb.applied()}")
        st = console.cmd("st").replace("\r\n", " | ")
        note("main st: " + st)
        note("main " + main_sci1_state())
        check(f"main receiver A on {hz} Hz", f"A {hz} " in st)
        check(f"main applied the head's change for {hz} Hz", gdb.applied())
        gdb.screenshot(name)

    frames = tune_frames()
    note(f"main sub.log tune frames: {len(frames)}")
    for f in frames:
        note("  " + f)
    for mhz in ("146520000", "446000000"):
        check(f"SUB tuned to {mhz} Hz", any(f"A={mhz} Hz" in f for f in frames))

    # The HM-207's decoded keys drive the UI end to end: micforce on the
    # main -> core/peer key events -> the head's keyboard -> the VFO and the menu.
    # A tap, like the real key: held briefly, then released (a wake press
    # would be consumed by the backlight, exactly as the harness's key()
    # works around).
    if gdb.value("standby") == "true":
        gdb.key(KEY_ESC)  # wake the display without side effects
    gdb.wait_polls(2)

    gdb.relink()
    f0 = gdb.num("state.channel.rx_frequency")
    console.cmd("micforce 1")  # MIC_UP held
    gdb.wait_polls(3)
    console.cmd("micforce 0")  # released
    gdb.wait_polls(8)
    f1 = gdb.num("state.channel.rx_frequency")
    gdb.wait_polls(8)
    f2 = gdb.num("state.channel.rx_frequency")
    check("mic key UP steps the VFO", f1 > f0)
    check("mic key release stops the stepping", f2 == f1)
    note(f"mic keys: VFO {f0} -> {f1} -> {f2}")

    gdb.relink()
    console.cmd("micforce 0x100")  # MIC_ENT held
    gdb.wait_polls(12)
    d = gdb.num("nav.depth")
    console.cmd("micforce 0")
    while gdb.num("nav.depth") > 1:  # leave the views as we found them
        gdb.key(KEY_ESC)
    check("mic key ENT opens the menu", d >= 2)

    # Squelch: carrier on receiver A (L_SQL low), then noise again
    monitor("qom-set /machine pin-p3 0x81")
    gdb.wait_polls(40)
    note(f"head squelch open (A carrier): {gdb.peer_value(2)}, "
         f"rssi {gdb.peer_value(0)}, opStatus {gdb.peer_value(1)}")
    check("radio values on the head: receiving", gdb.peer_value(1) == 1)
    note("main st: " + console.cmd("st").replace("\r\n", " | "))
    gdb.screenshot("04_squelch_open")
    monitor("qom-set /machine pin-p3 0x83")
    gdb.wait_polls(40)
    note(f"head squelch open (noise): {gdb.peer_value(2)}, rssi {gdb.peer_value(0)}")
    note("main st: " + console.cmd("st").replace("\r\n", " | "))
    gdb.screenshot("05_squelch_closed")

    # Time: main TIME on the head, GPS sync to the main
    note(f"head time from the main: valid {gdb.node('rxTimeValid')}, {gdb.node('rxTime')}")
    note(f"head GPS: fix {gdb.value('state.gps_data.fix_quality')}, "
         f"sats {gdb.value('state.gps_data.satellites_in_view')}, "
         f"time {gdb.value('state.gps_data.timestamp')}")
    main_time = console.cmd("time").replace("\r\n", " | ")
    note("main time: " + main_time)
    check("head shows the main's time", gdb.node("rxTimeValid") == "true")
    gps_t = time.gmtime()
    check("GPS time sync reached the main RTC (set_time)",
          time.strftime("time %Y-%m-%d", gps_t) in main_time)

    open_menu_row(gdb, MENU_ROW_GPS)
    gdb.screenshot("06_gps_view")
    check("GPS view open", "Gps" in gdb.value("nav.stack"))


def dsp_update_checks(console):
    """The DSP boot-flash relay (dspfw): QEMU has no C5517, so only what the
    main refuses or answers on its own shows; nothing reaches a DSP."""
    check("dspfw check: no DSP answers", "DSPFW CHECK NONE" in console.cmd("dspfw check", 4.0))
    check("dspfw refuses an empty image", "DSPFW ERR LEN" in console.cmd("dspfw 00000 00000000"))
    check("dspfw refuses an image past the marker (0x2FFFD bytes)",
          "DSPFW ERR LEN" in console.cmd("dspfw 2FFFD 00000000"))
    check("dspfw refuses a malformed request", console.cmd("dspfw 1000 0") == "?")
    check("dspfw without a DSP: no session", "DSPFW ERR NODSP" in console.cmd("dspfw 0E330 12345678", 4.0))
    # No session is left open: a data line is no command
    check("dspfw: data lines refused outside a session", console.cmd("W 10000 FF 0000") == "?")
    # The M17 self-test needs the id5100-dsp firmware: -ENODEV (newlib: 19)
    reply = console.cmd("dsp m17 selftest", 4.0)
    note("main dsp m17 selftest: " + reply)
    check("dsp m17 selftest without a DSP: -ENODEV", "dsp selftest -19 flags 1" in reply)
    # So do the vocoder's status and self-test (dsp_vocoder.c)
    reply = console.cmd("dsp voc", 4.0)
    note("main dsp voc: " + reply)
    check("dsp voc without a DSP: -ENODEV", "dsp voc -19" in reply)
    check("dsp voc without a DSP still prints the main's own counters",
          "dsp voc route flags" in reply and "dsp voc link replies" in reply)
    check("dsp voc trace without a DSP: no vocoder frame went",
          "dsp voc trace 0" in console.cmd("dsp voc trace", 2.0))
    reply = console.cmd("dsp voc selftest", 4.0)
    note("main dsp voc selftest: " + reply)
    check("dsp voc selftest without a DSP: -ENODEV", "dsp voc selftest -19" in reply)
    # AMBE+2's (codec 3) self-test and set-up, the same
    reply = console.cmd("dsp voc selftest2", 4.0)
    note("main dsp voc selftest2: " + reply)
    check("dsp voc selftest2 without a DSP: -ENODEV", "dsp voc selftest2 -19" in reply)
    check("dsp voc ambe2 without a DSP: -ENODEV", "dsp voc -19" in console.cmd("dsp voc ambe2", 4.0))
    # The CPU load bench: a lowest-priority thread against its calibration
    reply = console.cmd("bench 200", 8.0)
    note("main bench: " + reply)
    check("bench: the main's idle and busy shares", "bench ms" in reply and "idle" in reply
          and "busy" in reply)
    reply = console.cmd("dsp voc selftest c2", 4.0)
    note("main dsp voc selftest c2: " + reply)
    check("dsp voc selftest c2 (Codec 2, codec 4) without a DSP: -ENODEV",
          "dsp voc selftest2 -19" in reply)
    # The discriminators' polarity (hwconfig.h DSP_RX_DISC_*): PARAM_M17_POL
    # goes to the DSP once it is up and again after each hello, with the
    # measured bit of each receiver's band (A inverted on UHF and normal on
    # VHF, B the other way round), and not again while nothing changed
    def polsends():
        m = re.search(r"pol=(\d+) polsends=(\d+)", console.cmd("dsp m17", 2.0))
        return (int(m.group(1)), int(m.group(2))) if m else (None, None)
    _, before = polsends()
    console.cmd("dsp m17 fake", 1.0)
    pol_up, up = polsends()
    _, again = polsends()
    console.cmd("dsp m17 hello", 1.0)
    _, hello = polsends()
    console.cmd("dsp m17 fake off", 1.0)
    note(f"main polarity: sends {before} -> {up} (pol {pol_up}), {again}, {hello} after a hello")
    check("polarity: sent at the DSP's setup, not again unchanged, again after a hello",
          before is not None and up == before + 1 and again == up and hello == up + 1)


def voice_checks(console):
    """Voice through the DSP's PCM link: QEMU has no C5517, so the paths run
    to their no-DSP ends; a voice build (-Did5100_voice) also runs Codec 2
    on the main, which checks its heap and stack."""
    clock = console.cmd("clock")
    note("main clock: " + clock)
    # Only ICLK may change (x8 in voice builds): PCLK times every baud rate
    check("clock: PCLK stays 49.152 MHz", "pclk 49152000" in clock)
    check("clock: ICLK 49.152 or 98.304 MHz",
          "iclk 49152000" in clock or "iclk 98304000" in clock)
    check("voice without a DSP: the samples go at their pace, dropped",
          "voice ok" in console.cmd("voice 1000 200", 4.0))
    dsp = console.cmd("dsp", 2.0)
    check("dsp: the mic is off without a DSP", "mic on=0" in dsp)
    check("dsp m17 level without a DSP: -ENODEV, the default kept",
          "m17 level=16384 -19" in console.cmd("dsp m17 level 9000"))
    bench = console.cmd("c2bench 2", 20.0)
    note("main c2bench: " + bench)
    if bench == "?":
        note("not a voice build: no Codec 2 on the main")
        return
    check("voice build: ICLK 98.304 MHz", "iclk 98304000" in clock)
    check("c2bench: Codec 2 runs on the main (heap, 16 KB stack)",
          "c2bench n 2 iclk 98304000 enc" in bench)
    check("vp: no prompt queued", "vp state 0 queued 0" in console.cmd("vp"))
    # M17 voice is frames another radio encoded: Codec 2 on this big-endian
    # CPU must decode a little-endian host's frames to the same speech
    ref = console.cmd("c2ref", 15.0)
    note("main c2ref: " + ref)
    check("c2ref: the host's hts1a frames decode to the host's levels",
          "c2ref match 50/50" in ref)
    # The chain M17 receive voice takes, Codec 2 to the speaker stream: the
    # decoder thread must open the DSP speaker stream and write to it
    # B's receiver playing, A's knob at half, the test DSP taking the PCM:
    # the speaker's steps around the stream follow in the SUB frames
    console.cmd("dsp m17 fake")
    console.cmd("audio b on")
    console.cmd("vol a 128")
    n0 = len(sub_frames())
    play = console.cmd("c2play 400", 8.0)
    note("main c2play: " + play)
    check("c2play: the decoder opens the speaker stream and writes it",
          " decoder 1 frames 20/20" in play and "spk starts +1" in play
          and "syncs +0" not in play)
    audio = console.cmd("dsp", 2.0)
    check("dsp: the audio counters show the stream", "audio spk starts=1" in audio)
    time.sleep(3)
    speaker_step_checks("c2play", sub_frames()[max(n0 - 1, 0):])
    console.cmd("dsp m17 fake off")
    console.cmd("audio b off")
    console.cmd("vol a 0")
    tx = console.cmd("dsp m17 txtest 100", 3.0)
    note("main dsp m17 txtest: " + tx)
    if tx != "?":
        # An M17 transmit build: never keyed without the DSP (or off-band)
        check("dsp m17 txtest without a DSP: not keyed",
              "refused" in tx or (" frames 0 " in tx and tx.endswith("-19")))
    # This main is a big-endian CPU: OpenRTX's M17 frames must carry the bits a
    # little-endian host encodes (tests/unit/id5100_m17_bits.cpp) and decode
    bits = console.cmd("m17bits", 6.0)
    note("main m17bits: " + bits)
    if bits != "?":
        check("m17bits: the little-endian host's bits on the air, decoded back",
              "m17bits crc 3E29D66A type 01A5 lsf 1 gnss 1 streams 6/6 eos 1 lich 1"
              in bits)
        check("m17bits: the same back from soft bits as the DSP sends them",
              "m17bits soft lsf 1 streams 6/6" in bits)
        # The injected call on every voice main, the digital modes' too:
        # what reset the main there (a700c860a) was the heap Codec 2's
        # decoder could not get, the SUB traces' static RAM; the call's heap
        # check now names it
        m17_call_checks(console)


def af_state(dsp):
    """The dsp line "af A dasel=.. rmute=.. afmute=.. vol=..  B ...", as
    {"A": {...}, "B": {...}}; empty when it is missing."""
    out = {}
    for line in dsp.splitlines():
        if line.startswith("af "):
            band = None
            for w in line.split()[1:]:
                if w in ("A", "B"):
                    band = w
                    out[band] = {}
                elif band and "=" in w:
                    k, _, v = w.partition("=")
                    out[band][k] = int(v) if v.isdigit() else -1
    return out


def setup_counters(dsp):
    """The dsp line "setup hellos=.. reapplied=.. flags=.. m17 enters=..";
    -1 when it is missing."""
    out = {"hellos": -1, "reapplied": -1, "flags": -1, "enters": -1}
    for line in dsp.splitlines():
        if line.startswith("setup "):
            words = line.replace("m17 enters", "enters").split()[1:]
            for w in words:
                k, _, v = w.partition("=")
                if k in out and v.isdigit():
                    out[k] = int(v)
    return out


def snapshot(go, tag):
    """The "J <tag> A dasel=.. ... reapplied=.." line of J go, as a dict:
    A's audio fields plain, B's prefixed "B", the rest plain."""
    for line in go.splitlines():
        if line.startswith(f"J {tag} "):
            out, prefix = {}, ""
            for w in line.split()[2:]:
                if w in ("A", "B"):
                    prefix = "" if w == "A" else "B"
                elif "=" in w:
                    k, _, v = w.partition("=")
                    if k in ("dasel", "rmute", "afmute", "vol"):
                        k = prefix + k
                    out[k] = int(v) if v.lstrip("-").isdigit() else -1
            return out
    return {}


def speaker_steps(frames):
    """Band A's speaker switches frame by frame: (dasel, rmute, afmute,
    B rmute, B afmute), only the frames that change them."""
    steps = []
    for _, r in frames:
        st = ((r[0x1A] >> 2) & 1, (r[0x1A] >> 3) & 1, (r[0x1B] >> 3) & 1,
              (r[0x1A] >> 4) & 1, (r[0x1B] >> 4) & 1)
        if not steps or steps[-1] != st:
            steps.append(st)
    return steps


def speaker_step_checks(label, frames):
    """The speaker's steps in the SUB frames over one DSP voice stream, the
    owner's burst of 4FSK at each voice start (2026-12-18): to start, the
    DAC selected with A's analog and B's shut while the speaker stays shut,
    then the speaker open; to stop, the speaker shut while the DAC is still
    selected, then the DAC handed back."""
    steps = speaker_steps(frames)
    note(f"main speaker steps, {label} (dasel rmute afmute Brmute Bafmute): {steps}")
    on = next((i for i, st in enumerate(steps) if st[0] == 1), None)
    opened = next((i for i, st in enumerate(steps)
                   if on is not None and i > on and st[0] == 1 and st[2] == 0), None)
    off = next((i for i, st in enumerate(steps)
                if opened is not None and i > opened and st[0] == 0), None)
    check(f"{label} start: the DAC selected first, A's analog and B's shut, "
          "the speaker still shut",
          on is not None and steps[on][1] == 0 and steps[on][2] == 1
          and steps[on][3] == 0 and steps[on][4] == 1)
    check(f"{label} start: then the speaker opens on the DAC",
          opened is not None and steps[opened][1] == 0)
    check(f"{label} end: the speaker shut before the DAC is handed back",
          off is not None and steps[off - 1][0] == 1 and steps[off - 1][2] == 1)


def m17_call_checks(console):
    """A call as the id5100-dsp firmware hands it over (OP_RX_SYMBOLS soft
    symbols, from its make m17-voice-loop): LSF, 24 stream frames, EOT, fed
    to the M17 receiver at the DSP's 40 ms pace, must reach the decoder and
    the speaker. J go reports the speaker halfway through the call."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data",
                        "id5100_m17_call.txt")
    call = [l for l in open(path).read().split("\n") if l]
    check("dsp m17 fake: the M17 mode on a link with no DSP",
          "fake on" in console.cmd("dsp m17 fake"))
    check("mode m17", "mode set" in console.cmd("mode m17", 2.0))
    # The other tuner's receiver playing, as its squelch would open on a
    # strong carrier: its analog audio passes before the call
    console.cmd("audio b on")
    console.cmd("vol a 128")  # the head's [VOL] knob at half
    af = af_state(console.cmd("dsp", 2.0))
    note(f"main af before the call: {af}")
    check("before the call: receiver B's analog audio passes, no DSP on A",
          af.get("B", {}).get("rmute") == 1 and af["B"].get("afmute") == 0
          and af.get("A", {}).get("dasel") == 0)

    for line in call:
        console.cmd(line, 0.4)
    n0 = len(sub_frames())
    go = console.cmd("J go", 6.0)
    note("main J go: " + go)
    # The heap Codec 2's decoder left: the static RAM budget's margin
    # (linker_script.ld), so a shortfall names its cause
    # Mid-call (the J mid line) the decoder holds its share: what is left
    # must cover a prompt or a DSP route (the budget's margin)
    m = re.search(r"J mid .* heap=(\d+)", go)
    note("main heap free mid-call: " + (m.group(1) if m else "none"))
    check("M17 call: at least 6 KB of heap free while the decoder runs",
          m is not None and int(m.group(1)) >= 6144)
    note("main mem after the call: " + console.cmd("mem", 2.0))
    check(f"J go: the {len(call)} frames handed over",
          f"J played {len(call)} errors 0" in go)
    # Codec 2 on the DSP (codec 4) is tried first; with no DSP it is
    # refused and the main's own Codec 2 decodes, as the checks below see
    dspc = console.cmd("dsp", 2.0)
    m = re.search(r"codec dsp starts=(\d+) fails=(\d+) err=(-?\d+)", dspc)
    note("main codec dsp: " + (m.group(0) if m else "missing"))
    if m:
        check("M17 call without a DSP: codec 4 refused, the main's Codec 2 runs",
              m.group(1) == "0" and int(m.group(2)) >= 1)
    m17 = console.cmd("dsp m17", 2.0)
    note("main dsp m17: " + m17)
    check("M17 call: LSF, 24 stream frames with LICH and payload, EOT",
          "call frames=26 lsfs=1 streams=24 lich=24 ok=24 fn=23 " in m17)
    check("M17 call: the voice reaches the Codec 2 decoder",
          " audio=4 " in m17 and " voice=0 " not in m17)
    # Mid-call: the decoder's stream on the speaker, the DSP's DAC on A at
    # A's knob, A's analog off, and B's analog held muted while the voice
    # plays (it would play the carrier as FM noise over it)
    mid = snapshot(go, "mid")
    check("mid-call: the decoder runs, its speaker stream started",
          mid.get("codec") == 1 and mid.get("spk", 0) >= 1)
    # The speaker opens once the DSP plays (its start sent): QEMU's CPU may
    # not be there yet halfway, the steps below see it open
    shut = mid.get("afmute") == 1 and mid.get("vol") == 127
    opened = mid.get("afmute") == 0 and 0 <= mid.get("vol", 127) < 127
    check("mid-call: the DSP's DAC on A, A's analog off, the speaker shut "
          "or at A's knob",
          mid.get("dasel") == 1 and mid.get("rmute") == 0 and (shut or opened))
    check("mid-call: B's analog muted while the voice plays",
          mid.get("Brmute") == 0 and mid.get("Bafmute") == 1
          and mid.get("Bvol") == 127)
    time.sleep(3)
    speaker_step_checks("M17 call", sub_frames()[max(n0 - 1, 0):])

    # A second call, after the first one's end, with the DSP restarting
    # halfway (a hello reply out of the blue): a new speaker stream; the
    # setup sent again, the M17 mode entered again, the stream still on A
    time.sleep(3)
    enters0 = setup_counters(console.cmd("dsp", 2.0))["enters"]
    # This call on the main's Codec 2 only (codec prov 0, the bench's A/B
    # of codec 4): the DSP's codec is not tried, its failures stay put
    def prov_fails():
        m = re.search(r"codec dsp starts=\d+ fails=(\d+)",
                      console.cmd("dsp", 2.0))
        return int(m.group(1)) if m else -1
    fails0 = prov_fails()
    check("codec prov 0: the main's Codec 2 only",
          "codec prov 0 (main)" in console.cmd("codec prov 0"))
    for line in call:
        console.cmd(line, 0.4)
    go = console.cmd("J go hello", 6.0)
    note("main J go hello: " + go)
    mid2, hello = snapshot(go, "mid"), snapshot(go, "hello")
    # The frames sent while the DSP was out of its M17 mode are refused
    check("second call: the frames handed over",
          f"J played {len(call)} errors" in go)
    check("second call: a new speaker stream, the DSP's DAC on A",
          mid2.get("codec") == 1 and mid2.get("spk") == mid.get("spk", -9) + 1
          and mid2.get("dasel") == 1)
    # The reapply runs at the radio thread's next poll; read its counters
    # once J go is over rather than at a fixed point after the hello
    setup = setup_counters(console.cmd("dsp", 2.0))
    note(f"main setup after the restart: {setup}")
    check("DSP restart mid-call: the setup reapplied, the player's flags sent",
          setup["reapplied"] == mid2.get("reapplied", -9) + 1
          and setup["flags"] > mid2.get("flags", 0))
    check("DSP restart mid-call: the stream goes on on A's DAC",
          hello.get("codec") == 1 and hello.get("dasel") == 1)
    check("codec prov 0: the call ran without trying the DSP's codec",
          fails0 >= 0 and prov_fails() == fails0)
    check("codec prov 1: the DSP's codec preferred again",
          "codec prov 1 (dsp)" in console.cmd("codec prov 1"))
    after = setup_counters(console.cmd("dsp", 2.0))
    check("DSP restart: the M17 mode entered again",
          after["enters"] == enters0 + 1
          and " on=1 " in console.cmd("dsp m17", 2.0))

    # The speaker's gate on a DSP route, as a codec 4 (Codec 2 on the DSP)
    # call plays it: the route's own state, the knob as the call left it.
    # The AF steps reach the open speaker at A's volume, and close again
    rr = console.cmd("dsp voc route 1")
    time.sleep(0.5)
    dsp_route = console.cmd("dsp", 2.0)
    note("main dsp voc route 1: " + rr + " | " + " | ".join(
        l for l in dsp_route.splitlines() if l.startswith(("spk ", "af "))))
    on = af_state(dsp_route)
    console.cmd("dsp voc route 0")
    time.sleep(0.5)
    off = af_state(console.cmd("dsp", 2.0))
    note(f"af with a DSP route playing: {on}; after: {off}")
    check("a DSP route (codec 4's) opens A's speaker: DAC on, AF unmuted, A's volume",
          on.get("A", {}).get("dasel") == 1 and on["A"].get("afmute") == 0
          and 0 <= on["A"].get("vol", 127) < 127)
    check("and shuts it when the route ends",
          off.get("A", {}).get("dasel") == 0 and off["A"].get("vol") == 127)

    # The PTT held from the console in M17: the encoder starts and stops,
    # the main keeps running (it rebooted on the bench)
    tx = console.cmd("dv txtest m17 600", 6.0)
    note("main dv txtest m17: " + tx)
    check("dv txtest in M17 keys or is refused, and the main runs on",
          ("dv txtest mode 3 " in tx or "dv txtest ERR refused" in tx)
          and "OpenRTX radio" not in tx)
    check("mode fm", "mode set" in console.cmd("mode fm", 2.0))
    check("dsp m17 fake off", "fake off" in console.cmd("dsp m17 fake off"))
    dsp = console.cmd("dsp", 2.0)
    note("main dsp: " + dsp)
    check("M17 call over: the decoder stopped", " codec=0 " in dsp)
    af = af_state(dsp)
    note(f"main af after the call: {af}")
    check("after the call: B's analog passes again, no DSP on A",
          af.get("B", {}).get("rmute") == 1 and af.get("A", {}).get("dasel") == 0)
    console.cmd("audio b off")
    console.cmd("vol a 0")


# enum opmode bits (rtx.h) and what each main build runs
OPMODE_FM, OPMODE_DMR, OPMODE_M17, OPMODE_P25, OPMODE_DSTAR = 1, 2, 3, 4, 5
DIGITAL_MODES = (1 << OPMODE_DMR) | (1 << OPMODE_P25) | (1 << OPMODE_DSTAR)


def main_modes(console):
    """The modes the main runs, from its call readout (rtx_modes())."""
    m = re.search(r"modes ([0-9A-F]+)", console.cmd("call"))
    return int(m.group(1), 16) if m else 0


def head_mode(gdb, mode, tries=10):
    """The head's tuner mode once the peer brought it, or the last one read."""
    for _ in range(tries):
        m = gdb.num("state.channel.mode")
        if m == mode:
            return m
        gdb.wait_polls(20)
    return m


CALL_ACTIVE, CALL_GROUP = 0x01, 0x02  # PEER_CALL_*


def head_call(gdb, mode, flags=0, **fields):
    """Play a call the radio hears: the head's core/peer takes it as if the
    main had sent it (struct peerCall)."""
    gdb.settle()  # a relink's resync would send the main's own call over it
    call = "'peer.cpp'::node->rxCall"
    gdb.run(f"set var {call} = {{0}}")
    gdb.run(f"set var {call}.mode = {mode}")
    gdb.run(f"set var {call}.flags = {flags}")
    for k, v in fields.items():
        if isinstance(v, str):
            for i, c in enumerate(v + "\0"):
                gdb.run(f"set var {call}.{k}[{i}] = {ord(c)}")
        else:
            gdb.run(f"set var {call}.{k} = {v}")
    gdb.run("set var 'peer.cpp'::node->rxCallValid = 1")
    gdb.wait_polls(20)


CYCLE = (OPMODE_FM, OPMODE_M17, OPMODE_DMR, OPMODE_P25, OPMODE_DSTAR)  # UiFormat MODES


def offered(gdb):
    """The modes the head offers: the ones the main says it runs; a main
    built without the digital modes is made to offer them all, after the
    link is up, as a relink brings its own list back."""
    modes = gdb.peer_value(PEER_MODES)
    if modes & DIGITAL_MODES != DIGITAL_MODES:
        gdb.settle()
        modes = 0x3E
        gdb.run(f"set var 'peer.cpp'::node->rxValues._M_elems[{PEER_MODES}] = {modes}")
    return modes


def open_settings_row(gdb, mode):
    """Open a mode's row of the Settings menu from the home screen: after
    Display, Time & Date, GPS and Radio, the mode rows the head offers."""
    modes = offered(gdb)
    row = 4 + [m for m in CYCLE[1:] if modes & (1 << m)].index(mode)
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_SETTINGS_MENU}].selected = 0")
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_SETTINGS_MENU}].top = 0")
    open_menu_row(gdb, MENU_ROW_SETTINGS)
    for k in [KEY_DOWN] * row + [KEY_ENTER]:
        gdb.key(k)
    gdb.wait_polls(40)


def mode_tile(gdb):
    """Step the selected tuner's mode with the macro menu's mode tile."""
    offered(gdb)
    gdb.key(KEY_MONI | KEY_5)
    gdb.wait_polls(20)
    while gdb.num("nav.depth") > 1:
        gdb.key(KEY_ESC)


def mode_checks(console, gdb):
    """The digital modes: the head offers the modes the main says it runs,
    switches mode from the macro menu, shows each mode's call on the tuner
    card and in Last Heard, calls a station back, and opens the DMR, P25 and
    D-STAR settings."""
    modes = gdb.peer_value(PEER_MODES)
    note(f"modes the main runs: {modes:#x}")
    check("the main says which modes it runs, FM among them", modes & (1 << OPMODE_FM) != 0)
    cycle = [m for m in CYCLE if modes & (1 << m)]
    check("the head's mode cycle offers the modes the main runs",
          gdb.num(f"ortxui::nextMode({OPMODE_FM})") == (cycle + [OPMODE_FM])[1])

    # The mode tile from FM, as far as DMR
    while gdb.num("nav.depth") > 1:
        gdb.key(KEY_ESC)
    gdb.run("set var state.channel.mode = 1")
    gdb.wait_polls(40)
    cycle = [m for m in CYCLE if offered(gdb) & (1 << m)]
    for want in cycle[1:cycle.index(OPMODE_DMR) + 1]:
        mode_tile(gdb)
        note(f"mode after the mode tile: {gdb.num('state.channel.mode')} (want {want})")
    check("the macro menu's mode tile steps through the modes to DMR",
          head_mode(gdb, OPMODE_DMR) == OPMODE_DMR)
    gdb.screenshot("20_mode_tile_dmr")
    while gdb.num("nav.depth") > 1:
        gdb.key(KEY_ESC)
    gdb.settle()
    check("the DMR mode reaches the main", gdb.applied())

    gdb.run("set var state.settings.dmr_talkgroup = 3100")
    head_call(gdb, OPMODE_DMR, CALL_ACTIVE | CALL_GROUP, srcId=3138207, dstId=91, access=1)
    gdb.screenshot("21_dmr_call")
    check("a DMR call shows on the tuner card and goes in Last Heard",
          gdb.num("'heard.c'::count") >= 1
          and gdb.num("'heard.c'::entries[0].srcId") == 3138207)
    head_call(gdb, OPMODE_DMR, CALL_GROUP, srcId=3138207, dstId=91, access=1)

    mode_tile(gdb)                       # DMR, then P25
    check("the mode tile steps DMR to P25", head_mode(gdb, OPMODE_P25) == OPMODE_P25)
    head_call(gdb, OPMODE_P25, CALL_ACTIVE | CALL_GROUP, srcId=1234567, dstId=100, access=0x293)
    gdb.screenshot("22_p25_call")
    head_call(gdb, OPMODE_P25, CALL_GROUP, srcId=1234567, dstId=100, access=0x293)

    mode_tile(gdb)                       # P25, then D-STAR
    head_call(gdb, OPMODE_DSTAR, CALL_ACTIVE, src="KJ4OVA", dst="CQCQCQ",
              rpt1="W4BS   B", rpt2="W4BS   G", text="Hello from Memphis")
    gdb.screenshot("23_dstar_call")
    head_call(gdb, OPMODE_DSTAR, 0, src="KJ4OVA", dst="CQCQCQ")
    check("Last Heard keeps each station",
          gdb.num("'heard.c'::count") >= 3)

    # Last Heard: the DMR station, third down, called back privately, in DMR
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_HEARD}].selected = 0")
    gdb.run(f"set var ortxui::uiMemory.lists._M_elems[{VIEW_HEARD}].top = 0")
    open_menu_row(gdb, MENU_ROW_HEARD)
    gdb.screenshot("24_last_heard")
    offered(gdb)
    for k in [KEY_DOWN, KEY_DOWN, KEY_ENTER]:
        gdb.key(k)
    gdb.wait_polls(40)
    note(f"after calling back: talkgroup {gdb.num('state.settings.dmr_talkgroup')}, "
         f"private {gdb.num('state.settings.dmr_private_call')}, "
         f"mode {gdb.num('state.channel.mode')}")
    check("Last Heard calls the DMR station back privately",
          gdb.num("state.settings.dmr_talkgroup") == 3138207
          and gdb.num("state.settings.dmr_private_call") == 1
          and head_mode(gdb, OPMODE_DMR) == OPMODE_DMR)
    gdb.settle()
    check("the private call reaches the main's settings", gdb.applied(3))

    for mode, name in [(OPMODE_DMR, "25_settings_dmr"), (OPMODE_P25, "26_settings_p25")]:
        open_settings_row(gdb, mode)
        gdb.screenshot(name)

    gdb.run("set var state.settings.dstar_rpt1 = \"w4bs b\"")
    gdb.settle()
    open_settings_row(gdb, OPMODE_DSTAR)
    gdb.screenshot("27_settings_dstar")
    rpt1 = gdb.value("state.settings.dstar_rpt1")
    rpt2 = gdb.value("state.settings.dstar_rpt2")
    note(f"D-STAR route: RPT1 {rpt1}, RPT2 {rpt2}")
    check("a D-STAR repeater typed in RPT1 brings its gateway in RPT2",
          rpt1.startswith('"W4BS   B"') and rpt2.startswith('"W4BS   G"'))
    gdb.settle()
    check("the D-STAR route reaches the main's settings", gdb.applied(3))

    # Back to FM, as the phases after this one expect
    while gdb.num("nav.depth") > 1:
        gdb.key(KEY_ESC)
    gdb.run("set var state.channel.mode = 1")
    gdb.settle()


def digital_checks(console, gdb):
    """DMR, P25 and D-STAR on the DSP's physical layers: QEMU has no C5517,
    so a mode switch reaches the main's rtx, the DSP layer and the head, and
    nothing more is heard; a main built without them refuses them."""
    modes = main_modes(console)
    note(f"main modes: {modes:#x}")
    check("main runs FM", modes & (1 << OPMODE_FM) != 0)
    check("CAT ZM reads FM", console.cmd("ZM;") in ("ZM00;", "ZM01;"))
    check("CAT ZM refuses TETRA, which no main runs", console.cmd("ZM06;") == "?;")
    check("dv txtest keys only a digital mode (FM refused)",
          "dv txtest ERR mode" in console.cmd("dv txtest p25 500"))
    # The vocoder's speech that plays on the DSP by itself (P25, D-STAR)
    # takes the selected band's speaker as M17's does: DASEL on, AF unmuted
    console.cmd("dsp voc spk 1")
    time.sleep(0.3)
    on = af_state(console.cmd("dsp", 2.0))
    console.cmd("dsp voc spk 0")
    time.sleep(0.3)
    off = af_state(console.cmd("dsp", 2.0))
    note(f"af with the vocoder's speech on: {on}, off: {off}")
    check("the vocoder's speech on the DSP switches its band's speaker on",
          any(on.get(b, {}).get("dasel") == 1 and on[b].get("afmute") == 0
              for b in ("A", "B")))
    # The route plays at once (DMR's AMBE+2, P25, D-STAR): the speaker's
    # gate (voice-start-fix) opens on it without the player's start
    spk = console.cmd("dsp voc spk 1")
    time.sleep(0.3)
    dsp_on = console.cmd("dsp", 2.0)
    console.cmd("dsp voc spk 0")
    time.sleep(0.3)
    check("a vocoder route counts as playing for the speaker's gate",
          "playing=1" in dsp_on)
    check("and off again when it ends",
          all(off.get(b, {}).get("dasel") == 0 for b in ("A", "B")))
    auto = [console.cmd(c) for c in ("phy auto", "phy auto 0x10", "phy auto off")]
    note(f"main phy auto without a DSP: {auto}")
    check("phy auto refuses without a DSP, bad bits, and off when not on",
          "phy auto ERR nodsp" in auto[0] and "phy auto ERR bits" in auto[1]
          and "phy auto ERR off" in auto[2])
    if modes & DIGITAL_MODES != DIGITAL_MODES:
        check("a main without the digital modes refuses them",
              console.cmd("mode p25") == "?" and console.cmd("ZM04;") == "?;"
              and "want 0 on 0" in console.cmd("phy"))
        return

    for name, mode, zm, phy in (("p25", OPMODE_P25, "ZM04;", 6),
                                ("dstar", OPMODE_DSTAR, "ZM05;", 7),
                                ("dmr", OPMODE_DMR, "ZM03;", 5)):
        check(f"mode {name} taken", "mode set" in console.cmd(f"mode {name}"))
        gdb.wait_polls(20)
        call = console.cmd("call")
        note(f"main call ({name}): {call}")
        check(f"{name}: the rtx runs it", f"call mode {mode} " in call)
        check(f"{name}: CAT ZM reads it", console.cmd("ZM;") == zm)
        check(f"{name}: CAT MD reads no FM mode", console.cmd("MD;") == "?;")
        p = console.cmd("phy")
        note(f"main phy ({name}): {p}")
        # No DSP: the layer is asked for, the DSP never takes it
        check(f"{name}: the DSP's physical layer asked for, none without a DSP",
              f"phy want {phy} on 0 " in p and " avail 0 " in p)
        check(f"{name}: the head shows the mode the main set",
              head_mode(gdb, mode) == mode)
        if name == "dmr":
            # DMR TX is off until the bench lets it (dmr tx on, kept in
            # the store; this EEPROM has none): no key-up, as before DMR TX
            st = console.cmd("dmr tx", 2.0)
            note(f"main dmr tx at boot: {st}")
            has_flag = st != "?"
            if has_flag:
                check("dmr tx: off at boot without the store's flag",
                      st.startswith("dmr tx off ") and st.endswith(" ok"))
            r = console.cmd("dv txtest 300", 6.0)
            note(f"main dv txtest (dmr, off): {r}")
            check("dmr: dv txtest refused while DMR TX is off",
                  r.startswith("dv txtest ERR dmr"))
            if has_flag:
                # On: DMR transmits in direct mode on the DSP's sink; without
                # a DSP the PTT finds no sink to start and nothing keys
                on = console.cmd("dmr tx on", 2.0)
                note(f"main dmr tx on: {on}")
                check("dmr tx on: taken, not stored without an OpenRTX store",
                      on.startswith("dmr tx on (not stored") and on.endswith(" ok"))
                check("dmr tx reads on",
                      console.cmd("dmr tx", 2.0).startswith("dmr tx on "))
                r = console.cmd("dv txtest 300", 6.0)
                note(f"main dv txtest (dmr, on): {r}")
                check("dmr: dv txtest takes the mode with DMR TX on",
                      "dv txtest mode" in r)
                off = console.cmd("dmr tx off", 2.0)
                check("dmr tx off: DMR refuses again",
                      off.startswith("dmr tx off ")
                      and console.cmd("dv txtest 300", 6.0).startswith(
                          "dv txtest ERR dmr"))
            # The PA gating diagnostic answers, keyed or refused (only the
            # builds with id5100_digital_tx have it)
            r = console.cmd("pa gate 120", 4.0)
            note(f"main pa gate: {r}")
            check("pa gate answers in digital TX builds",
                  r.startswith("pa gate") or r == "?")
            # DMR's DSP-timed bursts: the timing set, no DSP to report
            r = console.cmd("dmr tx offset -48 hold 40 lead 1500 lag 300", 2.0)
            note(f"main dmr tx: {r}")
            check("dmr tx takes the offset, hold, lead and lag (digital TX "
                  "builds)",
                  ("offset -48 hold 40 lead 1500 lag 300 reports 0" in r
                   and "pa armed 0" in r) or r == "?")
            console.cmd("dmr tx offset -50 hold 10 lead 0 lag 0", 2.0)

    # dmr dump: nothing kept before on; no DMR call heard here (no DSP), so
    # an empty dump; on and off; bad arguments refused
    dump = [console.cmd(c) for c in ("dmr dump st", "dmr dump", "dmr dump on",
                                     "dmr dump", "dmr dump off", "dmr dump",
                                     "dmr dump x")]
    note(f"main dmr dump without a call: {dump}")
    check("dmr dump: off until on, an empty dump, off, bad arguments refused",
          "DMRDUMP frames 0 call 0 kept 0" in dump[0]
          and "DMRDUMP ERR off" in dump[1] and "DMRDUMP ON" in dump[2]
          and "DMRDUMP 0 from 0" in dump[3] and "DMRDUMP END lost 0" in dump[3]
          and "DMRDUMP OFF" in dump[4] and "DMRDUMP ERR off" in dump[5]
          and "DMRDUMP ERR args" in dump[6])

    # The other tuner on the selected one's frequency, the selected in a
    # digital mode: held (it would play the carrier as FM noise)
    st = console.cmd("st").replace("\r\n", " | ")
    m = re.search(r"\| A (\d+) sql", st)
    was = re.search(r"alt ch (\d+)", st)
    if m and was:
        console.cmd(f"alt {m.group(1)}")
        gdb.wait_polls(40)
        held = console.cmd("st")
        console.cmd(f"alt {was.group(1)}")
        gdb.wait_polls(40)
        free = console.cmd("st")
        note(f"st with B on A's frequency in a digital mode: {held.splitlines()[0]}")
        check("B held on A's frequency while A runs a digital mode",
              "held 1 " in held and "held 0 " in free)

    # Back to FM through CAT: the DSP's layer let go
    check("CAT ZM00 back to FM, silent", console.cmd("ZM00;") == "")
    gdb.wait_polls(20)
    check("FM: the rtx runs it", f"call mode {OPMODE_FM} " in console.cmd("call"))
    check("FM: the DSP's physical layer let go", "phy want 0 " in console.cmd("phy"))
    m = head_mode(gdb, OPMODE_FM)
    note(f"head mode after ZM00: {m}")
    check("FM: the head shows it", m == OPMODE_FM)


def digital_settings(sys_, console, gdb):
    """The digital modes' identities, set on the head, reach the main."""
    # Written on the head once its link is settled (a relink's resync
    # overwrites a write made during it), read until the main has them
    want = lambda ids: ("ids dmr 3100001 tg 91 " in ids and " 10100 nac 3A1 " in ids
                        and ids.endswith("tot 4"))
    for _ in range(3):
        gdb.settle()
        gdb.run("set var state.settings.dmr_id = 3100001")
        gdb.run("set var state.settings.dmr_talkgroup = 91")
        gdb.run("set var state.settings.p25_nac = 0x3A1")
        gdb.run("set var state.settings.p25_dstId = 10100")
        gdb.run("set var state.settings.tx_timeout = 4")
        for _ in range(4):
            gdb.wait_polls(40)
            ids = console.cmd("ids")
            if want(ids):
                break
        if want(ids):
            break
    note(f"main ids: {ids}")
    # The console sets them too, as the head's screens do, and refuses 0
    set_ids = console.cmd("ids p25 1234567 1234")
    check("ids p25 sets the P25 unit ID and talkgroup on the main",
          "p25 1234567 1234 " in set_ids)
    check("ids p25 0 is refused", "ids ERR value" in console.cmd("ids p25 0"))
    ts = console.cmd("ids ts 1")
    cc = console.cmd("ids cc 7")
    check("ids ts and ids cc set DMR's timeslot and colour code",
          " cc 7 ts 1 " in cc and " ts 1 " in ts
          and "ids ERR value" in console.cmd("ids ts 3")
          and "ids ERR value" in console.cmd("ids cc 16"))
    console.cmd("ids ts 2")
    console.cmd("ids cc 1")
    console.cmd("ids p25 0x2A 10100")  # back to what the checks below set
    check("digital identities set on the head reach the main",
          "ids dmr 3100001 tg 91 " in ids and " 10100 nac 3A1 " in ids
          and ids.endswith("tot 4"))
    return ids


def storage_checks(sys_, console, gdb, stock):
    """Stock EEPROM, backup, eeinit, codeplug and settings over the link."""
    note("main eest: " + console.cmd("eest"))
    check("main: stock EEPROM not initialised, head told",
          "not-initialised" in console.cmd("eest") and gdb.store_state() == 1)
    check("eeinit refused before a backup", "EEINIT ERR" in console.cmd("eeinit"))

    t = time.time()
    dump = console.dump()
    note(f"eedump: {len(dump)} bytes in {time.time() - t:.0f} s")
    open(os.path.join(OUT, "eeprom_backup.bin"), "wb").write(dump)
    check("eedump returns the stock EEPROM unchanged (nothing written before eeinit)", dump == stock)

    check("eeinit after the backup", "EEINIT OK" in console.cmd("eeinit"))
    gdb.wait_polls(80)
    note("main eest: " + console.cmd("eest"))
    check("head told the storage is initialised", gdb.store_state() == 0)

    # A codeplug, written to the main over the link as a head would
    ok = peer.pb().STORE_OK
    for i, ch in enumerate(TEST_CODEPLUG):
        r = sys_.tap.request(True, peer.K_CHANNEL, i, peer.pack_channel(ch))
        check(f"codeplug write: channel {i} ({ch['name']})", r.status == ok)
    r = sys_.tap.request(True, peer.K_BANK, 0, peer.pack_bank({"name": "Simplex", "channels": [0, 1]}))
    check("codeplug write: bank 0", r.status == ok)
    note("main eest: " + console.cmd("eest"))

    # A setting changed on the head settles and is written back
    gdb.run("set var state.settings.brightness = 37")
    gdb.run("set var state.settings.utc_timezone = -10")
    gdb.run("set var state.settings.crispText = 1")
    gdb.wait_polls(240)
    s = peer.area_settings(sys_.tap.area() or b"")
    note(f"head settings at the main: {s}")
    check("head setting written back to its area on the main once settled",
          s is not None and s["brightness"] == 37 and s["utc_timezone"] == -10 and s["crisp_text"])

    digital_settings(sys_, console, gdb)

    open_channels(gdb)
    gdb.screenshot("07_channels")
    check("Channels view open", "Channels" in gdb.value("nav.stack"))
    names = channel_names(gdb)
    note(f"head channel list from the main: {names}")
    check("head channel list populated from the main", names == [c["name"] for c in TEST_CODEPLUG])
    channel_fields(gdb, "head")

    # Tuner A is now on a channel from memory and its VFO elsewhere: what a
    # restart must bring back
    st = save_tuners(console, gdb, "after a restart")
    check("before the restart: tuner A on a channel from memory, its VFO elsewhere",
          "active A" in st and " mode 1 " in tuners_saved["after a restart"].split("|")[0]
          and tuners_saved["after a restart"].split()[2] != tuners_saved["after a restart"].split()[4])

    # A setting changed just before the main powers the radio down: the head's
    # shutdown saves it (state_terminate) and writes it back before SHUTDOWN
    gdb.run("set var state.settings.brightness = 55")
    gdb.wait_polls(8)
    gdb.run("disable 1")                        # no more key polls: the UI stops
    gdb.run("break peer_shutdown")
    sys_.tap.send_head(peer.link_msg(power_off=True))
    gdb.run("continue")
    gdb.run("finish")                           # the settings are written back
    dirty = gdb.value("'peer_storage.c'::dirty")
    note(f"head returned from peer_shutdown: devStatus {gdb.value('state.devStatus')}, dirty {dirty}")
    s = peer.area_settings(sys_.tap.area() or b"")
    check("setting changed just before the power-off reached the head's area on the main",
          s is not None and s["brightness"] == 55 and s["utc_timezone"] == -10)

    after = console.dump()
    path = os.path.join(OUT, "eeprom_after.bin")
    open(path, "wb").write(after)
    s = settings_in(after)
    note(f"settings in the EEPROM: {s}")
    check("head settings written to the main's EEPROM", s is not None and s["brightness"] == 55
          and s["utc_timezone"] == -10 and s["crisp_text"])
    check("calibration untouched", after[CAL_ADDR:CAL_ADDR + CAL_LEN] == stock[CAL_ADDR:CAL_ADDR + CAL_LEN])
    check("nothing written past the OpenRTX area", after[0x30000:] == stock[0x30000:])
    return path


def tuners_line(console):
    """The main's st tuners line, each tuner's channel, VFO and mode: not the squelch,
    which the [SQL] knobs set again at boot."""
    st = console.cmd("st")
    line = next((l.strip() for l in st.splitlines() if l.startswith("tuners:")), "")
    return re.sub(r" S\d+", "", line), st


def save_tuners(console, gdb, label):
    """Let the tuners settle past the main's 3 s save delay; keep its st line for label."""
    time.sleep(5.0)
    gdb.wait_polls(40)
    line, st = tuners_line(console)
    tuners_saved[label] = line
    note(f"tuners to come back ({label}): {line}; main st: {st.replace(chr(13) + chr(10), ' | ')}")
    return st


def restored_checks(console, label, active):
    """After a start on a saved EEPROM: the tuners as saved, nothing counted at boot."""
    line, st = tuners_line(console)
    note(f"main st {label}: {st.replace(chr(13) + chr(10), ' | ')}")
    check(f"{label}: tuner {active} selected, no selection change counted at boot",
          f"active {active} " in st and "selected changed 0 times" in st)
    check(f"{label}: both tuners back as saved (channel, VFO, mode)",
          bool(line) and line == tuners_saved.get(label))


def swap_and_dump(console, gdb):
    """F2 selects tuner B; once saved, dump the EEPROM for a start on it."""
    while gdb.num("nav.depth") > 1:              # the tuner screen takes F2
        gdb.key(KEY_ESC)
    gdb.key(KEY_F2)
    gdb.wait_polls(60)
    st = save_tuners(console, gdb, "after F2 and a restart")
    check("F2 before the restart: tuner B selected", "active B" in st)
    path = os.path.join(OUT, "eeprom_swapped.bin")
    open(path, "wb").write(console.dump())
    return path


def power_checks(console, gdb, phase):
    """Power key off and on, and a supply failure, on a running radio."""
    # A setting changed just before the long press: the head's shutdown saves it
    gdb.run("set var state.settings.brightness = 66")
    gdb.wait_polls(8)
    tuned = gdb.num("state.channel.rx_frequency")  # the main saves it at power-off
    gdb.run("disable 1")
    gdb.run("break gpsId5100_terminate")          # just after the shutdown is sent
    mark = len(link_log(phase))
    gdb.start("continue")
    press_key(800)
    gdb.wait("continue", 30)
    time.sleep(1.0)
    log = link_log(phase)[mark:]
    i_off = next((i for i, l in enumerate(log) if "main>head LINK POWER_OFF" in l), None)
    i_sd = next((i for i, l in enumerate(log) if "head>main LINK SHUTDOWN" in l), None)
    note("link at the long press: " + " | ".join(l.strip() for l in log
                                                  if "VALUES" not in l and "PING" not in l and "PONG" not in l))
    check("long press: the main says power off, the head answers shutdown",
          i_off is not None and i_sd is not None and i_off < i_sd)
    check("the head's settings flush reaches the main before its shutdown",
          i_off is not None and i_sd is not None
          and any("head>main STORE WRITE NVM" in l for l in log[i_off:i_sd])
          and any("main>head STORE REPLY OK NVM" in l for l in log[i_off:i_sd]))
    check("after the shutdown the main drops PCON, holds the SUB in reset and idles",
          main_off_state("main after the shutdown"))
    check("the main's console is silent while off", console.cmd("eest") == "")

    press_key(150)
    time.sleep(1.0)
    check("a short press leaves the radio off", main_off_state("main after a short press"))

    press_key(800)
    time.sleep(2.0)
    note("main eest after the long press: " + console.cmd("eest"))
    check("a long press brings the radio back on (PCON high, console answers)",
          main_on() and "store ok" in console.cmd("eest"))

    # The head's 8 V returns with PCON: reset it, it boots from the main's EEPROM
    gdb.run("delete 2")
    gdb.run("set var state.settings.brightness = 1")   # gone with the reset
    gdb.run("monitor system_reset")
    gdb.retune_systick()
    gdb.wait_polls(80)
    note(f"head after power-on: link up {gdb.link_up()}, "
         f"brightness {gdb.value('state.settings.brightness')}")
    check("the head links again after power-on", gdb.link_up())
    check("the setting saved by the head's shutdown came back from the main's EEPROM",
          gdb.num("state.settings.brightness") == 66)
    retuned = gdb.num("state.channel.rx_frequency")
    note(f"frequency before the power-off {tuned}, after {retuned}")
    check("the frequency the main saved at power-off came back from its own area",
          retuned == tuned and tuned != 430000000)
    gdb.screenshot("09_after_power_key")

    # Supply failure: no handshake, PCON low at once; on again with the supply
    mark = len(link_log(phase))
    monitor("qom-set /machine pin-p1 0x00")
    time.sleep(0.5)
    check("PDV low: the main drops PCON and idles", main_off_state("main with PDV low"))
    check("PDV low: no power-off message to the head",
          not any("POWER_OFF" in l for l in link_log(phase)[mark:]))
    monitor("qom-set /machine pin-p1 0x02")
    time.sleep(2.0)
    check("supply back: the radio comes back on without the key (power state kept)",
          main_on() and "store ok" in console.cmd("eest"))


def dc_connect_off(eeprom):
    """An EEPROM left by a power-off with the key: off at DC connect until the key."""
    img = bytearray(open(eeprom, "rb").read())
    img[0xFF] = 0                                 # what power_off() writes
    path = os.path.join(OUT, "eeprom_off.bin")
    open(path, "wb").write(img)
    run = System(path, "_dc")
    try:
        gdb, console = run.gdb, run.console
        gdb.wait_polls(40)
        check("DC connect after a power-off by the key: the radio stays off",
              main_off_state("main at DC connect") and console.cmd("eest") == "")
        press_key(800)
        time.sleep(2.0)
        gdb.wait_polls(120)
        note(f"head: link up {gdb.link_up()}")
        check("the key brings it on and the head links",
              main_on() and "store ok" in console.cmd("eest") and gdb.link_up())
    except Exception as e:
        check(f"DC connect phase ran to the end ({e})", False)
    finally:
        run.close()


# ---- direct-carrier FSK ---------------------------------------------------------

FSK_TONES = [3, 1, 4, 0, 6, 5, 2, 0, 7, 3]      # FT8-like, 160 ms each
FSK_K = 5000                                     # mHz per REFC count, as set below


def sub_frames(phase=""):
    """The SUB's register file after each frame in sub.log: (time, regs)."""
    out, regs = [], bytearray(0x20)
    try:
        lines = [l for l in open(os.path.join(OUT, f"main_sub{phase}.log")) if " FC " in l]
    except FileNotFoundError:
        return out
    for l in lines:
        raw = bytes.fromhex(l.split(" FC ", 1)[1].split(" FE", 1)[0])
        data, i = [], 1
        while i < len(raw):                      # FF x escapes a byte >= 0xFB
            if raw[i] == 0xFF and i + 1 < len(raw):
                data.append(0xF0 | raw[i + 1])
                i += 2
            else:
                data.append(raw[i])
                i += 1
        regs[raw[0]:raw[0] + len(data)] = bytes(data)
        out.append((float(l.split()[0]), bytes(regs)))
    return out


def keyed_spans(frames):
    """(first frame keyed, first frame after) index pairs: reg 0x1E bit 0."""
    spans, on = [], None
    for i, (_, r) in enumerate(frames):
        if r[0x1E] & 1 and on is None:
            on = i
        elif not r[0x1E] & 1 and on is not None:
            spans.append((on, i))
            on = None
    return spans


def div_round(a, b):
    q = abs(a) // abs(b)
    if 2 * (abs(a) - q * abs(b)) >= abs(b):
        q += 1
    return q if (a < 0) == (b < 0) else -q


def fsk_load(console, tones):
    console.cmd(f"fsk load test 160000 6250 {len(tones)} 0", wait=0.5)
    return console.cmd("fsk sym " + "".join(f"{t:02X}01" for t in tones), wait=0.5)


def fsk_stream_check(console, label):
    out = console.cmd("fsk rx a", wait=2.5)
    console.send("\r")
    out += console.until("FSK END", 10)
    rows = re.findall(r"R ([0-9A-F]{4}) ([0-9A-F]{100})\r\n", out)
    nums = [int(n, 16) for n, _ in rows]
    check(f"{label}: the discriminator stream sends numbered lines of 25 samples until a byte",
          len(rows) >= 3 and nums == list(range(nums[0], nums[0] + len(nums)))
          and "FSK END byte rx" in out)


def fsk_checks(console):
    """The direct-carrier FSK engine on the console, observed in the SUB frames.
    Returns whether the main transmits, None if it has no FSK modes."""
    console.cmd(f"fsk par a k {FSK_K}", wait=0.5)
    par = console.cmd("fsk par a", wait=0.5)
    if "fsk ERR off" in par:
        # Built without -Did5100_digimodes: every fsk command says so
        check("fsk: a main without the FSK modes answers fsk ERR off",
              "fsk ERR off" in console.cmd("fsk cal 146520000", wait=0.5))
        return None
    centre = int(re.search(r" c (\d+)", par).group(1))
    fsk_load(console, FSK_TONES)
    probe = console.cmd("fsk cal 146520000", wait=0.5)
    tx = os.environ.get("MAIN_TX")
    tx = (tx == "1") if tx is not None else ("fsk cal ok" in probe)
    note(f"fsk: {'TX' if tx else 'receive-only'} main (MAIN_TX={os.environ.get('MAIN_TX')}), "
         f"REFC centre {centre}")
    if "fsk cal ok" in probe:
        console.cmd("fsk stop", wait=0.5)
        console.until("FSK END", 10)

    if not tx:
        go = console.cmd("fsk go 144175000 100 300", wait=1.0)
        check("fsk: a receive-only main refuses to key (go and cal)",
              "fsk ERR notx" in go and "fsk ERR notx" in probe)
        check("fsk: a receive-only main never sends the SUB TX mode",
              not any(r[0x1E] & 1 for _, r in sub_frames()))
        fsk_stream_check(console, "fsk, receive-only main")
        return tx

    refused = [console.cmd(c, wait=0.5) for c in ("fsk go 137000000 0", "fsk cal 162550000",
                                                  "fsk go 470000000 0")]
    # Past 148 MHz by the tones: REFC made coarse enough to get there
    console.cmd("fsk par a k 50000", wait=0.5)
    refused.append(console.cmd("fsk go 147995000 5000", wait=0.5))
    console.cmd(f"fsk par a k {FSK_K}", wait=0.5)
    check("fsk: refused outside 144-148 / 420-450 MHz (137, 162.55, 470 MHz, tones past 148)",
          all("fsk ERR band" in r for r in refused))
    check("fsk: refused off the 5 kHz grid", "fsk ERR inval" in console.cmd("fsk go 144174500 0", wait=0.5))
    check("fsk: refused past REFC's range", "fsk ERR range" in console.cmd("fsk go 144175000 -2000", wait=0.5))
    console.cmd("fsk max 1", wait=0.5)
    check("fsk: refused past the key-up ceiling",
          "fsk ERR toolong" in console.cmd("fsk go 144175000 100 300", wait=0.5))
    console.cmd("fsk max 30", wait=0.5)

    # A table, played to its end
    n0 = len(sub_frames())
    out = console.cmd("fsk go 144175000 100 300", wait=0.5) + console.until("FSK END", 30)
    check("fsk: the table plays to its end", "fsk go ok 1600" in out and "FSK END done sym 10/10" in out)
    time.sleep(1.0)
    frames = sub_frames()[n0:]
    spans = keyed_spans(frames)
    seq, times = [], []
    if spans:
        on, off = spans[0]
        for t, r in frames[on:off]:
            if not seq or r[0x1C] != seq[-1]:
                seq.append(r[0x1C])
                times.append(t)
    want = []
    for tone in FSK_TONES:
        v = centre + div_round(100000 + tone * 6250, FSK_K)
        if not want or want[-1] != v:
            want.append(v)
    note(f"fsk: REFC while keyed {seq}, the table's {want}")
    check("fsk: REFC (SUB reg 0x1C) follows the table symbol by symbol while keyed",
          len(spans) == 1 and seq == want)
    gaps = [b - a for a, b in zip(times[1:], times[2:])]
    check("fsk: the symbols are paced by the engine (even gaps between REFC changes)",
          len(gaps) >= 5 and max(gaps) < 1.6 * min(gaps))
    after = frames[spans[0][1]][1] if spans and spans[0][1] < len(frames) else None
    last = frames[-1][1] if frames else None
    check("fsk: the mic is off the modulator while keyed, back at unkey (SUB reg 0x19 bit 1)",
          bool(spans) and not frames[spans[0][0]][1][0x19] & 0x02
          and after is not None and after[0x19] & 0x02)
    check("fsk: unkey puts REFC back to the calibration's", last is not None and last[0x1C] == centre)

    # Low power whatever the power asked, and the ceiling
    console.cmd("txpwr 50000", wait=0.5)
    console.cmd("fsk max 2", wait=0.5)
    n0 = len(sub_frames())
    console.cmd("fsk cal 146520000", wait=0.5)
    st = console.cmd("fsk", wait=0.5)
    out = st + console.until("FSK END", 20)
    check("fsk: a data carrier keys at Low with High asked (fsk status lvl 2)",
          "fsk cal" in st and " lvl 2" in st)
    time.sleep(0.5)
    frames = sub_frames()[n0:]
    check("fsk: the key-up ceiling unkeys a calibration carrier",
          "FSK END timeout" in out and len(keyed_spans(frames)) == 1)
    console.cmd("fsk max 30", wait=0.5)

    # A console byte stops a table
    fsk_load(console, FSK_TONES * 3)
    n0 = len(sub_frames())
    console.cmd("fsk go 144175000 100 300", wait=1.0)
    console.send("\r")
    out = console.until("FSK END", 15)
    time.sleep(0.5)
    check("fsk: a console byte stops a playing table and unkeys",
          "FSK END byte" in out and len(keyed_spans(sub_frames()[n0:])) == 1)
    fsk_stream_check(console, "fsk, TX main")
    return tx


def fsk_dsp_checks(console, tx):
    """The DSP path of the FSK engine (fsk d...) with no DSP: every command
    that needs one refuses, nothing keys; the unit id and the DSP gain."""
    if tx is None:  # no FSK modes on this main
        return
    uid = console.cmd("fsk id", wait=0.5)
    check("fsk: fsk id gives the unit id (the factory calibration's CRC-32)",
          re.search(r"fsk id [0-9A-F]{8} cal (factory|default)", uid) is not None)
    par = console.cmd("fsk par a h 61", wait=0.5) + console.cmd("fsk par a v 40", wait=0.5)
    check("fsk: fsk par takes the DSP gain (h) and the DV reg 6 (v)",
          " h 61 v 40" in par)
    console.cmd("fsk par a v -1", wait=0.5)
    n0 = len(sub_frames())
    out = {c: console.cmd(c, wait=0.8) for c in (
        "fsk dsp", "fsk dload t 500000 0 4", "fsk dload q 300000000 0 85 319 8",
        "fsk dsym 0123", "fsk dlev 0 1000 -1000", "fsk dlev @3 1500 -1500",
        "fsk dlev @9 1", "fsk dgo 144175000 0", "fsk drx a", "fsk drel")}
    note("fsk dsp path without a DSP: " + "; ".join(v.strip() for v in out.values()))
    check("fsk: with no DSP, fsk dsp / dload / drx answer nodsp",
          all("fsk ERR nodsp" in out[c] for c in ("fsk dsp", "fsk dload t 500000 0 4",
                                                    "fsk drx a")))
    check("fsk: fsk dsym and fsk dgo refuse without a loaded DSP table",
          "fsk ERR incomplete" in out["fsk dsym 0123"]
          and ("fsk ERR incomplete" if tx else "fsk ERR notx") in out["fsk dgo 144175000 0"])
    check("fsk: fsk dlev takes the levels, continues them with @N, refuses a gap; drel answers",
          "fsk dlev ok 3" in out["fsk dlev 0 1000 -1000"]
          and "fsk dlev ok 5" in out["fsk dlev @3 1500 -1500"]
          and "fsk ERR inval" in out["fsk dlev @9 1"] and "fsk drel ok" in out["fsk drel"])
    check("fsk: an 8-bit DSP table without a DSP: nodsp",
          "fsk ERR nodsp" in out["fsk dload q 300000000 0 85 319 8"])
    time.sleep(0.5)
    check("fsk: the DSP path keyed nothing", not keyed_spans(sub_frames()[n0:]))
    console.cmd("fsk par a h 0", wait=0.5)


def sub_log_lines():
    path = os.path.join(OUT, "main_sub.log")
    return [l.strip() for l in open(path)] if os.path.exists(path) else []


def sub_diag_checks(console):
    """The `sub` console command against QEMU's SUB stand-in (bench kit M0)."""
    out = console.cmd("sub pins")
    note("main sub pins: " + out.replace("\r\n", " | "))
    check("sub pins: SUB released (PH7 input, high), SCACK high, SCRXD high",
          "SCRES(PH7)i=1" in out and "SCACK(PH6)i=1" in out and "SCRXD(PH1)i=1" in out)
    out = console.cmd("sub hello", wait=2.0)
    note("main sub hello: " + out.replace("\r\n", " | "))
    check("sub hello: the stand-in's version read back (SCRXD request, grant)",
          "version 3.01-E00 / 1.00-E00" in out and "matches the e7" in out)
    check("sub hello: the stand-in logged a whole reply",
          any("SUB>MAIN" in l and "hello reply" in l and "cut short" not in l
              for l in sub_log_lines()))
    n0 = len(sub_log_lines())
    out = console.cmd("sub raw FC 1A 09 FE")
    time.sleep(0.3)
    new = sub_log_lines()[n0:]
    check("sub raw: the frame reaches the SUB as sent",
          "sub raw: ok" in out and any("MAIN>SUB FC 1A 09 FE" in l for l in new))
    out = console.cmd("sub trace 3")
    note("main sub trace: " + out.replace("\r\n", " | "))
    check("sub trace: the raw frame is the latest, acknowledged",
          any(l.rstrip().endswith("ok  4: FC 1A 09 FE") for l in out.splitlines()))
    n0 = len(sub_log_lines())
    r1 = console.cmd("sub raw FB 02 FE")
    r2 = console.cmd("sub raw FC 1E 01 FE")
    r3 = console.cmd("sub raw FC 1D 80 FF 01 FE")   # escaped F1 lands in 0x1E
    time.sleep(0.3)
    new = sub_log_lines()[n0:]
    check("sub raw: refuses the loader entry and TX mode, sends nothing",
          "FB 02 enters" in r1 and "sets TX mode" in r2 and "sets TX mode" in r3
          and not any("MAIN>SUB" in l for l in new))
    n0 = len(sub_log_lines())
    out = console.cmd("sub sync")
    time.sleep(0.5)
    new = sub_log_lines()[n0:]
    check("sub sync: the whole register image goes again (FC 00 .. 31 registers)",
          "sub sync" in out and any("MAIN>SUB FC 00 " in l and "regs 0x00..0x1E" in l
                                    for l in new))
    out0 = console.cmd("sub rate", wait=3.0)
    out1 = console.cmd("sub rate 100", wait=3.0)
    note("main sub rate: " + out0 + " || " + out1)
    pace = re.search(r"pace (\d+)", out1)
    n0 = len(sub_log_lines())
    raw = console.cmd("sub raw FC 1A 01 FE", wait=1.5)
    time.sleep(0.3)
    slow_ok = "sub raw: ok" in raw and any("MAIN>SUB FC 1A 01 FE" in l
                                           for l in sub_log_lines()[n0:])
    out2 = console.cmd("sub rate 0", wait=3.0)
    check("sub rate: default pace shown, 100 kbit/s slows the loop and a frame "
          "still lands, 0 restores the default",
          "(default)" in out0 and pace is not None and int(pace.group(1)) > 8
          and slow_ok and "(default)" in out2)
    console.cmd("sub sync")


def main():
    os.makedirs(OUT, exist_ok=True)
    stock = stock_eeprom(os.path.join(OUT, "eeprom_stock.bin"))

    run = System(os.path.join(OUT, "eeprom_stock.bin"), "")
    try:
        gdb, console = run.gdb, run.console
        # Boot, link handshake, GPS on with time sync
        gdb.wait_polls(80)
        gdb.run("set var state.settings.gps_enabled = 1")
        gdb.run("set var state.settings.gpsSetTime = 1")
        note(f"head link up: {gdb.link_up()}")
        gdb.screenshot("01_boot")
        radio_checks(run, console, gdb)
        sub_diag_checks(console)
        dual_checks(console, gdb)
        dsp_update_checks(console)
        voice_checks(console)
        digital_checks(console, gdb)
        mode_checks(console, gdb)
        eeprom = storage_checks(run, console, gdb, stock)
        try:
            fsk_dsp_checks(console, fsk_checks(console))
        except Exception as e:
            check(f"fsk checks ran to the end ({e})", False)
    except Exception as e:
        check(f"phase 1 ran to the end ({e})", False)
        note("main eest: " + run.console.cmd("eest"))
        note("main registers: " + monitor_out("info registers"))
        monitor_out("pmemsave 0 0x20000 ram.bin")   # short: the monitor echoes slowly
        time.sleep(3)
        if os.path.exists("ram.bin"):
            shutil.move("ram.bin", os.path.join(OUT, "main_ram.bin"))
        eeprom = None
    finally:
        run.close()

    # Both CPUs again, on the EEPROM as the first run left it
    if eeprom:
        run = System(eeprom, "_restart")
        try:
            gdb, console = run.gdb, run.console
            gdb.wait_polls(80)
            check("main came on at DC connect (left on)", main_on())
            restored_checks(console, "after a restart", "A")
            note("main eest after restart: " + console.cmd("eest"))
            note(f"head after restart: brightness {gdb.value('state.settings.brightness')}, "
                 f"timezone {gdb.value('state.settings.utc_timezone')}, "
                 f"crisp {gdb.value('state.settings.crispText')}, store state {gdb.store_state()}")
            ids = console.cmd("ids")
            note(f"main ids after restart: {ids}")
            check("digital identities persisted on the main across a restart",
                  "ids dmr 3100001 tg 91 " in ids and " 10100 nac 3A1 " in ids
                  and ids.endswith("tot 4"))
            check("settings persisted on the main across a restart",
                  gdb.num("state.settings.brightness") == 55
                  and gdb.num("state.settings.utc_timezone") == -10
                  and gdb.num("state.settings.crispText") == 1)
            open_channels(gdb)
            gdb.screenshot("08_channels_after_restart")
            check("head channel list from the main after a restart",
                  channel_names(gdb) == [c["name"] for c in TEST_CODEPLUG])
            channel_fields(gdb, "after restart")
            swapped = swap_and_dump(console, gdb)
            power_checks(console, gdb, "_restart")
        except Exception as e:
            check(f"restart phase ran to the end ({e})", False)
            swapped = None
        finally:
            run.close()

        # Both CPUs again, on the EEPROM left with tuner B selected
        if swapped:
            run = System(swapped, "_swap")
            try:
                run.gdb.wait_polls(80)
                check("main came on at DC connect after the swap", main_on())
                restored_checks(run.console, "after F2 and a restart", "B")
            except Exception as e:
                check(f"swap restart phase ran to the end ({e})", False)
            finally:
                run.close()
        dc_connect_off(eeprom)

    failed = [n for n, ok in checks if not ok]
    note(f"RESULT: {len(checks) - len(failed)}/{len(checks)} checks passed")
    open(os.path.join(OUT, "report.txt"), "w").write("\n".join(report) + "\n")


if __name__ == "__main__":
    main()
    sys.exit(0 if checks and all(ok for _, ok in checks) else 1)
