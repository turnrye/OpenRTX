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
  - power key: a long press sends POWER_OFF, a setting changed just before reaches the
    main's EEPROM, the head answers SHUTDOWN and the main drops PCON, holds the SUB in
    reset and idles; a short press leaves it off, a long one brings it back and the
    head (reset, as its 8 V returns) links and reads the setting back; a supply failure
    (PDV low) drops PCON without POWER_OFF and the radio comes back on with the supply;
  - on an EEPROM left by a power-off with the key, the main stays off at DC connect
    until the key is held.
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
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                                "platform", "drivers", "id5100_link"))
import id5100_link as link  # noqa: E402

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
# Main menu rows (MenuView.cpp MAIN_MENU, head with CONFIG_GPS) and ViewIds.
MENU_ROW_CHANNELS, MENU_ROW_GPS = 1, 3
VIEW_TUNER, VIEW_MAIN_MENU, VIEW_CHANNELS = 0, 1, 13
EE_SIZE, CAL_ADDR, CAL_LEN, NVM_ADDR = 0x40000, 0x3FB80, 588, 0x200
TEST_CODEPLUG = [{"name": "Simplex 2m", "rx": 146520000, "mode": "FM", "bw": 25, "power": 5000,
                  "sql": 6, "m17_dest": "K0RET", "meta": "Per-channel meta"},
                 {"name": "Simplex 70cm", "rx": 446000000, "mode": "FM", "bw": 25, "power": 5000, "sql": 1},
                 {"name": "W4BS rpt", "rx": 146820000, "tx": 146220000, "mode": "FM", "bw": 25,
                  "power": 5000, "tx_tone": 107.2, "sql": 9}]

report = []
checks = []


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

LINK_NAMES = {0x01: "HELLO", 0x02: "RTX_CONFIG", 0x03: "PLATFORM", 0x04: "SET_TIME",
              0x05: "SHUTDOWN", 0x06: "PING", 0x0A: "CPS_READ", 0x0B: "CPS_WRITE",
              0x0C: "NVM_READ", 0x0D: "NVM_WRITE", 0x81: "HELLO_ACK", 0x82: "RTX_STATUS",
              0x83: "M17_INFO", 0x84: "TIME", 0x85: "POWER_OFF", 0x86: "PONG",
              0x88: "ENTER_LOADER", 0x8A: "CPS_RECORD", 0x8B: "STORE_RESULT",
              0x8C: "STORE_STATE", 0x8D: "NVM_DATA"}


def uncobs(d):
    out, i = bytearray(), 0
    while i < len(d):
        n = d[i]
        if n == 0:
            return b""
        out += d[i + 1:i + n]
        i += n
        if n < 255 and i < len(d):
            out.append(0)
    return bytes(out)


def cobs(d):
    out, blk = bytearray(), bytearray()
    for b in d:
        if b == 0:
            out += bytes([len(blk) + 1]) + blk
            blk = bytearray()
        else:
            blk.append(b)
            if len(blk) == 254:
                out += bytes([255]) + blk
                blk = bytearray()
    return bytes(out + bytes([len(blk) + 1]) + blk)


def crc16(d):
    c = 0xFFFF
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def describe(p):
    t, body = p[0], p[2:-2]
    name = LINK_NAMES.get(t, f"{t:#04x}")
    if t == 0x02 and len(body) >= 11:
        seq, mode, flags, rx, tx = struct.unpack("<BBBII", body[:11])
        return f"{name} seq {seq} mode {mode} rx {rx} tx {tx}"
    if t == 0x82 and len(body) >= 7:
        seq, op, fl, rssi = struct.unpack("<BBBi", body[:7])
        return f"{name} applied {seq} op {op} sql {'open' if fl & 1 else 'closed'} rssi {rssi}"
    if t in (0x84, 0x04):
        return f"{name} {list(body)}"
    if t == 0x86 and len(body) >= 8:
        up, crc, ovr = struct.unpack("<IHH", body[:8])
        return f"{name} uptime {up} ms, main crc errors {crc}, overruns {ovr}"
    if t in (0x0A, 0x0B) and len(body) >= 3:
        kind, idx = struct.unpack("<BH", body[:3])
        return f"{name} kind {kind} index {idx} ({len(body) - 3} bytes)"
    if t in (0x8A, 0x8B) and len(body) >= 4:
        st, kind, idx = struct.unpack("<BBH", body[:4])
        return f"{name} {link.STATUS.get(st, st)} kind {kind} index {idx} ({len(body) - 4} bytes)"
    if t in (0x0C, 0x0D) and len(body) >= 4:
        off, n = struct.unpack("<HH", body[:4])
        return f"{name} offset {off:#05x} len {n}"
    if t == 0x8D and len(body) >= 4:
        st, state, off = struct.unpack("<BBH", body[:4])
        return f"{name} {link.STATUS.get(st, st)} state {state} offset {off:#05x} ({len(body) - 4} bytes)"
    if t == 0x8C and len(body) == 3:
        st, gen = struct.unpack("<BH", body)
        return f"{name} {link.STORE_STATES[st] if st < 4 else st} gen {gen}"
    return f"{name} {body.hex()}"


class Tap:
    """Frames the test sends the main through the tap, and the main's storage replies."""

    def __init__(self):
        self.out = queue.Queue()
        self.to_head = queue.Queue()
        self.replies = queue.Queue()
        self.seq = 0x40

    def request(self, mtype, body, want, kind, index, timeout=10.0):
        """Send a request to the main, return the reply body (the head sees it too)."""
        while not self.replies.empty():
            self.replies.get()
        self.seq = (self.seq + 1) & 0xFF
        self.out.put(link.frame(mtype, self.seq, body))
        end = time.time() + timeout
        while time.time() < end:
            try:
                t, b = self.replies.get(timeout=0.5)
            except queue.Empty:
                continue
            if t == want and (struct.unpack("<BH", b[1:4]) == (kind, index) if t != link.NVM_DATA
                              else struct.unpack("<H", b[2:4])[0] == index):
                return b
        raise RuntimeError(f"no reply to {LINK_NAMES[mtype]} {kind}/{index}")

    def nvm(self):
        """The head's NVM area as the main holds it (NVM_READ)."""
        b = self.request(link.NVM_READ, struct.pack("<HH", 0, link.NVM_SIZE), link.NVM_DATA, 0, 0)
        return b[4:] if b[0] in (link.OK, link.NOT_FOUND) and len(b) == 4 + link.NVM_SIZE else None

    def send_head(self, mtype, body=b""):
        """Send a frame to the head, as the main would."""
        self.seq = (self.seq + 1) & 0xFF
        self.to_head.put(link.frame(mtype, self.seq, body))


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
    peers = {head: (main, "head>main", b""), main: (head, "main>head", b"")}
    bufs = {head: b"", main: b""}
    t0 = time.time()
    last = {}
    ping_at = t0 + 3.0
    import select
    while not stop.is_set():
        # Frames of the test go in between whole forwarded frames only
        while not tap.out.empty() and not bufs[head]:
            f = tap.out.get()
            main.sendall(f)
            p = uncobs(f[:-1])
            log.write(f"{time.time() - t0:8.2f} tap>main {describe(p)}\n")
        while not tap.to_head.empty() and not bufs[main]:
            f = tap.to_head.get()
            head.sendall(f)
            p = uncobs(f[:-1])
            log.write(f"{time.time() - t0:8.2f} tap>head {describe(p)}\n")
        if time.time() >= ping_at and not bufs[head]:   # main's receive counters
            ping_at += 5.0
            c = crc16(bytes([0x06, 0xEE]))
            raw = bytes([0x06, 0xEE, c & 0xFF, c >> 8])
            main.sendall(cobs(raw) + b"\0")
            log.write(f"{time.time() - t0:8.2f} tap>main PING\n")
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
            bufs[s] += d
            while b"\0" in bufs[s]:
                f, bufs[s] = bufs[s].split(b"\0", 1)
                p = uncobs(f)
                if len(p) < 4:
                    continue
                ok = crc16(p[:-2]) == (p[-2] | p[-1] << 8)
                text = describe(p) if ok else f"BAD CRC {p.hex()}"
                if ok and s is main and p[0] in (0x8A, 0x8B, 0x8D):
                    tap.replies.put((p[0], p[2:-2]))
                key = (peers[s][1], p[0])
                if p[0] in (0x82, 0x84, 0x8C) and ok and last.get(key) == text[:40]:
                    continue                       # repeated status/time
                last[key] = text[:40]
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

    def dump(self):
        """eedump: the whole EEPROM, CRC-32 checked (framing: main README)."""
        self.log.write("\n>>> eedump\n")
        self.s.sendall(b"eedump\r")
        buf, end = b"", time.time() + 240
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
    """The settings in the NVM area of an EEPROM image (newer valid copy), unpacked."""
    return link.nvm_settings(img[NVM_ADDR:NVM_ADDR + link.NVM_SIZE])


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

    def tune(self, hz):
        """Set the VFO one step below hz, then step up with KEY_UP."""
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
    try:
        return [l.strip() for l in open(os.path.join(OUT, "main_sub.log")) if "A=" in l]
    except FileNotFoundError:
        return []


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


def channel_names(gdb):
    """Channel names in the head's record cache."""
    out = gdb.run("print cache")
    return [c["name"] for c in TEST_CODEPLUG if c["name"] in out]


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


def radio_checks(sys_, console, gdb):
    """Tuning, squelch, time and GPS (the checks from before storage)."""
    for hz, name in [(146520000, "02_tune_146520"), (446000000, "03_tune_446000")]:
        gdb.tune(hz)
        gdb.wait_polls(80)
        note(f"head VFO {gdb.value('state.channel.rx_frequency')} Hz, "
             f"proxy cfg seq {gdb.value('cfgSeq')} pending {gdb.value('cfgPending')}")
        st = console.cmd("st").replace("\r\n", " | ")
        note("main st: " + st)
        note("main " + main_sci1_state())
        check(f"main receiver A on {hz} Hz", f"A {hz} " in st)
        check(f"main applied the head config for {hz} Hz", gdb.value("cfgPending") == "false")
        gdb.screenshot(name)

    frames = tune_frames()
    note(f"main sub.log tune frames: {len(frames)}")
    for f in frames:
        note("  " + f)
    for mhz in ("146520000", "446000000"):
        check(f"SUB tuned to {mhz} Hz", any(f"A={mhz} Hz" in f for f in frames))

    # The HM-207's decoded keys drive the UI end to end: micforce on the
    # main -> MIC_KEY frames -> the head's keyboard -> the VFO and the menu.
    # A tap, like the real key: held briefly, then released (a wake press
    # would be consumed by the backlight, exactly as the harness's key()
    # works around).
    if gdb.value("standby") == "true":
        gdb.key(KEY_ESC)  # wake the display without side effects
    gdb.wait_polls(2)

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
    note(f"head squelch open (A carrier): {gdb.value('sqlOpen')}, "
         f"rssi {gdb.value('rssi')}, opStatus {gdb.value('rtxStatus.opStatus')}")
    check("RTX_STATUS on the head: receiving", gdb.value("rtxStatus.opStatus").startswith("1"))
    note("main st: " + console.cmd("st").replace("\r\n", " | "))
    gdb.screenshot("04_squelch_open")
    monitor("qom-set /machine pin-p3 0x83")
    gdb.wait_polls(40)
    note(f"head squelch open (noise): {gdb.value('sqlOpen')}, rssi {gdb.value('rssi')}")
    note("main st: " + console.cmd("st").replace("\r\n", " | "))
    gdb.screenshot("05_squelch_closed")

    # Time: main TIME on the head, GPS sync to the main
    note(f"head time from main TIME: valid {gdb.value('timeValid')}, "
         f"{gdb.value('mainTime')}")
    note(f"head GPS: fix {gdb.value('state.gps_data.fix_quality')}, "
         f"sats {gdb.value('state.gps_data.satellites_in_view')}, "
         f"time {gdb.value('state.gps_data.timestamp')}")
    main_time = console.cmd("time").replace("\r\n", " | ")
    note("main time: " + main_time)
    check("head shows the main's TIME", gdb.value("timeValid") == "true")
    gps_t = time.gmtime()
    check("GPS time sync reached the main RTC (SET_TIME)",
          time.strftime("time %Y-%m-%d", gps_t) in main_time)

    open_menu_row(gdb, MENU_ROW_GPS)
    gdb.screenshot("06_gps_view")
    check("GPS view open", "Gps" in gdb.value("nav.stack"))


def storage_checks(sys_, console, gdb, stock):
    """Stock EEPROM, backup, eeinit, codeplug and settings over the link."""
    note("main eest: " + console.cmd("eest"))
    check("main: stock EEPROM not initialised, head told",
          "not-initialised" in console.cmd("eest") and gdb.num("storeState") == 1)
    check("eeinit refused before a backup", "EEINIT ERR" in console.cmd("eeinit"))

    t = time.time()
    dump = console.dump()
    note(f"eedump: {len(dump)} bytes in {time.time() - t:.0f} s")
    open(os.path.join(OUT, "eeprom_backup.bin"), "wb").write(dump)
    check("eedump returns the stock EEPROM unchanged (nothing written before eeinit)", dump == stock)

    check("eeinit after the backup", "EEINIT OK" in console.cmd("eeinit"))
    gdb.wait_polls(80)
    note("main eest: " + console.cmd("eest"))
    check("head told the storage is initialised", gdb.num("storeState") == 0)

    # A codeplug, written to the main over the link as a PC would
    for i, ch in enumerate(TEST_CODEPLUG):
        r = sys_.tap.request(link.CPS_WRITE, struct.pack("<BH", link.K_CHANNEL, i) + link.pack_channel(ch),
                             link.STORE_RESULT, link.K_CHANNEL, i)
        check(f"CPS_WRITE channel {i} ({ch['name']})", r[0] == link.OK)
    r = sys_.tap.request(link.CPS_WRITE, struct.pack("<BH", link.K_BANK, 0)
                         + link.pack_bank({"name": "Simplex", "channels": [0, 1]}),
                         link.STORE_RESULT, link.K_BANK, 0)
    check("CPS_WRITE bank 0", r[0] == link.OK)
    note("main eest: " + console.cmd("eest"))

    # A setting changed on the head settles and is written back
    gdb.run("set var state.settings.brightness = 37")
    gdb.run("set var state.settings.utc_timezone = -10")
    gdb.run("set var state.settings.crispText = 1")
    gdb.wait_polls(240)
    s = link.nvm_settings(sys_.tap.nvm() or b"")
    note(f"head settings at the main: {s}")
    check("head setting written back to the main's NVM area once settled",
          s is not None and s["brightness"] == 37 and s["utc_timezone"] == -10 and s["crisp_text"])

    open_channels(gdb)
    gdb.screenshot("07_channels")
    check("Channels view open", "Channels" in gdb.value("nav.stack"))
    names = channel_names(gdb)
    note(f"head channel list from the main: {names}")
    check("head channel list populated from the main", names == [c["name"] for c in TEST_CODEPLUG])
    channel_fields(gdb, "head")

    # A setting changed just before the main powers the radio down: the head's
    # shutdown saves it (state_terminate) and writes it back before SHUTDOWN
    gdb.run("set var state.settings.brightness = 55")
    gdb.wait_polls(8)
    gdb.run("disable 1")                        # no more key polls: the UI stops
    gdb.run("break rtxProxy_shutdown")
    sys_.tap.send_head(link.POWER_OFF)
    gdb.run("continue")
    note(f"head stopped in rtxProxy_shutdown: devStatus {gdb.value('state.devStatus')}, "
         f"dirty {gdb.value('dirty')}, inFlight {gdb.value('inFlight')}")
    s = link.nvm_settings(sys_.tap.nvm() or b"")
    check("setting changed just before POWER_OFF reached the main's NVM area",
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


def power_checks(console, gdb, phase):
    """Power key off and on, and a supply failure, on a running radio."""
    # A setting changed just before the long press: the head's shutdown saves it
    gdb.run("set var state.settings.brightness = 66")
    gdb.wait_polls(8)
    gdb.run("disable 1")
    gdb.run("break gpsId5100_terminate")          # just after SHUTDOWN is sent
    mark = len(link_log(phase))
    gdb.start("continue")
    press_key(800)
    gdb.wait("continue", 30)
    time.sleep(1.0)
    log = link_log(phase)[mark:]
    i_off = next((i for i, l in enumerate(log) if "main>head POWER_OFF" in l), None)
    i_sd = next((i for i, l in enumerate(log) if "head>main SHUTDOWN" in l), None)
    note("link at the long press: " + " | ".join(l.strip() for l in log
                                                  if "STATUS" not in l and "TIME" not in l))
    check("long press: the main sends POWER_OFF, the head answers SHUTDOWN",
          i_off is not None and i_sd is not None and i_off < i_sd)
    check("the head's settings flush reaches the main before SHUTDOWN",
          i_off is not None and i_sd is not None
          and any("head>main NVM_WRITE" in l for l in log[i_off:i_sd])
          and any("main>head STORE_RESULT OK" in l for l in log[i_off:i_sd]))
    check("after SHUTDOWN the main drops PCON, holds the SUB in reset and idles",
          main_off_state("main after SHUTDOWN"))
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
    note(f"head after power-on: linkUp {gdb.value('linkUp')}, "
         f"brightness {gdb.value('state.settings.brightness')}")
    check("the head links again after power-on", gdb.value("linkUp") == "true")
    check("the setting saved by the head's shutdown came back from the main's EEPROM",
          gdb.num("state.settings.brightness") == 66)
    gdb.screenshot("09_after_power_key")

    # Supply failure: no handshake, PCON low at once; on again with the supply
    mark = len(link_log(phase))
    monitor("qom-set /machine pin-p1 0x00")
    time.sleep(0.5)
    check("PDV low: the main drops PCON and idles", main_off_state("main with PDV low"))
    check("PDV low: no POWER_OFF to the head",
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
        note(f"head: linkUp {gdb.value('linkUp')}")
        check("the key brings it on and the head links",
              main_on() and "store ok" in console.cmd("eest") and gdb.value("linkUp") == "true")
    except Exception as e:
        check(f"DC connect phase ran to the end ({e})", False)
    finally:
        run.close()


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
        note(f"head link up: {gdb.value('linkUp')}")
        gdb.screenshot("01_boot")
        radio_checks(run, console, gdb)
        eeprom = storage_checks(run, console, gdb, stock)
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
            note("main eest after restart: " + console.cmd("eest"))
            note(f"head after restart: brightness {gdb.value('state.settings.brightness')}, "
                 f"timezone {gdb.value('state.settings.utc_timezone')}, "
                 f"crisp {gdb.value('state.settings.crispText')}, storeState {gdb.value('storeState')}")
            check("settings persisted on the main across a restart",
                  gdb.num("state.settings.brightness") == 55
                  and gdb.num("state.settings.utc_timezone") == -10
                  and gdb.num("state.settings.crispText") == 1)
            open_channels(gdb)
            gdb.screenshot("08_channels_after_restart")
            check("head channel list from the main after a restart",
                  channel_names(gdb) == [c["name"] for c in TEST_CODEPLUG])
            channel_fields(gdb, "after restart")
            power_checks(console, gdb, "_restart")
        except Exception as e:
            check(f"restart phase ran to the end ({e})", False)
        finally:
            run.close()
        dc_connect_off(eeprom)

    failed = [n for n, ok in checks if not ok]
    note(f"RESULT: {len(checks) - len(failed)}/{len(checks)} checks passed")
    open(os.path.join(OUT, "report.txt"), "w").write("\n".join(report) + "\n")


if __name__ == "__main__":
    main()
    sys.exit(0 if checks and all(ok for _, ok in checks) else 1)
