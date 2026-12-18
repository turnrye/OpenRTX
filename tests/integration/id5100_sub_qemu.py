#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The ID-5100 main (QEMU RX610 machine) with a SUB running OpenRTX on its SUB line.

The main runs openrtx_id5100_main_full.bin in the id5100-rx610 machine with sub-peer=: the
SUB line's bursts go to a socket, where the SUB firmware's host build
(openrtx_id5100_sub_sim) answers, then, in a second run, id5100_peer.py play-sub. A head
main's console (freq) retunes the selected tuner.

Checked, for each SUB:
  - the main's probe finds a peer SUB (no stock frames in sub.log, bursts only);
  - the link comes up and the SUB reports the groups applied;
  - the selected tuner set to 146.520, then 446.000 MHz reaches the SUB as a delta,
    rf_applied follows, and the PLL words are the stock arithmetic's.

Environment:
  MAIN_IMAGE  main full image (openrtx_id5100_main_full.bin)
  QEMU_RX     qemu-system-rx with the id5100-rx610 machine and sub-peer=
  SUB_SIM     openrtx_id5100_sub_sim (host build)
  OUT         output directory (default ./id5100_sub_qemu)
  PORT_BASE   first of the ports used (default 7155): console +5, SUB +8
  MAIN_ICOUNT -icount value (default shift=4)
"""
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))
import id5100_peer as peer  # noqa: E402

MAIN_IMAGE = os.environ["MAIN_IMAGE"]
QEMU_RX = os.environ["QEMU_RX"]
SUB_SIM = os.environ.get("SUB_SIM", "build_linux/openrtx_id5100_sub_sim")
OUT = os.path.abspath(os.environ.get("OUT", "id5100_sub_qemu"))
PORT_BASE = int(os.environ.get("PORT_BASE", "7155"))
LINK_PORT, CONSOLE_PORT, SUB_PORT = PORT_BASE + 1, PORT_BASE + 5, PORT_BASE + 8
MAIN_ICOUNT = os.environ.get("MAIN_ICOUNT", "shift=4")
EE_SIZE, CAL_ADDR, CAL_LEN = 0x40000, 0x3FB80, 588
checks = []


def check(name, ok):
    checks.append((name, ok))
    print(f"{'PASS' if ok else 'FAIL'}: {name}", flush=True)


def stock_eeprom(path):
    """A stock-formatted stand-in (as id5100_qemu.py): unknown data, a calibration block."""
    img = bytearray(b"\xff" * EE_SIZE)
    for a in range(0, 0x8000, 64):
        img[a:a + 16] = b"ICOM 5100 DATA..".replace(b"..", struct.pack("<H", a >> 6))
    for a in range(CAL_ADDR, CAL_ADDR + CAL_LEN):
        img[a] = (a * 7) & 0xFF
    open(path, "wb").write(img)


def console(cmd, wait=1.0):
    """One command on the main's [DATA] debug console (SCI5)."""
    c = socket.create_connection(("127.0.0.1", CONSOLE_PORT), timeout=5)
    c.settimeout(0.2)
    c.sendall((cmd + "\r").encode())
    out, end = "", time.time() + wait
    while time.time() < end:
        try:
            out += c.recv(4096).decode(errors="replace")
        except socket.timeout:
            pass
    c.close()
    return out


def run(sub_kind):
    tag = sub_kind
    os.makedirs(OUT, exist_ok=True)
    ee = os.path.join(OUT, "eeprom.bin")
    stock_eeprom(ee)
    sublog = os.path.join(OUT, f"main_sub_{tag}.log")
    peer_opt = "" if sub_kind == "stock" else "sub-peer=subp,"
    machine = f"id5100-rx610,{peer_opt}sub-log={sublog},pin-p3=0x83,pin-p8=0x0C,eeprom={ee}"
    chardev = [] if sub_kind == "stock" else \
        ["-chardev", f"socket,id=subp,host=127.0.0.1,port={SUB_PORT},server=on,wait=on"]
    serial = ["-serial", "null", "-serial", f"tcp::{LINK_PORT},server=on,wait=off"]
    serial += ["-serial", "null"] * 3 + ["-serial", f"tcp::{CONSOLE_PORT},server=on,wait=off"]
    qemu = subprocess.Popen([QEMU_RX, "-M", machine, "-bios", MAIN_IMAGE, "-display", "none",
                             "-icount", MAIN_ICOUNT, "-monitor", "none"] + chardev + serial, stdout=open(os.path.join(OUT, f"main_qemu_{tag}.txt"), "w"),
                            stderr=subprocess.STDOUT)
    time.sleep(0.5)
    if sub_kind == "stock":
        try:
            # Icom's SUB (the machine's stand-in): the probe keeps the register frames
            end = time.monotonic() + 40
            while time.monotonic() < end and "MAIN>SUB FC" not in open(sublog).read():
                time.sleep(0.5)
            for hz in (146_520_000, 446_000_000):
                check(f"[{tag}] console: freq {hz}", "freq set" in console(f"freq {hz}"))
                end = time.monotonic() + 20
                while time.monotonic() < end and f"A={hz} Hz" not in open(sublog).read():
                    time.sleep(0.5)
                check(f"[{tag}] {hz / 1e6:.3f} MHz as stock register frames", f"A={hz} Hz" in open(sublog).read())
            log = open(sublog).read()
            check(f"[{tag}] the power-on ping FB 01 FE, no bursts", "FB 01 FE" in log and "BURST" not in log)
        finally:
            qemu.kill()
            qemu.wait()
        return
    if sub_kind == "sim":
        cmd = [SUB_SIM, f"127.0.0.1:{SUB_PORT}"]
    else:
        cmd = [sys.executable, "-u", os.path.join(os.path.dirname(peer.__file__), "id5100_peer.py"), "play-sub",
               f"127.0.0.1:{SUB_PORT}"]
    sub = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    lines = []
    sublines = open(os.path.join(OUT, f"sub_{tag}.txt"), "w")

    def reader():
        for line in sub.stdout:
            lines.append(line.rstrip())
            sublines.write(line)
            sublines.flush()
    threading.Thread(target=reader, daemon=True).start()

    def wait_line(pattern, timeout, after=0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for line in lines[after:]:
                if re.search(pattern, line):
                    return line
            time.sleep(0.05)
        return None

    try:
        if sub_kind == "sim":
            check(f"[{tag}] link up", wait_line(r"LINK up", 40) is not None)
            check(f"[{tag}] groups applied", wait_line(r"APPLIED \d+", 20) is not None)
        else:
            check(f"[{tag}] link up", wait_line(r"HELLO_ACK", 40) is not None)
            check(f"[{tag}] groups applied", wait_line(r"^SYNTH v\d+", 20) is not None)

        for hz in (146_520_000, 446_000_000):
            mark = len(lines)
            check(f"[{tag}] console: freq {hz}", "freq set" in console(f"freq {hz}"))
            synth = peer.pb_sub().Synth(rx_a_hz=hz, lo_mode_a=1 if hz >= 400_000_000 else 0)
            q = peer.sub_plan(synth)[0]
            if sub_kind == "sim":
                got = wait_line(rf"SYNTH rxA {hz} ", 20, mark)
                plan = wait_line(rf"PLAN A lo {q['lo']} step 5000 r {q['r']} n {q['n']} ok 1", 5, mark)
                applied = wait_line(r"APPLIED \d+", 5, mark)
                word = wait_line(f"PLL A N 0x{q['n_word']:05X}", 5, mark)
                check(f"[{tag}] {hz / 1e6:.3f} MHz on the SUB: delta, plan, words, rf_applied",
                      None not in (got, plan, applied, word))
            else:
                got = wait_line(rf"^SYNTH v\d+ rxA {hz} ", 20, mark)
                word = wait_line(rf"PLL A: lo {q['lo']} step 5000 R {q['r']} N {q['n']} words R "
                                 rf"{q['r_word']:#06x} N {q['n_word']:#07x}", 5, mark)
                check(f"[{tag}] {hz / 1e6:.3f} MHz on the SUB: delta and words", None not in (got, word))
        log = open(sublog).read()
        check(f"[{tag}] the main spoke the SUB line only (bursts, no stock frames)",
              "BURST" in log and "MAIN>SUB" not in log)
    finally:
        sub.kill()
        qemu.kill()
        qemu.wait()


def main():
    for kind in ("stock", "sim", "play-sub"):
        run(kind)
    failed = [n for n, ok in checks if not ok]
    print(f"RESULT: {len(checks) - len(failed)}/{len(checks)} checks passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
