#!/usr/bin/env python3
"""Play the main (RSSI ramp) and collect the head's paint PC samples (0x0F PC, 0x10 LR).

usage: prof_collect.py ELF SECONDS [--tap X,Y --tap-every S]
"""
import bisect, collections, os, struct, subprocess, sys, time

SWEEP = "/Users/turnrye/.claude/jobs/271dddd2/tmp/sweep"
sys.path.insert(0, os.path.join(SWEEP, "platform/drivers/id5100_link"))
import id5100_link as link  # noqa: E402

elf, secs = sys.argv[1], float(sys.argv[2])
tap = None
if "--tap" in sys.argv:
    tap = tuple(int(v) for v in sys.argv[sys.argv.index("--tap") + 1].split(","))
every = float(sys.argv[sys.argv.index("--tap-every") + 1]) if "--tap-every" in sys.argv else 3.0

syms = []
for l in subprocess.run(["arm-miosix-eabi-nm", "-C", "--defined-only", "-n", elf], capture_output=True,
                        text=True).stdout.splitlines():
    p = l.split(" ", 2)
    if len(p) == 3 and p[1] in "tTwW":
        syms.append((int(p[0], 16), p[2]))
addrs = [a for a, _ in syms]


def sym(pc):
    i = bisect.bisect_right(addrs, pc & ~1) - 1
    return syms[i][1] if i >= 0 else hex(pc)


port, rx, seq = link.open_port("/dev/cu.usbserial-A603NJ5K"), link.Rx(), 0
store = link.Store(None)
pcs, lrs = [], []
t0 = time.monotonic(); ts = tt = 0.0; rssi = -130; ttap = t0 + every
while time.monotonic() - t0 < secs:
    for mtype, _, body in rx.feed(port.read(512)):
        reply = store.handle(mtype, body)
        if reply:
            port.write(link.frame(reply[0], seq, reply[1])); seq += 1
        elif mtype == link.HELLO:
            port.write(link.frame(link.HELLO_ACK, seq, struct.pack("<BHB", 3, 1, 1))); seq += 1
        elif mtype == 0x0F:
            pcs += struct.unpack(f"<{len(body) // 4}I", body)
        elif mtype == 0x10:
            lrs += struct.unpack(f"<{len(body) // 4}I", body)
        elif mtype == link.DEBUG_STATS:
            print(link.describe_debug_stats(link.unpack_debug_stats(body)), flush=True)
    now = time.monotonic()
    if now - ts >= 0.1:
        ts, rssi = now, (rssi + 2 if rssi < -50 else -130)
        st = {"cfg_seq_applied": 0, "op_status": 1, "flags": 1 if rssi > -110 else 0, "rssi": rssi,
              "vbat_mv": 13800, "mic_level": 0}
        port.write(link.frame(link.RTX_STATUS, seq, link.pack_rtx_status(st))); seq += 1
    if now - tt >= 1.0:
        tt = now; port.write(link.frame(link.TIME, seq, link.pack_datetime(time.localtime()))); seq += 1
    if tap and now >= ttap:
        ttap = now + every
        port.write(link.frame(link.DEBUG_TAP, seq, struct.pack("<HHH", tap[0], tap[1], 80))); seq += 1

print(f"{len(pcs)} PC samples, {len(lrs)} LR samples")
leaf = collections.Counter(sym(p) for p in pcs)
print("LEAF (PC)")
for f, c in leaf.most_common(30):
    print(f"{100 * c / max(len(pcs), 1):5.1f}% {f}")
pair = collections.Counter((sym(p), sym(l)) for p, l in zip(pcs, lrs))
print("PC <- LR (caller of a leaf, roughly)")
for (f, g), c in pair.most_common(30):
    print(f"{100 * c / max(len(pcs), 1):5.1f}% {f}  <-  {g}")
