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
  - a GPS time sync on the head sends SET_TIME to the main (debug console).
Screenshots (PNG) and logs go to OUT.

Environment:
  HEAD_ELF    head ELF (meson target openrtx_id5100_head, cross_cm3.txt)
  MAIN_IMAGE  main full image (openrtx_id5100_main_full.bin)
  QEMU_RX     qemu-system-rx with the id5100-rx610 machine
  QEMU_ARM    qemu-system-arm (default: from PATH)
  GDB_ARM     ARM gdb (default: arm-miosix-eabi-gdb from PATH)
  OUT         output directory (default: ./id5100_integration)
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

HEAD_ELF = os.environ["HEAD_ELF"]
MAIN_IMAGE = os.environ["MAIN_IMAGE"]
QEMU_RX = os.environ["QEMU_RX"]
QEMU_ARM = os.environ.get("QEMU_ARM", shutil.which("qemu-system-arm") or "qemu-system-arm")
GDB_ARM = os.environ.get("GDB_ARM", shutil.which("arm-miosix-eabi-gdb") or "arm-miosix-eabi-gdb")
OUT = os.path.abspath(os.environ.get("OUT", "id5100_integration"))
MAIN_ICOUNT = os.environ.get("MAIN_ICOUNT", "shift=4")

LINK_PORT, CONSOLE_PORT, NMEA_PORT, GDB_PORT, TAP_PORT = 5755, 5756, 5757, 3758, 5758
MON = os.path.join(OUT, "main_monitor.sock")

KEY_ENTER, KEY_UP, KEY_DOWN = 0x1000, 0x4000, 0x8000
VIEW_GPS_PATH = [KEY_ENTER, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_ENTER]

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
              0x05: "SHUTDOWN", 0x06: "PING", 0x81: "HELLO_ACK", 0x82: "RTX_STATUS",
              0x83: "M17_INFO", 0x84: "TIME", 0x86: "PONG", 0x88: "ENTER_LOADER"}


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
    return f"{name} {body.hex()}"


def link_tap(stop, log):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", TAP_PORT))
    srv.listen(1)
    head, _ = srv.accept()
    main = connect(LINK_PORT)
    peers = {head: (main, "head>main", b""), main: (head, "main>head", b"")}
    bufs = {head: b"", main: b""}
    t0 = time.time()
    last = {}
    ping_at = t0 + 3.0
    import select
    while not stop.is_set():
        if time.time() >= ping_at:                 # main's receive counters
            ping_at += 5.0
            c = crc16(bytes([0x06, 0xEE]))
            raw = bytes([0x06, 0xEE, c & 0xFF, c >> 8])
            main.sendall(cobs(raw) + b"\0")
            log.write(f"{time.time() - t0:8.2f} tap>main PING\n")
        ready, _, _ = select.select([head, main], [], [], 0.2)
        for s in ready:
            d = s.recv(4096)
            if not d:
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
                key = (peers[s][1], p[0])
                if p[0] in (0x82, 0x84) and ok and last.get(key) == text[:40]:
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

    def _read(self):
        for line in self.p.stdout:
            self.lines.put(line)

    def run(self, c, timeout=120):
        self.log.write(f"(gdb) {c}\n")
        self.p.stdin.write(c + "\necho " + self.MARK + "\\n\n")
        self.p.stdin.flush()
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

    def wait_polls(self, n):
        """Let the head run for n keyboard polls (25ms each)."""
        self.run(f"ignore 1 {n}")
        self.run("continue")

    def key(self, mask):
        """Inject one key press: the next poll returns it, the following 0."""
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

def main():
    os.makedirs(OUT, exist_ok=True)
    if os.path.exists(MON):
        os.unlink(MON)
    loader = os.path.join(OUT, "head_loader_stub.bin")
    fake_loader(loader)
    procs = []

    # The link tap logs the link; sci-log would only add every TDR byte.
    machine = f"id5100-rx610,sub-log={OUT}/main_sub.log,pin-p3=0x83,pin-p8=0x4C"
    serial = ["-serial", "null", "-serial", f"tcp::{LINK_PORT},server=on,wait=off"]
    serial += ["-serial", "null"] * 3
    serial += ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"]
    procs.append(subprocess.Popen(
        [QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none",
         "-icount", MAIN_ICOUNT, "-monitor", f"unix:{MON},server,nowait"] + serial,
        stdout=open(os.path.join(OUT, "main_qemu.txt"), "w"), stderr=subprocess.STDOUT))
    time.sleep(1.0)

    stop = threading.Event()
    linklog = open(os.path.join(OUT, "link.txt"), "w")
    threading.Thread(target=link_tap, args=(stop, linklog), daemon=True).start()

    procs.append(subprocess.Popen(
        [QEMU_ARM, "-M", "netduino2", "-nographic", "-monitor", "none",
         "-kernel", HEAD_ELF, "-device", f"loader,file={loader},addr=0x08000000",
         "-serial", "null",
         "-serial", f"tcp:127.0.0.1:{NMEA_PORT},server=on,wait=off",
         "-serial", f"tcp:127.0.0.1:{TAP_PORT}",
         "-S", "-gdb", f"tcp::{GDB_PORT}"],
        stdout=open(os.path.join(OUT, "head_qemu.txt"), "w"), stderr=subprocess.STDOUT))
    time.sleep(1.0)

    gpslog = open(os.path.join(OUT, "head_gps_uart.txt"), "w")
    threading.Thread(target=gps_feeder, args=(stop, gpslog), daemon=True).start()
    console = Console()
    gdb = Gdb()

    try:
        # Boot, link handshake, GPS on with time sync
        gdb.wait_polls(80)
        gdb.run("set var state.settings.gps_enabled = 1")
        gdb.run("set var state.settings.gpsSetTime = 1")
        note(f"head link up: {gdb.value('linkUp')}")
        gdb.screenshot("01_boot")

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

        for k in VIEW_GPS_PATH:
            gdb.key(k)
        gdb.wait_polls(40)
        gdb.screenshot("06_gps_view")
        check("GPS view open", "Gps" in gdb.value("nav.stack"))
    finally:
        failed = [n for n, ok in checks if not ok]
        note(f"RESULT: {len(checks) - len(failed)}/{len(checks)} checks passed")
        stop.set()
        open(os.path.join(OUT, "report.txt"), "w").write("\n".join(report) + "\n")
        gdb.p.kill()
        for p in procs:
            p.terminate()
        for p in procs:
            p.wait()


if __name__ == "__main__":
    main()
    sys.exit(0 if checks and all(ok for _, ok in checks) else 1)
