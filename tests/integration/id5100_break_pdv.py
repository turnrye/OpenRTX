#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The [DATA]-break escape must survive a cold power-up, where PDV rises late.

`startup.S` used to skip the break poll whenever PDV (P11) read low, which is
exactly what a cold power-up looks like: RES# comes from IC308 on the super-cap
rail and releases before PDV's own detector (IC324) has risen. A build that
skipped the poll then booted the application and could never be recovered
(campaign.md, 2026-12-13). The escape now waits for PDV, lets 3VS settle after
raising PCON, and decides on the whole sampling window rather than on its first
sample.

This test drives that path with the machine's own inputs, which is the only way
to exercise it in QEMU:

  - boot with `data-break=on` and PDV low (pin-p1 bit 1 clear), so the startup
    is in the PDV wait when it reaches the check;
  - raise PDV after a second, as the supply does on a real cold start;
  - release the break, as a person does once the radio is up;
  - expect Icom's loader to answer the update handshake (`34 84 00` -> 0xAA),
    which is where the escape goes.

Without the fix the main would boot OpenRTX instead and the handshake would get
no answer. Requires qemu-id5100 (the `data-break` property).

**Run it against an image that cannot recover itself**, one built with
`-Did5100_console_diag=true`. The full image passes either way, because its own
`power_init` waits in standby and resets the CPU again once PDV rises -- the
longer path that worked twice on hardware. The diagnostic never reaches
`power_init`, so it is the image that a PDV-skipping startup actually locks out,
and the only one that discriminates.

    QEMU_RX=/path/to/qemu-system-rx \\
        MAIN_IMAGE=build_rx610_diag/openrtx_id5100_main_full.bin \\
        python3 tests/integration/id5100_break_pdv.py

Exit status is 0 when the loader answered.
"""
import os
import socket
import subprocess
import sys
import tempfile
import time

QEMU_RX = os.environ["QEMU_RX"]
MAIN_IMAGE = os.environ["MAIN_IMAGE"]
CONSOLE_PORT = int(os.environ.get("CONSOLE_PORT", "5795"))
OUT = os.path.abspath(os.environ.get("OUT", "id5100_break_pdv"))

PDV_BIT = 0x02          # P11, bit 1 of the port
# -icount shift=4 with sleep on keeps virtual time close to wall time, so these
# delays are meaningful: PDV_LATE_S must be inside startup.S's 1 s PDV wait, and
# SETTLE_S must cover its 15 ms rail settle plus the 200 ms sampling window.
PDV_LATE_S = 0.02       # well inside startup.S's ~100 ms PDV wait
SETTLE_S = 0.5          # covers the 15 ms rail settle and the 200 ms window
RELEASE_S = 2.0


def note(line):
    print(line, flush=True)


class Monitor:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise RuntimeError("monitor did not come up")
        time.sleep(0.3)
        self.s.recv(65536)

    def cmd(self, c, wait=0.4):
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        try:
            return self.s.recv(65536).decode(errors="replace")
        except socket.timeout:
            return ""

    def close(self):
        self.s.close()


def read_console(sock, seconds):
    end, out = time.time() + seconds, b""
    sock.settimeout(0.2)
    while time.time() < end:
        try:
            d = sock.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            break
        if d:
            out += d
    return out


def main():
    os.makedirs(OUT, exist_ok=True)
    mon_path = os.path.join(OUT, "monitor.sock")
    if os.path.exists(mon_path):
        os.unlink(mon_path)
    if os.path.exists(mon_path + ".tmp"):
        os.unlink(mon_path + ".tmp")

    # PDV low and the [DATA] line held in break, as at a cold power-up.
    machine = f"id5100-rx610,data-break=on,pin-p1=0x00"
    serial = ["-serial", "null", "-serial", "null", "-serial", "null",
              "-serial", "null", "-serial", "null"]
    serial += ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"]
    note(f"starting QEMU with {machine}")
    qemu = subprocess.Popen(
        [QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none",
         "-icount", "shift=4", "-S",
         "-monitor", f"unix:{mon_path},server,nowait"] + serial,
        stdout=open(os.path.join(OUT, "qemu.txt"), "w"),
        stderr=subprocess.STDOUT)

    ok = False
    try:
        mon = Monitor(mon_path)

        note("releasing the CPU from reset with PDV low, as at a cold start")
        mon.cmd("cont", wait=0.02)
        time.sleep(PDV_LATE_S)
        note("raising PDV")
        mon.cmd(f"qom-set /machine pin-p1 {PDV_BIT:#04x}")

        time.sleep(SETTLE_S)
        note("releasing the break")
        mon.cmd("qom-set /machine data-break off")

        time.sleep(RELEASE_S)

        note("asking Icom's loader for the update handshake")
        s = socket.create_connection(("127.0.0.1", CONSOLE_PORT), timeout=5)
        s.sendall(b"\x34\x84\x00")
        got = read_console(s, 3.0)
        s.close()
        note(f"  reply: {got.hex() or '(nothing)'}")
        ok = b"\xaa" in got
        mon.close()
    except Exception as e:                       # noqa: BLE001 - report and fail
        note(f"error: {e}")
    finally:
        qemu.terminate()
        qemu.wait()
        time.sleep(0.5)

    note("PASS: the loader answered after a late PDV rise" if ok
         else "FAIL: no answer from the loader")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
