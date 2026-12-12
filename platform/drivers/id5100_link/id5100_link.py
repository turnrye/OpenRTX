#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5"]
# ///
"""ID-5100 head <-> main link (v1, rtx-level split): reference + bench tool.

Each half of the radio can be tested alone:

  play-main PORT   The computer stands in for the MAIN unit. Connect a 3.3 V USB-TTL
                   adapter to the head's J3 UART. Answers HELLO, feeds the head RSSI,
                   squelch, battery and clock, and prints every radio configuration the
                   head's OpenRTX UI sends (so you see tuning, mode and tone changes).
  play-head PORT   The computer stands in for the HEAD. Talks to the main unit (or the
                   QEMU RX610 model via socket://host:port): tunes it from the command
                   line and prints RSSI / squelch / PTT / battery it reports.
                   Transmit stays disabled unless --allow-tx.
  enter-loader PORT  Send ENTER_LOADER once: a running head hands over to Icom's
                   resident loader, to be reflashed over the cable.
  selftest         Round-trip tests.
  crosscheck IN OUT  Decode C-written frames from IN, write Python frames to OUT.

PORT is a serial device (/dev/tty.usbserial-*) or socket://host:port.
"""
from __future__ import annotations
import argparse, struct, sys, time

PROTO_VERSION = 1
LINK_BAUD = 38400
HELLO, RTX_CONFIG, PLATFORM, SET_TIME, SHUTDOWN, PING = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
HELLO_ACK, RTX_STATUS, M17_INFO, TIME, PONG, ENTER_LOADER = 0x81, 0x82, 0x83, 0x84, 0x86, 0x88
NAMES = {v: k for k, v in globals().items() if isinstance(v, int) and k.isupper() and k not in ("PROTO_VERSION", "LINK_BAUD")}
CFG_BW, CFG_TX_DISABLE, CFG_PTT_DISABLE, CFG_SCAN = 0x03, 0x04, 0x08, 0x10
CFG_RX_TONE_EN, CFG_TX_TONE_EN, CFG_TONE_EN = 0x20, 0x40, 0x80
ST_SQL_OPEN, ST_PTT, ST_LSF_OK = 0x01, 0x02, 0x04
OPMODES = {0: "NONE", 1: "FM", 2: "DMR", 3: "M17"}
OPSTATUS = {0: "OFF", 1: "RX", 2: "TX"}


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def cobs_encode(data: bytes) -> bytes:
    out, block = bytearray(), bytearray()
    for b in data:
        if b == 0:
            out += bytes([len(block) + 1]) + block
            block = bytearray()
        else:
            block.append(b)
            if len(block) == 254:
                out += b"\xff" + block
                block = bytearray()
    out += bytes([len(block) + 1]) + block
    return bytes(out)


def cobs_decode(data: bytes) -> bytes | None:
    out, i = bytearray(), 0
    while i < len(data):
        code = data[i]
        if code == 0 or i + code > len(data) + 0 and i + code - 1 >= len(data) + 1:
            return None
        out += data[i + 1:i + code]
        i += code
        if code != 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def frame(mtype: int, seq: int, body: bytes = b"") -> bytes:
    raw = bytes([mtype, seq & 0xFF]) + body
    return cobs_encode(raw + struct.pack("<H", crc16(raw))) + b"\x00"


class Rx:
    """Byte-stream receiver; yields (type, seq, body) per valid frame."""
    def __init__(self):
        self.buf, self.crc_errors = bytearray(), 0

    def feed(self, data: bytes):
        for b in data:
            if b:
                self.buf.append(b)
                continue
            if self.buf:
                dec = cobs_decode(bytes(self.buf))
                if dec is None or len(dec) < 4 or struct.unpack("<H", dec[-2:])[0] != crc16(dec[:-2]):
                    self.crc_errors += 1
                else:
                    yield dec[0], dec[1], dec[2:-2]
            self.buf.clear()


def _addr(s: str) -> bytes:
    return s.encode()[:10].ljust(10, b"\x00")


def pack_rtx_config(c: dict) -> bytes:
    return (struct.pack("<BBBIIIBHHBB", c["cfg_seq"], c["op_mode"], c["flags"], c["rx_freq"], c["tx_freq"],
                        c["tx_power_mw"], c["sql_level"], c["rx_tone"], c["tx_tone"], c["m17_can"], c["m17_flags"])
            + _addr(c.get("src_addr", "")) + _addr(c.get("dst_addr", "")))


def unpack_rtx_config(b: bytes) -> dict:
    k = ("cfg_seq", "op_mode", "flags", "rx_freq", "tx_freq", "tx_power_mw", "sql_level", "rx_tone", "tx_tone", "m17_can", "m17_flags")
    d = dict(zip(k, struct.unpack("<BBBIIIBHHBB", b[:22])))
    d["src_addr"] = b[22:32].split(b"\x00")[0].decode(errors="replace")
    d["dst_addr"] = b[32:42].split(b"\x00")[0].decode(errors="replace")
    return d


def pack_rtx_status(s: dict) -> bytes:
    return struct.pack("<BBBiHB", s["cfg_seq_applied"], s["op_status"], s["flags"], s["rssi"], s["vbat_mv"], s["mic_level"])


def unpack_rtx_status(b: bytes) -> dict:
    return dict(zip(("cfg_seq_applied", "op_status", "flags", "rssi", "vbat_mv", "mic_level"), struct.unpack("<BBBiHB", b)))


def pack_datetime(t: time.struct_time) -> bytes:
    return bytes([t.tm_hour, t.tm_min, t.tm_sec, t.tm_wday + 1, t.tm_mday, t.tm_mon, t.tm_year % 100])


def describe_config(c: dict) -> str:
    bw = "25k" if (c["flags"] & CFG_BW) == 1 else "12.5k"
    tone = lambda en, v: f"{v / 10:.1f}" if en else "-"
    return (f"cfg#{c['cfg_seq']} {OPMODES.get(c['op_mode'], c['op_mode'])} RX {c['rx_freq'] / 1e6:.4f} TX {c['tx_freq'] / 1e6:.4f} MHz "
            f"bw {bw} sql {c['sql_level']} pwr {c['tx_power_mw']} mW tone rx {tone(c['flags'] & CFG_RX_TONE_EN, c['rx_tone'])} "
            f"tx {tone(c['flags'] & CFG_TX_TONE_EN, c['tx_tone'])}{' TXDISABLE' if c['flags'] & CFG_TX_DISABLE else ''}")


def open_port(url: str):
    import serial
    return serial.serial_for_url(url, baudrate=LINK_BAUD, timeout=0.02)


def play_main(args):
    port, rx, seq = open_port(args.port), Rx(), 0
    applied, t_status, t_time, rssi = 0, 0.0, 0.0, -130
    print(f"playing MAIN on {args.port} @ {LINK_BAUD}; Ctrl-C to stop")
    while True:
        for mtype, _, body in rx.feed(port.read(512)):
            if mtype == HELLO:
                print(f"HELLO from head (proto {body[0]}, fw {struct.unpack('<H', body[1:3])[0]})")
                port.write(frame(HELLO_ACK, seq, struct.pack("<BHB", PROTO_VERSION, 1, 0x01))); seq += 1
            elif mtype == RTX_CONFIG:
                c = unpack_rtx_config(body); applied = c["cfg_seq"]; print("CONFIG", describe_config(c))
            elif mtype == PLATFORM:
                print(f"PLATFORM volume {body[0]}")
            elif mtype == SET_TIME:
                print("SET_TIME", list(body))
            elif mtype == SHUTDOWN:
                print("SHUTDOWN requested")
            elif mtype == PING:
                port.write(frame(PONG, seq, struct.pack("<IHH", int(time.monotonic() * 1000) & 0xFFFFFFFF, rx.crc_errors, 0))); seq += 1
        now = time.monotonic()
        if now - t_status >= 0.1:
            t_status, rssi = now, (rssi + 2 if rssi < -50 else -130)
            flags = (ST_SQL_OPEN if rssi > -110 else 0) | (ST_PTT if args.ptt else 0)
            st = {"cfg_seq_applied": applied, "op_status": 2 if args.ptt else 1, "flags": flags, "rssi": rssi, "vbat_mv": 13800, "mic_level": 0}
            port.write(frame(RTX_STATUS, seq, pack_rtx_status(st))); seq += 1
        if now - t_time >= 1.0:
            t_time = now; port.write(frame(TIME, seq, pack_datetime(time.localtime()))); seq += 1


def play_head(args):
    port, rx, seq = open_port(args.port), Rx(), 0
    flags = (1 if args.bw == 25 else 0) | (0 if args.allow_tx else CFG_TX_DISABLE)
    if args.tone:
        flags |= CFG_RX_TONE_EN | CFG_TX_TONE_EN | CFG_TONE_EN
    cfg = {"cfg_seq": 1, "op_mode": 1, "flags": flags, "rx_freq": int(args.freq), "tx_freq": int(args.freq + args.offset),
           "tx_power_mw": args.power, "sql_level": args.sql, "rx_tone": int(round((args.tone or 0) * 10)),
           "tx_tone": int(round((args.tone or 0) * 10)), "m17_can": 0, "m17_flags": 0}
    acked, t_hello, t_cfg, t_ping, last = False, 0.0, 0.0, 0.0, None
    print(f"playing HEAD on {args.port}; target {describe_config(cfg)}")
    while True:
        now = time.monotonic()
        if not acked and now - t_hello >= 0.2:
            t_hello = now; port.write(frame(HELLO, seq, struct.pack("<BH", PROTO_VERSION, 1))); seq += 1
        if acked and (last is None or last["cfg_seq_applied"] != cfg["cfg_seq"]) and now - t_cfg >= 0.5:
            t_cfg = now; port.write(frame(RTX_CONFIG, seq, pack_rtx_config(cfg))); seq += 1
        if acked and now - t_ping >= 1.0:
            t_ping = now; port.write(frame(PING, seq)); seq += 1
        for mtype, _, body in rx.feed(port.read(512)):
            if mtype == HELLO_ACK:
                acked = True; print(f"HELLO_ACK main proto {body[0]} fw {struct.unpack('<H', body[1:3])[0]} caps 0x{body[3]:02x}")
            elif mtype == RTX_STATUS:
                st = unpack_rtx_status(body)
                if st != last:
                    print(f"STATUS cfg#{st['cfg_seq_applied']} {OPSTATUS.get(st['op_status'])} RSSI {st['rssi']} dBm "
                          f"sql {'OPEN' if st['flags'] & ST_SQL_OPEN else 'closed'} ptt {'ON' if st['flags'] & ST_PTT else 'off'} "
                          f"vbat {st['vbat_mv'] / 1000:.2f} V")
                last = st
            elif mtype == TIME:
                print("TIME", list(body)) if args.verbose else None
            elif mtype == PONG and args.verbose:
                print("PONG", struct.unpack("<IHH", body))


def enter_loader(args):
    port = open_port(args.port)
    port.write(frame(ENTER_LOADER, 0))
    port.flush()
    print(f"ENTER_LOADER sent on {args.port}")


def selftest():
    assert crc16(b"123456789") == 0x29B1
    for n in range(0, 700):
        data = bytes((0 if i % 7 == 0 else (i * 31 + n) & 0xFF) for i in range(n))
        enc = cobs_encode(data)
        assert 0 not in enc and cobs_decode(enc) == data, n
    c = {"cfg_seq": 7, "op_mode": 1, "flags": 1 | CFG_TX_TONE_EN | CFG_TONE_EN, "rx_freq": 146520000, "tx_freq": 146520000,
         "tx_power_mw": 5000, "sql_level": 3, "rx_tone": 1000, "tx_tone": 1000, "m17_can": 0, "m17_flags": 1,
         "src_addr": "K0RET", "dst_addr": "ALL"}
    b = pack_rtx_config(c); assert len(b) == 42 and unpack_rtx_config(b) == c
    s = {"cfg_seq_applied": 7, "op_status": 1, "flags": 1, "rssi": -97, "vbat_mv": 13800, "mic_level": 42}
    assert unpack_rtx_status(pack_rtx_status(s)) == s
    r = Rx(); f = frame(RTX_CONFIG, 9, b); bad = bytearray(f); bad[6] ^= 1
    got = list(r.feed(b"\x11\x00" + bytes(bad) + f))
    assert got == [(RTX_CONFIG, 9, b)] and r.crc_errors == 2
    print("ALL PYTHON TESTS PASS")


def crosscheck(inp, out):
    with open(inp, "rb") as fh:
        got = list(Rx().feed(fh.read()))
    names = [NAMES[t] for t, _, _ in got]
    assert names == ["RTX_CONFIG", "RTX_STATUS", "PING"], names
    c = unpack_rtx_config(got[0][2]); s = unpack_rtx_status(got[1][2])
    assert c["rx_freq"] == 146520000 and c["src_addr"] == "K0RET" and s["rssi"] == -97
    print(f"Python decoded C frames: {names}; {describe_config(c)}")
    st = {"cfg_seq_applied": 1, "op_status": 1, "flags": 0, "rssi": -120, "vbat_mv": 12000, "mic_level": 0}
    with open(out, "wb") as fh:
        fh.write(frame(HELLO_ACK, 0, struct.pack("<BHB", 1, 1, 1)) + frame(RTX_STATUS, 1, pack_rtx_status(st)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    pm = sub.add_parser("play-main"); pm.add_argument("port"); pm.add_argument("--ptt", action="store_true")
    ph = sub.add_parser("play-head"); ph.add_argument("port")
    ph.add_argument("--freq", type=float, default=146.52e6); ph.add_argument("--offset", type=float, default=0)
    ph.add_argument("--bw", type=float, choices=[12.5, 25], default=25); ph.add_argument("--sql", type=int, default=3)
    ph.add_argument("--tone", type=float); ph.add_argument("--power", type=int, default=5000)
    ph.add_argument("--allow-tx", action="store_true"); ph.add_argument("--verbose", action="store_true")
    el = sub.add_parser("enter-loader"); el.add_argument("port")
    sub.add_parser("selftest")
    cc = sub.add_parser("crosscheck"); cc.add_argument("inp"); cc.add_argument("out")
    a = ap.parse_args()
    {"play-main": lambda: play_main(a), "play-head": lambda: play_head(a),
     "enter-loader": lambda: enter_loader(a), "selftest": selftest,
     "crosscheck": lambda: crosscheck(a.inp, a.out)}[a.cmd]()


if __name__ == "__main__":
    main()
