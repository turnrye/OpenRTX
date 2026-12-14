#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Negative cases for the [DATA]-break escape: the loader must stay out.

The escape hands the main unit to Icom's loader only when the [DATA] line is
held low on EVERY sample of the start-up window. The loader is the only thing
that answers the model tag (ICOM3484M -> 0x55): the running application never
does, and its own handover (34 84 00 -> 0xAA, then the loader) is by design.

  no-break    PDV rises normally, the [DATA] line never in break: the banner
              appears and the tag gets no answer;
  pdv-never   PDV never rises (the bench supply missing): power_init puts the
              radio in standby, which is the correct product behaviour, so the
              banner is absent -- and the tag still gets no answer, which is
              what separates "off" from "the loader has it".

The one-sample glitch case is not testable from the monitor: under -icount the
break window is well under a millisecond of wall time, so any monitor-toggled
pulse is a full break (the positive case, id5100_break_pdv.py). The
no-glitch guarantee is a code property: the window requires low on every
sample (startup.S).

Requires qemu-id5100 (the `pin-p1` property):

    QEMU_RX=/path/to/qemu-system-rx MAIN_IMAGE=/path/to/main_full.bin \\
        python3 tests/integration/id5100_break_negative.py
"""
import os
import socket
import subprocess
import sys
import tempfile
import time

QEMU_RX = os.environ["QEMU_RX"]
MAIN_IMAGE = os.environ["MAIN_IMAGE"]
CONSOLE_PORT = int(os.environ.get("CONSOLE_PORT", "5797"))
OUT = os.path.abspath(os.environ.get("OUT", "id5100_break_negative"))
BANNER = b"ID-5100 main: OpenRTX radio"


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

    def cmd(self, c, wait=0.3):
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        try:
            return self.s.recv(65536).decode(errors="replace")
        except socket.timeout:
            return ""

    def close(self):
        self.s.close()


def read_console(seconds):
    s = socket.create_connection(("127.0.0.1", CONSOLE_PORT), timeout=5)
    s.settimeout(0.2)
    end, out = time.time() + seconds, b""
    while time.time() < end:
        try:
            d = s.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            break
        if d:
            out += d
    s.close()
    return out


def run_case(name, steps):
    """steps: [(delay_s, monitor command, hold)] run in order; then read."""
    mon_path = os.path.join(OUT, f"monitor_{name}.sock")
    if os.path.exists(mon_path):
        os.unlink(mon_path)
    machine = "id5100-rx610,pin-p1=0x00"     # PDV low at reset, as a cold start
    serial = ["-serial", "null"] * 5
    serial += ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"]
    qemu = subprocess.Popen(
        [QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none",
         "-icount", "shift=4", "-S",
         "-monitor", f"unix:{mon_path},server,nowait"] + serial,
        stdout=open(os.path.join(OUT, f"qemu_{name}.txt"), "w"),
        stderr=subprocess.STDOUT)
    try:
        mon = Monitor(mon_path)
        mon.cmd("cont", wait=0.02)
        for delay, command, hold in steps:
            time.sleep(delay)
            mon.cmd(command, wait=0.02)
            if hold:
                time.sleep(hold)
        banner = read_console(8.0)
        loader = ""
        s = socket.create_connection(("127.0.0.1", CONSOLE_PORT), timeout=5)
        s.settimeout(2.0)
        try:
            s.sendall(b"\x34\x84\x00")
            end = time.time() + 2.0
            while time.time() < end:
                try:
                    d = s.recv(4096)
                except socket.timeout:
                    continue
                if d:
                    loader += d.decode(errors="replace")
        finally:
            s.close()
        mon.close()
        booted = BANNER in banner
        silent = loader == ""
        note(f"  {name}: banner {'yes' if booted else 'NO'}, "
             f"loader {'silent' if silent else 'answered ' + loader!r}")
        return booted and silent
    except Exception as e:                       # noqa: BLE001 - report and fail
        note(f"  {name}: error {e}")
        return False
    finally:
        qemu.terminate()
        qemu.wait()
        time.sleep(0.3)


TAG = b"ICOM3484M"


def tag_answered():
    """The resident loader answers the model tag with 0x55; nothing else does."""
    s = socket.create_connection(("127.0.0.1", CONSOLE_PORT), timeout=5)
    s.settimeout(0.3)
    out = b""
    try:
        for _ in range(8):
            s.sendall(TAG)
            try:
                out += s.recv(4096)
            except socket.timeout:
                pass
            if b"\x55" in out:
                return True
    finally:
        s.close()
    return False


def main():
    os.makedirs(OUT, exist_ok=True)
    results = []

    # PDV rises 100 ms in; the line never goes low: the app boots and answers.
    mon_path = os.path.join(OUT, "monitor_nb.sock")
    if os.path.exists(mon_path):
        os.unlink(mon_path)
    qemu = subprocess.Popen(
        [QEMU_RX, "-M", "id5100-rx610,pin-p1=0x00", "-bios", MAIN_IMAGE,
         "-display", "none", "-icount", "shift=4", "-S",
         "-monitor", f"unix:{mon_path},server,nowait",
         "-serial", "null", "-serial", "null", "-serial", "null",
         "-serial", "null",
         "-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"],
        stdout=open(os.path.join(OUT, "qemu_nb.txt"), "w"),
        stderr=subprocess.STDOUT)
    try:
        mon = Monitor(mon_path)
        mon.cmd("cont", wait=0.02)
        time.sleep(0.1)
        mon.cmd("qom-set /machine pin-p1 0x02")
        banner = read_console(6.0)
        answered = tag_answered()
        mon.close()
        note(f"  no-break: banner {'yes' if BANNER in banner else 'NO'}, "
             f"tag {'ANSWERED' if answered else 'unanswered'}")
        results.append(("no-break", BANNER in banner and not answered))
    except Exception as e:                       # noqa: BLE001 - report and fail
        note(f"  no-break: error {e}")
        results.append(("no-break", False))
    finally:
        qemu.terminate()
        qemu.wait()
        time.sleep(0.3)

    # PDV never rises: standby (off) is correct; the loader must not have it.
    mon_path = os.path.join(OUT, "monitor_pn.sock")
    if os.path.exists(mon_path):
        os.unlink(mon_path)
    qemu = subprocess.Popen(
        [QEMU_RX, "-M", "id5100-rx610,pin-p1=0x00", "-bios", MAIN_IMAGE,
         "-display", "none", "-icount", "shift=4", "-S",
         "-monitor", f"unix:{mon_path},server,nowait",
         "-serial", "null", "-serial", "null", "-serial", "null",
         "-serial", "null",
         "-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"],
        stdout=open(os.path.join(OUT, "qemu_pn.txt"), "w"),
        stderr=subprocess.STDOUT)
    try:
        mon = Monitor(mon_path)
        mon.cmd("cont", wait=0.02)
        time.sleep(1.0)
        banner = read_console(3.0)
        answered = tag_answered()
        mon.close()
        note(f"  pdv-never: banner {'yes' if BANNER in banner else 'absent (standby, as designed)'}, "
             f"tag {'ANSWERED' if answered else 'unanswered'}")
        results.append(("pdv-never", (BANNER not in banner) and not answered))
    except Exception as e:                       # noqa: BLE001 - report and fail
        note(f"  pdv-never: error {e}")
        results.append(("pdv-never", False))
    finally:
        qemu.terminate()
        qemu.wait()
        time.sleep(0.3)

    ok = all(r for _, r in results)
    for name, r in results:
        note(f"{'PASS' if r else 'FAIL'}: {name}")
    note(f"RESULT: {sum(r for _, r in results)}/{len(results)} negative cases pass")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
