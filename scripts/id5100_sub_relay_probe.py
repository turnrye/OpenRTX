#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Probe the ID-5100 SUB's boot block loader from the PC, through the main
unit's 34 84 01 relay, paced as Icom's updater paces it. Erases nothing.

The PC sends 34 84 01 on [DATA]: the main answers AA, sends the SUB FB 02 FE
and relays bytes both ways (platform/targets/ID5100_main/sub_relay.h). This
script then runs the loader's handshake one byte at a time at 38400 baud,
as the stock relay forwards Icom's updater's bytes:

    ICOM3484S -> 55, 00 -> 00, 5A -> A5, 63 ('c') -> AA, "0.00-000" -> AA,
    a length, 04 B6 -> 04 B6 (any length: no program follows)

and stops there, sending no program. The loader erases nothing before the
program's last byte; about two seconds later its byte wait gives up and it
sends "ERROR" (0x165C), which ends the relay: the main resets two seconds
after that, the SUB with it, and the SUB's application comes back.

Each byte is printed with the time since 34 84 01. Compare with the native
`subfw probe trace` on the main's console: the same loader, paced by the
main instead of the PC.

usage: id5100_sub_relay_probe.py PORT    (/dev/cu.usbserial-..., or tcp://host:port)
"""
import socket
import sys
import time


class Port:
    def __init__(self, name):
        if name.startswith("tcp://"):
            host, port = name[6:].rsplit(":", 1)
            self.s = socket.create_connection((host, int(port)))
            self.s.settimeout(0.05)
            self.ser = None
        else:
            import serial  # pyserial
            self.ser = serial.Serial(name, 38400, timeout=0.05)

    def write(self, data):
        if self.ser:
            self.ser.write(data)
            self.ser.flush()
        else:
            self.s.sendall(data)

    def read(self):
        if self.ser:
            return self.ser.read(256)
        try:
            return self.s.recv(256)
        except socket.timeout:
            return b""


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    port = Port(sys.argv[1])
    t0 = time.time()
    buf = bytearray()

    def stamp():
        return f"{(time.time() - t0) * 1000:8.1f} ms"

    def take(n, timeout):
        end = time.time() + timeout
        while len(buf) < n and time.time() < end:
            data = port.read()
            for b in data:
                print(f"{stamp()}  < {b:02X}")
            buf.extend(data)
        got = bytes(buf[:n])
        del buf[:n]
        return got

    def send(data, want, label):
        for b in data:
            print(f"{stamp()}  > {b:02X}")
            port.write(bytes([b]))
            time.sleep(0.0003)  # about one byte time at 38400
        got = take(len(want), 1.0)
        ok = got == want
        print(f"{stamp()}  {label}: {'OK' if ok else 'FAILED'} (want {want.hex(' ')}, got {got.hex(' ') or 'nothing'})")
        return ok

    port.read()
    ok = send(b"\x34\x84\x01", b"\xAA", "34 84 01 answered")
    ok = ok and send(b"ICOM3484S", b"\x55", "SYNC")
    ok = ok and send(b"\x00", b"\x00", "ZERO")
    ok = ok and send(b"\x5A", b"\xA5", "KEY")
    ok = ok and send(b"\x63", b"\xAA", "CODE")
    ok = ok and send(b"0.00-000", b"\xAA", "VERSION")
    ok = ok and send(b"\x04\xB6", b"\x04\xB6", "LENGTH")
    print(f"{stamp()}  handshake {'OK' if ok else 'FAILED'}; no program sent. "
          "Waiting for the loader's ERROR (about 2 s) and the main's reset.")
    end = time.time() + 8
    tail = bytearray()
    while time.time() < end:
        data = port.read()
        if data:
            print(f"{stamp()}  < {data!r}")
            tail.extend(data)
    print("ERROR came back" if b"ERROR" in tail else "no ERROR seen")
    print("the main restarted" if b"ID-5100 main" in tail else "no restart banner seen")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
