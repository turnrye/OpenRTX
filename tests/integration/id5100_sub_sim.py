#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The ID-5100 SUB firmware's host build (openrtx_id5100_sub_sim) against a stand-in for the
QEMU machine's SUB line and the main: this script clocks the bursts as the main does, speaks
core/peer as the main's SubPeer does, and reads what the simulated pins did.

Checked:
  - identity: out of reset the SUB holds SCRXD low (its hello queued);
  - hello (ROLE_RF, its firmware), sync request, the groups whole, rf_applied = the version;
  - the PLL words latched equal the stock arithmetic's (id5100_peer.sub_plan), and a delta
    (a tune) moves rf_applied and the words;
  - the PA rails: keyed with the TX permit and a TX frequency on the allow-list, off outside
    it, and dropped when the link goes silent;
  - recovery: SCTRG held low across the reset enters Icom's loader, a short low does not;
    the stock FB 02 FE frame and the loader port's frame enter it too.

Environment: SUB_SIM (the executable), PORT_BASE (default 7155; this uses PORT_BASE + 9).
usage: SUB_SIM=build_linux/openrtx_id5100_sub_sim tests/integration/id5100_sub_sim.py
"""
import os
import queue
import re
import socket
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "scripts"))
import id5100_peer as peer  # noqa: E402

SUB_SIM = os.environ.get("SUB_SIM", "build_linux/openrtx_id5100_sub_sim")
PORT = int(os.environ.get("PORT_BASE", "7155")) + 9
checks = []


def check(name, ok):
    checks.append((name, ok))
    print(f"{'PASS' if ok else 'FAIL'}: {name}", flush=True)


class Qemu:
    """QEMU's end of the socket and the main's: bursts, and core/peer as SubPeer speaks it."""

    def __init__(self, conn, lines):
        self.s = peer.SubSocket(conn)
        self.lines = lines
        self.block = None              # (id, bytes) the SUB offered
        self.attention = False
        self.sctxi = 0
        self.txq = bytearray()         # main -> SUB bytes
        self.rx = peer.Rx(peer.SUB_PAYLOAD)
        self.p, self.rf = peer.pb(), peer.pb_sub()
        self.hello = None
        self.up = False
        self.sync_req = 0
        self.values = None
        self.loader_sent = False
        self.clocking = True

    def pump(self, t=0.01):
        end = time.monotonic() + t
        while True:
            for kind, pl in self.s.recv(0.001):
                if kind == "T":
                    self.block = (pl[0], bytes(pl[1:]))
                elif kind == "A":
                    self.attention = pl[0] == 0
                elif kind == "I":
                    self.sctxi = pl[0]
            if self.clocking and (self.attention or self.txq):
                self.burst()
            if time.monotonic() >= end:
                return

    def burst(self, main=None):
        bid, blk = self.block if self.block else (0, bytes(peer.SUB_BURST))
        self.block = None
        if main is None:
            main = bytes(self.txq[:peer.SUB_BURST])
            del self.txq[:len(main)]
        self.s.send("B", bytes([bid, 0]) + main.ljust(peer.SUB_BURST, b"\x00"))
        for prt, pl in self.rx.feed(blk):
            self.frame(prt, pl)

    def send(self, port, msg):
        self.txq += peer.frame(port, msg.SerializeToString())

    def frame(self, prt, pl):
        p, rf = self.p, self.rf
        if prt == peer.PORT_LINK:
            m = p.LinkMsg.FromString(pl)
            w = m.WhichOneof("msg")
            if w == "hello":
                self.hello = m.hello
                self.send(peer.PORT_LINK, p.LinkMsg(hello_ack=p.HelloAck(proto_version=1, epoch=0x5100)))
                self.up = True
            elif w == "ping":
                self.send(peer.PORT_LINK, p.LinkMsg(pong=p.Pong()))
        elif prt == peer.PORT_STATE:
            m = p.StateMsg.FromString(pl)
            if m.kind == p.STATE_SYNC_REQ:
                self.sync_req += 1
        elif prt == peer.PORT_VALUES:
            self.values = rf.Values.FromString(pl)

    def wait(self, what, timeout=2.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.pump(0.005)
            if what():
                return True
        return False

    def grep(self, pattern, timeout=1.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.pump(0.005)
            for line in list(self.lines):
                if re.search(pattern, line):
                    return line
        return None


def main():
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", PORT))
    srv.listen(1)
    sim = subprocess.Popen([SUB_SIM, f"127.0.0.1:{PORT}"], stdout=subprocess.PIPE, text=True)
    conn, _ = srv.accept()
    lines = []

    def reader():
        for line in sim.stdout:
            lines.append(line.strip())
    threading.Thread(target=reader, daemon=True).start()

    q = Qemu(conn, lines)
    p = q.p

    # Out of reset, as the main releases SCRES
    q.s.send("H")
    q.s.send("R", b"\x01")
    q.clocking = False
    check("identity: SCRXD held low with the hello queued", q.wait(lambda: q.attention, 0.5))
    q.clocking = True
    check("hello ROLE_RF with the firmware", q.wait(lambda: q.hello is not None)
          and q.hello.role == p.ROLE_RF and q.hello.firmware.startswith("OpenRTX SUB"))
    check("sync request after the answer", q.wait(lambda: q.sync_req > 0))

    synth = p.Synth(if_a_hz=38_850_000, if_b_hz=46_350_000, rx_a_hz=146_520_000, rx_b_hz=446_000_000,
                    tx_hz=0, step_a_hz=5000, step_b_hz=5000, step_tx_hz=5000, lo_mode_a=0, lo_mode_b=1,
                    presc_a=False, presc_b=False, tx_mode=False, tx_pll=0)
    routing = p.Routing(mic=3, main_dasel=False, l_dasel=False, r_dasel=False, play=False, micmute=True,
                        vrx_rpt=False, urx_rpt=False, fmrec_sel=False, af_sw=True, af_rsw=False,
                        l_rmute=False, r_rmute=False, dtcs_sel=False, clsft=3, l_afmute=True,
                        r_afmute=True, dcsft=True)
    q.send(peer.PORT_STATE, p.StateMsg(kind=p.STATE_FULL, version=1, synth=synth))
    q.send(peer.PORT_STATE, p.StateMsg(kind=p.STATE_FULL, version=1, routing=routing))
    q.send(peer.PORT_VALUES, p.Values(refc_a=0x81, refc_b=0x7E))
    check("rf_applied = 1 after the groups", q.wait(lambda: q.values is not None and q.values.rf_applied == 1))

    want = peer.sub_plan(synth)
    check("PLL A words: stock arithmetic", q.grep(f"PLL A R 0x{want[0]['r_word']:05X}") is not None
          and q.grep(f"PLL A N 0x{want[0]['n_word']:05X}") is not None)
    check("PLL B words: stock arithmetic", q.grep(f"PLL B R 0x{want[1]['r_word']:05X}") is not None
          and q.grep(f"PLL B N 0x{want[1]['n_word']:05X}") is not None)
    check("routing on the ports", q.grep("ROUTING 09 02 01 3B") is not None)
    check("trims on the D/As", q.grep("REFC 81 7E") is not None)

    # A tune: a delta
    q.send(peer.PORT_STATE, p.StateMsg(kind=p.STATE_DELTA, version=2, synth=p.Synth(rx_a_hz=145_500_000)))
    synth.rx_a_hz = 145_500_000
    want = peer.sub_plan(synth)
    check("a tune: rf_applied 2", q.wait(lambda: q.values.rf_applied == 2))
    check("a tune: PLL A's new N word", q.grep(f"PLL A N 0x{want[0]['n_word']:05X}") is not None)

    # TX
    q.send(peer.PORT_STATE, p.StateMsg(kind=p.STATE_DELTA, version=3,
                                       synth=p.Synth(tx_hz=146_520_000, tx_mode=True)))
    q.wait(lambda: q.values.rf_applied == 3)
    check("TX mode: PLL A on f_TX", q.grep(f"PLL A N 0x{peer.pll_n_word(peer.pll_div(146_520_000, 5000), False):05X}")
          is not None)
    q.s.send("P", b"\x01\x01")
    check("keyed: VHF rail, SCTXI", q.wait(lambda: q.sctxi == 1 and q.values.tx_rails == 1))
    q.clocking = False
    t0 = time.monotonic()
    while q.sctxi == 1 and time.monotonic() - t0 < 2:
        for kind, pl in q.s.recv(0.005):
            if kind == "I":
                q.sctxi = pl[0]
            elif kind == "T":
                q.block = (pl[0], bytes(pl[1:]))
            elif kind == "A":
                q.attention = pl[0] == 0
    dt = time.monotonic() - t0
    check(f"link silent: rails off after {dt * 1000:.0f} ms (0.5 s rule)", q.sctxi == 0 and 0.45 < dt < 0.8)
    q.clocking = True
    q.s.send("P", b"\x01\x00")
    q.send(peer.PORT_STATE, p.StateMsg(kind=p.STATE_DELTA, version=4, synth=p.Synth(tx_hz=222_000_000)))
    q.wait(lambda: q.values.rf_applied == 4)
    q.s.send("P", b"\x01\x01")
    q.wait(lambda: q.values.rf_fault & 0x02, 0.5)
    check("222 MHz: refused (allow-list), no rails", q.sctxi == 0 and (q.values.rf_fault & 0x02) != 0)
    q.s.send("P", b"\x01\x00")
    q.pump(0.05)

    # Recovery
    q.burst(b"\xfb\x02\xfe")
    check("stock FB 02 FE: into the loader", q.grep("LOADER FB 02 FE") is not None)
    q.s.send("H")
    q.s.send("R", b"\x00")
    check("SCTRG low across the reset: into the loader", q.grep("LOADER escape", 0.5) is not None)
    lines.clear()
    q.s.send("H")
    q.s.send("R", b"\x00")
    time.sleep(0.01)
    q.s.send("P", b"\x01\x00")
    q.hello = None
    check("SCTRG low 10 ms: a normal start", q.wait(lambda: q.hello is not None)
          and q.grep("LOADER", 0.1) is None)
    q.up = False
    q.wait(lambda: q.sync_req > 1)
    q.txq += peer.frame(peer.PORT_LOADER)
    check("loader port frame: into the loader", q.grep("LOADER port 0x20") is not None)

    sim.kill()
    failed = [n for n, ok in checks if not ok]
    print(f"RESULT: {len(checks) - len(failed)}/{len(checks)} checks passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
