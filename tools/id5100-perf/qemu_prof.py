#!/usr/bin/env python3
"""Sample the head's PC under QEMU with gdb while play-main style RSSI changes force repaints.

usage: qemu_prof.py HEAD_ELF PORT_BASE SAMPLES [TAP]
"""
import collections, os, queue, random, socket, struct, subprocess, sys, threading, time

SWEEP = "/Users/turnrye/.claude/jobs/271dddd2/tmp/sweep"
sys.path.insert(0, os.path.join(SWEEP, "platform/drivers/id5100_link"))
import id5100_link as link  # noqa: E402

elf, base, nsamp = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
LINK, NMEA, GDBP = base, base + 1, base + 2
out = os.path.dirname(os.path.abspath(__file__))
loader = os.path.join(out, f"stub_{base}.bin")
code = struct.pack("<HHHH", 0x4801, 0x6800, 0x4780, 0xE7FE) + struct.pack("<I", 0x080BF7FC)
open(loader, "wb").write(struct.pack("<II", 0x20014000, 0x08000009) + code)
q = subprocess.Popen(["qemu-system-arm", "-M", "netduino2", "-nographic", "-monitor", "none",
                      "-kernel", elf, "-device", f"loader,file={loader},addr=0x08000000",
                      "-serial", "null", "-serial", f"tcp:127.0.0.1:{NMEA},server=on,wait=off",
                      "-serial", f"tcp:127.0.0.1:{LINK},server=on,wait=off", "-gdb", f"tcp::{GDBP}"] + os.environ.get("QARGS", "").split(),
                     stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
stop = threading.Event()


def main_sim():
    nm = socket.create_connection(("127.0.0.1", NMEA))
    s = socket.create_connection(("127.0.0.1", LINK))
    s.settimeout(0.02)
    rx, seq, rssi, t = link.Rx(), 0, -130, 0
    while not stop.is_set():
        try:
            data = s.recv(4096)
        except socket.timeout:
            data = b""
        except OSError:
            return
        for mtype, _, body in rx.feed(data):
            if mtype == link.HELLO:
                s.sendall(link.frame(link.HELLO_ACK, seq, struct.pack("<BHB", 3, 1, 1))); seq += 1
            elif mtype == link.NVM_READ:
                off, n = struct.unpack("<HH", body[:4])
                s.sendall(link.frame(link.NVM_DATA, seq, struct.pack("<BBH", link.NOT_FOUND, 0, off) + b"\xff" * n)); seq += 1
        if time.time() - t > 0.1:
            t = time.time()
            rssi = rssi + 2 if rssi < -50 else -130
            s.sendall(link.frame(link.RTX_STATUS, seq, link.pack_rtx_status(
                {"cfg_seq_applied": 0, "op_status": 1, "flags": 1 if rssi > -110 else 0, "rssi": rssi,
                 "vbat_mv": 13800, "mic_level": 0}))); seq += 1


try:
    time.sleep(1)
    threading.Thread(target=main_sim, daemon=True).start()
    time.sleep(6)
    g = subprocess.Popen(["arm-miosix-eabi-gdb", "-q", "-nx", elf], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()
    threading.Thread(target=lambda: [lines.put(l) for l in g.stdout], daemon=True).start()

    def run(c):
        g.stdin.write(c + "\necho @@done@@\\n\n"); g.stdin.flush()
        o = []
        while True:
            l = lines.get(timeout=60)
            if "@@done@@" in l:
                return "".join(o)
            o.append(l)

    run("set pagination off"); run("set confirm off"); run(f"target remote :{GDBP}")
    leaf = collections.Counter(); incl = collections.Counter()
    for i in range(nsamp):
        run("continue &")
        time.sleep(random.uniform(0.01, 0.05))
        run("interrupt")
        time.sleep(0.05)
        bt = run("bt 12")
        fns = []
        for l in bt.splitlines():
            l = l.strip()
            if not l.startswith("#"):
                continue
            parts = l.split()
            name = parts[3] if parts[2] == "in" else parts[1]
            fns.append(name)
        if fns:
            leaf[fns[0]] += 1
            for f in set(fns):
                incl[f] += 1
    print("LEAF"); [print(f"{c:5d} {f}") for f, c in leaf.most_common(25)]
    print("INCLUSIVE"); [print(f"{c:5d} {f}") for f, c in incl.most_common(40)]
finally:
    stop.set()
    try:
        g.kill()
    except Exception:
        pass
    q.terminate(); q.wait()
