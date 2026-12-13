#!/usr/bin/env python3
"""Head-only QEMU smoke test: HELLO handshake, DEBUG_STATS, DEBUG_TAP, ENTER_LOADER.

usage: head_smoke.py HEAD_ELF PORT_BASE [--no-tap]
"""
import os, queue, socket, struct, subprocess, sys, threading, time

SWEEP = "/Users/turnrye/.claude/jobs/271dddd2/tmp/sweep"
sys.path.insert(0, os.path.join(SWEEP, "platform/drivers/id5100_link"))
import id5100_link as link  # noqa: E402

elf, base = sys.argv[1], int(sys.argv[2])
want_tap = "--no-tap" not in sys.argv
LINK, NMEA, GDBP = base, base + 1, base + 2
out = os.path.dirname(os.path.abspath(__file__))
loader = os.path.join(out, f"stub_{base}.bin")
code = struct.pack("<HHHH", 0x4801, 0x6800, 0x4780, 0xE7FE) + struct.pack("<I", 0x080BF7FC)
open(loader, "wb").write(struct.pack("<II", 0x20014000, 0x08000009) + code)

q = subprocess.Popen(["qemu-system-arm", "-M", "netduino2", "-nographic", "-monitor", "none",
                      "-kernel", elf, "-device", f"loader,file={loader},addr=0x08000000",
                      "-serial", "null", "-serial", f"tcp:127.0.0.1:{NMEA},server=on,wait=off",
                      "-serial", f"tcp:127.0.0.1:{LINK},server=on,wait=off",
                      "-S", "-gdb", f"tcp::{GDBP}"],
                     stdout=open(os.path.join(out, f"smoke_qemu_{base}.txt"), "w"), stderr=subprocess.STDOUT)
print("qemu pid", q.pid, flush=True)
results = []


def check(name, ok):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name, flush=True)


class Gdb:
    def __init__(self):
        self.p = subprocess.Popen(["arm-miosix-eabi-gdb", "-q", "-nx", elf], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
        self.lines = queue.Queue()
        threading.Thread(target=lambda: [self.lines.put(l) for l in self.p.stdout], daemon=True).start()
        for c in ["set pagination off", "set confirm off", f"target remote :{GDBP}"]:
            self.run(c)

    def run(self, c, timeout=60):
        self.p.stdin.write(c + "\necho @@done@@\\n\n")
        self.p.stdin.flush()
        o, end = [], time.time() + timeout
        while time.time() < end:
            try:
                l = self.lines.get(timeout=1)
            except queue.Empty:
                continue
            if "@@done@@" in l:
                return "".join(o)
            o.append(l)
        raise RuntimeError("gdb timeout " + c)

    def interrupt(self):
        self.p.send_signal(2)
        time.sleep(0.5)


try:
    time.sleep(1.0)
    gdb = Gdb()
    gdb.run("break icomLoader_enter")
    for b in os.environ.get("BREAKS", "").split():
        gdb.run("break " + b)
    gdb.p.stdin.write("continue\n")
    gdb.p.stdin.flush()
    # NMEA socket must be connected or qemu may block on it
    nm = socket.create_connection(("127.0.0.1", NMEA))
    s = socket.create_connection(("127.0.0.1", LINK))
    s.settimeout(0.05)
    rx, seq = link.Rx(), 0
    got = {}
    stats = []
    t0 = time.time()
    hello_at = None
    acked = False
    tapped = False
    t_tap = None
    t_status = 0
    while time.time() - t0 < 60:
        try:
            data = s.recv(4096)
        except socket.timeout:
            data = b""
        for mtype, _, body in rx.feed(data):
            got[mtype] = got.get(mtype, 0) + 1
            if mtype == link.HELLO and not acked:
                hello_at = time.time() - t0
                s.sendall(link.frame(link.HELLO_ACK, seq, struct.pack("<BHB", link.PROTO_VERSION, 1, 1))); seq += 1
                acked = True
            elif mtype == link.NVM_READ:
                off, n = struct.unpack("<HH", body[:4])
                s.sendall(link.frame(link.NVM_DATA, seq, struct.pack("<BBH", link.NOT_FOUND, 0, off) + b"\xff" * n)); seq += 1
            elif mtype == link.CPS_READ:
                kind, idx = struct.unpack("<BH", body[:3])
                s.sendall(link.frame(link.CPS_RECORD, seq, struct.pack("<BBH", link.NOT_FOUND, kind, idx))); seq += 1
            elif mtype == link.DEBUG_STATS:
                d = link.unpack_debug_stats(body)
                stats.append((len(body), d))
                print(link.describe_debug_stats(d), flush=True)
        if acked and time.time() - t_status > 0.1:
            t_status = time.time()
            s.sendall(link.frame(link.RTX_STATUS, seq, link.pack_rtx_status(
                {"cfg_seq_applied": 0, "op_status": 1, "flags": 0, "rssi": -100, "vbat_mv": 13800, "mic_level": 0}))); seq += 1
        while not gdb.lines.empty():
            l = gdb.lines.get()
            if "Breakpoint" in l or "at " in l:
                print("GDB", l.strip(), flush=True)
            if l.startswith("Breakpoint") or "Breakpoint " in l and "," in l:
                if "icomLoader_enter" not in l:
                    gdb.p.stdin.write("continue\n"); gdb.p.stdin.flush()
        if len(stats) >= 4 and want_tap and not tapped:
            s.sendall(link.frame(link.DEBUG_TAP, seq, struct.pack("<HHH", 5, 5, 80))); seq += 1
            tapped, t_tap = True, time.time()
        if tapped and time.time() - t_tap > 6:
            break
        if not want_tap and len(stats) >= 4:
            break
    check(f"HELLO seen ({hello_at} s)", hello_at is not None)
    check(f"DEBUG_STATS frames 77 bytes ({len(stats)})", len(stats) >= 3 and all(n == 77 for n, _ in stats))
    if want_tap:
        check("DEBUG_TAP gave a tap latency", any(d["tap"] > 0 for _, d in stats))
    print("frames seen:", {link.NAMES.get(k, hex(k)): v for k, v in got.items()}, flush=True)
    # ENTER_LOADER: the breakpoint on icomLoader_enter must hit
    s.sendall(link.frame(link.ENTER_LOADER, seq)); seq += 1
    hit = False
    end = time.time() + 20
    buf = ""
    while time.time() < end:
        try:
            l = gdb.lines.get(timeout=1)
        except queue.Empty:
            continue
        buf += l
        if "icomLoader_enter" in l and "Breakpoint" in buf:
            hit = True
            break
    check("ENTER_LOADER reaches icomLoader_enter", hit)
finally:
    try:
        gdb.p.kill()
    except Exception:
        pass
    q.terminate()
    q.wait()
print("RESULT", "PASS" if results and all(results) else "FAIL")
