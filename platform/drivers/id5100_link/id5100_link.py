#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5"]
# ///
"""ID-5100 head <-> main link (v3, rtx-level split): reference + bench tool.

Each half of the radio can be tested alone:

  play-main PORT   The computer stands in for the MAIN unit. Connect a 3.3 V USB-TTL
                   adapter to the head's J3 UART. Answers HELLO, feeds the head RSSI,
                   squelch, battery and clock, and prints every radio configuration the
                   head's OpenRTX UI sends (so you see tuning, mode and tone changes).
                   Serves the head's NVM area (settings and VFO) and a codeplug from
                   --store FILE.json (written back when the head changes them; a small
                   demo codeplug without it).
                   --stats prints the head's UI timing (DEBUG_STATS) every second;
                   --tap X,Y injects touches (head debug builds, -Did5100_debug=true).
  play-head PORT   The computer stands in for the HEAD. Talks to the main unit (or the
                   QEMU RX610 model via socket://host:port): tunes it from the command
                   line and prints RSSI / squelch / PTT / battery it reports.
                   Transmit stays disabled unless --allow-tx.
  store PORT ACTION  The computer stands in for the HEAD's storage side: `show` the
                   settings, VFO and codeplug the main holds, `dump OUT.json` them, or
                   `load IN.json` (replaces the codeplug, writes the NVM area).
  enter-loader PORT  Send ENTER_LOADER once: a running head hands over to Icom's
                   resident loader, to be reflashed over the cable.
  selftest         Round-trip tests.
  crosscheck IN OUT  Decode C-written frames from IN, write Python frames to OUT.

PORT is a serial device (/dev/tty.usbserial-*) or socket://host:port.
"""
from __future__ import annotations
import argparse, json, struct, sys, time

PROTO_VERSION = 3
LINK_BAUD = 38400
HELLO, RTX_CONFIG, PLATFORM, SET_TIME, SHUTDOWN, PING = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
CPS_READ, CPS_WRITE, NVM_READ, NVM_WRITE, DEBUG_STATS = 0x0A, 0x0B, 0x0C, 0x0D, 0x0E
HELLO_ACK, RTX_STATUS, M17_INFO, TIME, POWER_OFF, PONG, ENTER_LOADER = 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x88
CPS_RECORD, STORE_RESULT, STORE_STATE, NVM_DATA, DEBUG_TAP = 0x8A, 0x8B, 0x8C, 0x8D, 0x8E
NAMES = {v: k for k, v in globals().items() if isinstance(v, int) and k.isupper() and k not in ("PROTO_VERSION", "LINK_BAUD")}
CFG_BW, CFG_TX_DISABLE, CFG_PTT_DISABLE, CFG_SCAN = 0x03, 0x04, 0x08, 0x10
CFG_RX_TONE_EN, CFG_TX_TONE_EN, CFG_TONE_EN = 0x20, 0x40, 0x80
ST_SQL_OPEN, ST_PTT, ST_LSF_OK = 0x01, 0x02, 0x04
OPMODES = {0: "NONE", 1: "FM", 2: "DMR", 3: "M17"}
OPSTATUS = {0: "OFF", 1: "RX", 2: "TX"}

# ---- storage (v3): status, state, record kinds and records --------------------------
OK, NOT_FOUND, NOT_INIT, BAD_REQUEST, IO_ERROR, FULL = range(6)
STATUS = {OK: "OK", NOT_FOUND: "NOT_FOUND", NOT_INIT: "NOT_INIT", BAD_REQUEST: "BAD_REQUEST", IO_ERROR: "IO_ERROR", FULL: "FULL"}
STORE_STATES = ["ok", "not-initialised", "unsupported", "failed"]
K_NVM, K_CHANNEL, K_CONTACT, K_BANK, K_INFO = range(5)
CHANNEL_LEN, CONTACT_LEN, BANK_HDR_LEN, BANK_MAX_CH = 158, 39, 34, 239
NVM_SIZE = 512                                                 # the head's NVM area
CAPS = {K_CHANNEL: 1024, K_CONTACT: 256, K_BANK: 42}          # what the main's EEPROM holds
CTCSS = [670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148, 1188, 1230,
         1273, 1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899,
         1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541]
MODES = {"NONE": 0, "FM": 1, "DMR": 2, "M17": 3}


def _str(b: bytes) -> str:
    return b.split(b"\x00")[0].decode(errors="replace")


def _tone(hz):
    return 0 if hz is None else CTCSS.index(int(round(hz * 10)))


def pack_channel(c: dict) -> bytes:
    """OpenRTX channel_t (codeplug v0.2) as its binary codeplug stores it (little-endian, packed, bit-fields
    from bit 0): squelch, M17 destination and meta text included."""
    mode = MODES.get(c.get("mode", "FM"), c.get("mode"))
    bw = 1 if c.get("bw", 25) == 25 else 0
    flags = bw | (4 if c.get("rx_only") else 0) | (c.get("can", 0) & 0x0F) << 3
    head = struct.pack("<BBIIIBB32s32s", mode, flags, c.get("power", 5000), c["rx"],
                       c.get("tx", c["rx"]), 0, 0, c.get("name", "").encode()[:31], c.get("descr", "").encode()[:31])
    geo = bytes.fromhex(c.get("geo", "00" * 9))
    if mode == MODES["FM"]:
        rt, tt = c.get("rx_tone"), c.get("tx_tone")
        info = bytes([(1 if rt else 0) | _tone(rt) << 1, (1 if tt else 0) | _tone(tt) << 1, 0, 0, 0])
    else:
        info = bytes.fromhex(c.get("info", "00" * 5))
    tail = struct.pack("<10s53sB", c.get("m17_dest", "").encode()[:9], c.get("meta", "").encode()[:52], c.get("sql", 3))
    return head + geo + info + tail


def unpack_channel(b: bytes) -> dict:
    mode, flags, power, rx, tx, _, _, name, descr = struct.unpack("<BBIIIBB32s32s", b[:80])
    c = {"name": _str(name), "rx": rx, "tx": tx, "mode": {v: k for k, v in MODES.items()}.get(mode, mode),
         "bw": 25 if flags & 3 == 1 else 12.5, "power": power, "rx_only": bool(flags & 4)}
    if (flags >> 3) & 0x0F:
        c["can"] = (flags >> 3) & 0x0F
    if _str(descr):
        c["descr"] = _str(descr)
    if any(b[80:89]):
        c["geo"] = b[80:89].hex()
    if mode == MODES["FM"]:
        c["rx_tone"] = CTCSS[b[89] >> 1] / 10 if b[89] & 1 and b[89] >> 1 < len(CTCSS) else None
        c["tx_tone"] = CTCSS[b[90] >> 1] / 10 if b[90] & 1 and b[90] >> 1 < len(CTCSS) else None
    else:
        c["info"] = b[89:94].hex()
    dest, meta, sql = struct.unpack("<10s53sB", b[94:158])
    if _str(dest):
        c["m17_dest"] = _str(dest)
    if _str(meta):
        c["meta"] = _str(meta)
    c["sql"] = sql
    return c


def pack_contact(c: dict) -> bytes:
    return struct.pack("<32sB", c["name"].encode()[:31], MODES.get(c.get("mode", "M17"), c.get("mode"))) + bytes.fromhex(c.get("info", "00" * 6))


def unpack_contact(b: bytes) -> dict:
    return {"name": _str(b[:32]), "mode": {v: k for k, v in MODES.items()}.get(b[32], b[32]), "info": b[33:39].hex()}


def pack_bank(k: dict) -> bytes:
    return struct.pack("<32sH", k["name"].encode()[:31], len(k["channels"])) + b"".join(struct.pack("<H", c) for c in k["channels"])


def unpack_bank(b: bytes) -> dict:
    n = struct.unpack("<H", b[32:34])[0]
    return {"name": _str(b[:32]), "channels": list(struct.unpack(f"<{n}H", b[34:34 + 2 * n]))}


# ---- the head's NVM area: master's settings.c and vfo.c, as the head lays them out ----
NVM_VFO, NVM_SETTINGS_A, NVM_SETTINGS_B = 0x000, 0x100, 0x180  # partitions (store_ID5100_head.c)
SETTINGS_MAGIC = 0x584E504F                                    # "OPNX"
CPS_VERSION = 0x0002                                           # codeplug v0.2: the VFO record's version
SETTINGS_BITS = (("display_timer", 4), ("vp_level", 3), ("vp_phonetic", 1), ("macro_latch", 1), ("gps_enabled", 1),
                 ("gps_set_time", 1), ("m17_can_rx", 1), ("show_battery_icon", 1), ("high_contrast", 1),
                 ("crisp_text", 1), ("m17_refl_enabled", 1))


def crc_ccitt(data: bytes) -> int:
    """OpenRTX's crc_ccitt() (core/crc.c): poly 0x1021, init 0."""
    crc = 0
    for b in data:
        x = ((crc >> 8) ^ b) & 0xFF
        x ^= x >> 4
        crc = ((crc << 8) ^ (x << 12) ^ (x << 5) ^ x) & 0xFFFF
    return crc


def crc_onewire(data: bytes) -> int:
    """OpenRTX's crc_oneWire() (core/crc.c): poly 0x31, init 0xFF, MSB first."""
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x31) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def unpack_settings(b: bytes) -> dict:
    """OpenRTX's struct settings (core/settings.h), as many fields as b holds."""
    s = dict(zip(("brightness", "contrast", "vox_level", "utc_timezone"), struct.unpack("<BBBb", b[:4])))
    s["callsign"] = _str(b[4:16])
    bits, shift = struct.unpack("<I", b[16:20])[0], 0
    for name, width in SETTINGS_BITS:
        v = (bits >> shift) & ((1 << width) - 1)
        s[name] = bool(v) if width == 1 else v
        shift += width
    if len(b) >= 61:                                           # CONFIG_M17_REFLECTOR builds
        s["m17_refl_host"], s["m17_refl_module"] = _str(b[20:60]), chr(b[60])
    return s


def nvm_settings(nvm: bytes):
    """The settings settings.c would load from the NVM area: the newer valid copy, or None."""
    best = None
    for off in (NVM_SETTINGS_A, NVM_SETTINGS_B):
        magic, length, counter, crc = struct.unpack("<IHHH", nvm[off:off + 10])
        if magic != SETTINGS_MAGIC or not 20 <= length <= 0x80 - 10:
            continue
        hdr = nvm[off:off + 8] + b"\0\0" + nvm[off + 10:off + 10 + length]
        if crc not in (crc_ccitt(hdr), crc_ccitt(hdr[:length])):  # as readAndCheckStore(): whole store, or the old CRC
            continue
        if best is None or counter > best[0]:
            best = (counter, nvm[off + 10:off + 10 + length])
    return unpack_settings(best[1]) if best else None


def nvm_vfo(nvm: bytes):
    """The VFO vfo.c would load from the NVM area (16-byte slices, each after its CRC-8), or None."""
    data = bytearray()
    for i in range(10):                                        # 2 + 158 bytes in 16-byte slices
        sl = nvm[NVM_VFO + 17 * i:NVM_VFO + 17 * (i + 1)]
        if crc_onewire(sl[1:]) != sl[0]:
            return None
        data += sl[1:]
    if struct.unpack("<H", data[:2])[0] != CPS_VERSION:
        return None
    return unpack_channel(bytes(data[2:160]))


def describe_nvm(nvm: bytes) -> dict:
    return {"settings": nvm_settings(nvm), "vfo": nvm_vfo(nvm)}


DEMO_STORE = {
    "state": "ok", "nvm": None, "contacts": [{"name": "ALL", "mode": "M17", "info": "ffffffffffff"}],
    "channels": [{"name": "Simplex 2m", "rx": 146520000, "tx": 146520000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Simplex 70cm", "rx": 446000000, "tx": 446000000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Repeater", "rx": 146940000, "tx": 146340000, "mode": "FM", "bw": 25, "power": 5000,
                  "tx_tone": 100.0, "rx_tone": None, "sql": 5},
                 {"name": "M17 MEM", "rx": 441112500, "tx": 441112500, "mode": "M17", "bw": 12.5, "power": 5000,
                  "m17_dest": "M17-MEM C", "meta": "OpenRTX ID-5100", "sql": 3}],
    "banks": [{"name": "Simplex", "channels": [0, 1]}]}


class Store:
    """What the main unit's EEPROM store does (platform/targets/ID5100_main/store.c), over a JSON file."""
    KEYS = {K_CHANNEL: ("channels", pack_channel, unpack_channel), K_CONTACT: ("contacts", pack_contact, unpack_contact),
            K_BANK: ("banks", pack_bank, unpack_bank)}

    def __init__(self, path=None):
        self.path = path
        d = json.load(open(path)) if path else json.loads(json.dumps(DEMO_STORE))
        self.state = STORE_STATES.index(d.get("state", "ok"))
        self.nvm = bytearray(bytes.fromhex(d["nvm"]) if d.get("nvm") else b"\xff" * NVM_SIZE)
        self.nvm_written = bool(d.get("nvm"))
        self.recs = {k: [pack(x) for x in d.get(name, [])] for k, (name, pack, _) in self.KEYS.items()}
        self.gen = 1

    def save(self):
        if not self.path:
            return
        d = {"state": STORE_STATES[self.state], "nvm": self.nvm.hex() if self.nvm_written else None,
             "decoded": describe_nvm(bytes(self.nvm)) if self.nvm_written else None}
        for k, (name, _, unpack) in self.KEYS.items():
            d[name] = [unpack(r) for r in self.recs[k]]
        json.dump(d, open(self.path, "w"), indent=1)

    def handle(self, mtype: int, body: bytes):
        """Replies (type, body) to one storage request, None for other messages."""
        if mtype in (NVM_READ, NVM_WRITE):
            off, n = struct.unpack("<HH", body[:4]) if len(body) >= 4 else (0, 0)
            ok = 0 < n and off + n <= NVM_SIZE and len(body) in (4, 4 + n)
            if mtype == NVM_READ:
                st = (OK if self.nvm_written else NOT_FOUND) if ok else BAD_REQUEST
                return NVM_DATA, struct.pack("<BBH", st, self.state, off) + (bytes(self.nvm[off:off + n]) if ok else b"")
            st = BAD_REQUEST if not ok or len(body) != 4 + n else (OK if self.state == 0 else NOT_INIT)
            if st != BAD_REQUEST:
                self.nvm[off:off + n] = body[4:]
                self.nvm_written = True
                self.save()
            return STORE_RESULT, struct.pack("<BBH", st, K_NVM, off)
        if mtype not in (CPS_READ, CPS_WRITE) or len(body) < 3:
            return None
        kind, index = struct.unpack("<BH", body[:3])
        rec = bytes(body[3:])
        counts = [len(self.recs[k]) if self.state == 0 else 0 for k in (K_CHANNEL, K_CONTACT, K_BANK)]
        if mtype == CPS_READ:
            if kind == K_INFO:
                data = struct.pack("<7H", *counts, CAPS[K_CHANNEL], CAPS[K_CONTACT], CAPS[K_BANK], BANK_MAX_CH)
                return CPS_RECORD, struct.pack("<BBH", OK, kind, index) + data
            if kind not in self.KEYS:
                st, data = BAD_REQUEST, b""
            elif index >= counts[kind - 1]:
                st, data = (NOT_FOUND if self.state == 0 else NOT_INIT), b""
            else:
                st, data = OK, self.recs[kind][index]
            return CPS_RECORD, struct.pack("<BBH", st, kind, index) + data
        st = self.write(kind, index, rec)
        if st == OK:
            self.gen = (self.gen + 1) & 0xFFFF
            self.save()
        return STORE_RESULT, struct.pack("<BBH", st, kind, index)

    def write(self, kind, index, rec):
        if self.state != 0:
            return NOT_INIT
        if kind == K_INFO:
            if len(rec) != 6:
                return BAD_REQUEST
            new = struct.unpack("<3H", rec)
            if any(n > len(self.recs[k]) for n, k in zip(new, (K_CHANNEL, K_CONTACT, K_BANK))):
                return BAD_REQUEST
            for n, k in zip(new, (K_CHANNEL, K_CONTACT, K_BANK)):
                del self.recs[k][n:]
            return OK
        if kind not in self.KEYS:
            return BAD_REQUEST
        size = {K_CHANNEL: CHANNEL_LEN, K_CONTACT: CONTACT_LEN}.get(kind)
        if kind == K_BANK and len(rec) >= BANK_HDR_LEN:
            n = struct.unpack("<H", rec[32:34])[0]
            size = BANK_HDR_LEN + 2 * n if n <= BANK_MAX_CH else -1
        if len(rec) != size:
            return BAD_REQUEST
        recs = self.recs[kind]
        if index > len(recs):
            return BAD_REQUEST
        if index >= CAPS[kind]:
            return FULL
        if index == len(recs):
            recs.append(rec)
        else:
            recs[index] = rec
        return OK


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


UI_STAGES = ("input", "sync", "paint", "flush")


def unpack_debug_stats(b: bytes) -> dict:
    """DEBUG_STATS body: the head's UI loop timing over the last window (times in us)."""
    d = dict(zip(("core_hz", "window_ms", "window_cyc", "loops", "loop_max"), struct.unpack_from("<IHIHI", b)))
    o = 16
    for st in UI_STAGES:
        d[st] = dict(zip(("n", "avg", "max"), struct.unpack_from("<HII", b, o)))
        o += 10
    d.update(zip(("rows", "busy", "events", "event_max", "event_last", "tap"), struct.unpack_from("<HIHIII", b, o)))
    d["flash_acr"] = b[o + 20]
    return d


def describe_debug_stats(d: dict) -> str:
    ms = lambda us: f"{us / 1000:.1f}"
    win = max(d["window_ms"], 1)
    cpu = 100 * d["window_cyc"] / (win * d["core_hz"] / 1000)
    stages = " ".join(f"{st} {d[st]['n']}x {ms(d[st]['avg'])}/{ms(d[st]['max'])}" for st in UI_STAGES)
    tap = f" tap {ms(d['tap'])}" if d["tap"] else ""
    return (f"STATS {d['core_hz'] / 1e6:.4f} MHz ws {d['flash_acr'] & 7} | {d['loops']} loops/{win} ms, longest {ms(d['loop_max'])} | "
            f"busy {100 * d['busy'] / 1000 / win:.0f}% cycles {cpu:.0f}% | {stages} ms (avg/max), {d['rows']} rows | "
            f"event>screen {d['events']}x last {ms(d['event_last'])} max {ms(d['event_max'])}{tap} ms")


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
    taps = [tuple(int(v) for v in t.split(",")) for t in args.tap or []]
    t_tap, n_tap = time.monotonic() + args.tap_every, 0
    store = Store(args.store)
    print(f"playing MAIN on {args.port} @ {LINK_BAUD}; Ctrl-C to stop")
    while True:
        for mtype, _, body in rx.feed(port.read(512)):
            reply = store.handle(mtype, body)
            if reply:
                port.write(frame(reply[0], seq, reply[1])); seq += 1
                st = reply[1][0]
                print(f"{NAMES[mtype]} {body[:4].hex()} -> {STATUS.get(st, st)}")
            elif mtype == HELLO:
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
            elif mtype == DEBUG_STATS and args.stats:
                print(describe_debug_stats(unpack_debug_stats(body)), flush=True)
        now = time.monotonic()
        if taps and now >= t_tap:
            x, y = taps[n_tap % len(taps)]
            t_tap, n_tap = now + args.tap_every, n_tap + 1
            port.write(frame(DEBUG_TAP, seq, struct.pack("<HHH", x, y, args.tap_hold))); seq += 1
            print(f"DEBUG_TAP ({x}, {y}) for {args.tap_hold} ms", flush=True)
        if now - t_status >= 0.1:
            t_status, rssi = now, (rssi + 2 if rssi < -50 else -130)
            flags = (ST_SQL_OPEN if rssi > -110 else 0) | (ST_PTT if args.ptt else 0)
            st = {"cfg_seq_applied": applied, "op_status": 2 if args.ptt else 1, "flags": flags, "rssi": rssi, "vbat_mv": 13800, "mic_level": 0}
            port.write(frame(RTX_STATUS, seq, pack_rtx_status(st))); seq += 1
        if now - t_time >= 1.0:
            t_time = now; port.write(frame(TIME, seq, pack_datetime(time.localtime()))); seq += 1
            port.write(frame(STORE_STATE, seq, struct.pack("<BH", store.state, store.gen))); seq += 1


class Requester:
    """Storage requests to a main unit, one at a time, with retries."""
    def __init__(self, port):
        self.port, self.rx, self.seq = open_port(port), Rx(), 0

    def ask(self, mtype, body, want, kind=None, index=None, tries=4, timeout=1.0):
        for _ in range(tries):
            self.port.write(frame(mtype, self.seq, body)); self.seq += 1
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                for t, _, b in self.rx.feed(self.port.read(512)):
                    if t == want and (kind is None or struct.unpack("<BH", b[1:4]) == (kind, index)):
                        return b
        raise TimeoutError(f"no {NAMES[want]} for {NAMES[mtype]}")

    def nvm(self):
        """The head's NVM area: status, storage state, bytes."""
        data, st, state = bytearray(), OK, 0
        for off in range(0, NVM_SIZE, 256):
            b = self.ask(NVM_READ, struct.pack("<HH", off, 256), NVM_DATA)
            st, state = b[0], b[1]
            data += b[4:]
        return st, state, bytes(data)

    def read(self, kind, index):
        b = self.ask(CPS_READ, struct.pack("<BH", kind, index), CPS_RECORD, kind, index)
        return b[0], b[4:]

    def write(self, kind, index, rec):
        return self.ask(CPS_WRITE, struct.pack("<BH", kind, index) + rec, STORE_RESULT, kind, index)[0]

    def dump(self) -> dict:
        st, state, raw = self.nvm()
        _, info = self.read(K_INFO, 0)
        counts = struct.unpack("<7H", info)
        d = {"state": STORE_STATES[state] if state < 4 else state, "nvm": raw.hex() if st == OK else None,
             "decoded": describe_nvm(raw) if st == OK else None}
        for k, (name, _, unpack) in Store.KEYS.items():
            d[name] = []
            for i in range(counts[k - 1]):
                st, rec = self.read(k, i)
                if st != OK:
                    raise IOError(f"{name}[{i}]: {STATUS.get(st, st)}")
                d[name].append(unpack(rec))
        return d

    def load(self, d: dict):
        if d.get("nvm"):
            raw = bytes.fromhex(d["nvm"])
            for off in range(0, NVM_SIZE, 256):
                st = self.ask(NVM_WRITE, struct.pack("<HH", off, 256) + raw[off:off + 256], STORE_RESULT, K_NVM, off)[0]
                print(f"NVM area 0x{off:03x}: {STATUS.get(st, st)}")
        st = self.write(K_INFO, 0, struct.pack("<3H", 0, 0, 0))
        if st != OK:
            raise IOError(f"clearing the codeplug: {STATUS.get(st, st)}")
        for k, (name, pack, _) in Store.KEYS.items():
            for i, r in enumerate(d.get(name, [])):
                st = self.write(k, i, pack(r))
                if st != OK:
                    raise IOError(f"{name}[{i}]: {STATUS.get(st, st)}")
            print(f"{name}: {len(d.get(name, []))} written")


def store_cmd(args):
    r = Requester(args.port)
    if args.action == "show":
        d = r.dump()
        print(f"storage {d['state']}; settings and VFO: {json.dumps(d['decoded'])}")
        for name in ("channels", "contacts", "banks"):
            print(f"{name} ({len(d[name])}):")
            for i, x in enumerate(d[name]):
                print(f"  {i:4} {json.dumps(x)}")
    elif args.action == "dump":
        json.dump(r.dump(), open(args.file, "w"), indent=1)
        print(f"wrote {args.file}")
    elif args.action == "load":
        r.load(json.load(open(args.file)))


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
    norm = lambda d: {k: v for k, v in d.items() if v not in (None, False)}
    for ch in DEMO_STORE["channels"]:
        rec = pack_channel(ch); assert len(rec) == CHANNEL_LEN
        assert norm(unpack_channel(rec)) == norm({"sql": 3, **ch, **({"info": "00" * 5} if ch["mode"] == "M17" else {})}), ch
    assert pack_channel(DEMO_STORE["channels"][2])[89:91] == bytes([0, 1 | 12 << 1])     # TX tone 100.0 = index 12
    m17 = pack_channel(DEMO_STORE["channels"][3])
    assert m17[94:104] == b"M17-MEM C\0" and m17[104:119] == b"OpenRTX ID-5100" and m17[157] == 3
    # The head's NVM area as settings.c and vfo.c write it: a settings copy in B, the VFO in slices
    assert crc_onewire(b"\xbe\xef") == 0x92 and crc_ccitt(b"123456789") == 0x31C3
    nvm = bytearray(b"\xff" * NVM_SIZE)
    sett = struct.pack("<BBBb12sI", 37, 0x87, 0, -12, b"K0RET", 6 | 5 << 4 | 1 << 9 | 1 << 13 | 1 << 14)
    hdr = struct.pack("<IHHH", SETTINGS_MAGIC, len(sett), 4, 0) + sett
    nvm[NVM_SETTINGS_B:NVM_SETTINGS_B + len(hdr)] = hdr[:8] + struct.pack("<H", crc_ccitt(hdr)) + sett
    vfo = struct.pack("<H", CPS_VERSION) + pack_channel(DEMO_STORE["channels"][3])
    for i in range(10):
        sl = vfo[16 * i:16 * (i + 1)]
        nvm[17 * i:17 * (i + 1)] = bytes([crc_onewire(sl)]) + sl
    d = describe_nvm(bytes(nvm))
    assert d["settings"]["brightness"] == 37 and d["settings"]["utc_timezone"] == -12 and d["settings"]["callsign"] == "K0RET"
    assert d["settings"]["display_timer"] == 6 and d["settings"]["vp_level"] == 5 and d["settings"]["gps_enabled"]
    assert d["settings"]["high_contrast"] and d["settings"]["crisp_text"] and not d["settings"]["gps_set_time"]
    assert norm(d["vfo"]) == norm(dict(DEMO_STORE["channels"][3], info="0000000000"))
    nvm[5] ^= 1
    assert describe_nvm(bytes(nvm))["vfo"] is None
    st = Store()
    assert st.handle(NVM_READ, struct.pack("<HH", 0, 4))[1] == bytes([NOT_FOUND, 0, 0, 0]) + b"\xff" * 4
    assert st.handle(NVM_WRITE, struct.pack("<HH", 0x100, 3) + b"OPN")[1] == struct.pack("<BBH", OK, K_NVM, 0x100)
    assert st.handle(NVM_READ, struct.pack("<HH", 0xFF, 4))[1] == bytes([OK, 0, 0xFF, 0]) + b"\xffOPN"
    assert st.handle(NVM_READ, struct.pack("<HH", 0x1FF, 2))[1][0] == BAD_REQUEST
    assert unpack_bank(st.handle(CPS_READ, struct.pack("<BH", K_BANK, 0))[1][4:]) == DEMO_STORE["banks"][0]
    assert st.handle(CPS_READ, struct.pack("<BH", K_CHANNEL, 4))[1][0] == NOT_FOUND
    assert st.handle(CPS_WRITE, struct.pack("<BH", K_CHANNEL, 4) + m17)[1][0] == OK
    assert st.handle(CPS_WRITE, struct.pack("<BH", K_CHANNEL, 6) + m17)[1][0] == BAD_REQUEST
    assert st.handle(CPS_WRITE, struct.pack("<BH", K_CHANNEL, 5) + m17[:94])[1][0] == BAD_REQUEST      # a v2 record
    assert struct.unpack("<7H", st.handle(CPS_READ, struct.pack("<BH", K_INFO, 0))[1][4:])[:3] == (5, 1, 1)
    print("ALL PYTHON TESTS PASS")


def crosscheck(inp, out):
    with open(inp, "rb") as fh:
        got = list(Rx().feed(fh.read()))
    names = [NAMES[t] for t, _, _ in got]
    assert names == ["RTX_CONFIG", "RTX_STATUS", "PING", "CPS_READ", "STORE_STATE", "NVM_READ"], names
    c = unpack_rtx_config(got[0][2]); s = unpack_rtx_status(got[1][2])
    assert c["rx_freq"] == 146520000 and c["src_addr"] == "K0RET" and s["rssi"] == -97
    assert got[3][2] == struct.pack("<BH", K_BANK, 0x1234) and got[4][2] == struct.pack("<BH", 1, 0xBEEF)
    assert got[5][2] == struct.pack("<HH", 0x100, 0x80)
    print(f"Python decoded C frames: {names}; {describe_config(c)}")
    st = {"cfg_seq_applied": 1, "op_status": 1, "flags": 0, "rssi": -120, "vbat_mv": 12000, "mic_level": 0}
    rec = struct.pack("<BBH", OK, K_BANK, 0x1234) + pack_bank({"name": "Simplex", "channels": [2, 0, 1]})
    with open(out, "wb") as fh:
        fh.write(frame(HELLO_ACK, 0, struct.pack("<BHB", PROTO_VERSION, 1, 1)) + frame(CPS_RECORD, 1, rec)
                 + frame(NVM_DATA, 2, struct.pack("<BBH", OK, 1, 0x1FD) + b"OPN") + frame(RTX_STATUS, 3, pack_rtx_status(st)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    pm = sub.add_parser("play-main"); pm.add_argument("port"); pm.add_argument("--ptt", action="store_true")
    pm.add_argument("--store", help="NVM area + codeplug JSON (see `store dump`); demo codeplug if omitted")
    pm.add_argument("--stats", action="store_true", help="print the head's DEBUG_STATS (UI timing) every second")
    pm.add_argument("--tap", action="append", metavar="X,Y",
                    help="inject a touch at X,Y (head debug builds); repeat to cycle through several")
    pm.add_argument("--tap-every", type=float, default=2.0, metavar="S", help="seconds between injected taps (2)")
    pm.add_argument("--tap-hold", type=int, default=80, metavar="MS", help="how long an injected tap is held (80 ms)")
    so = sub.add_parser("store"); so.add_argument("port"); so.add_argument("action", choices=["show", "dump", "load"])
    so.add_argument("file", nargs="?")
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
     "enter-loader": lambda: enter_loader(a), "store": lambda: store_cmd(a), "selftest": selftest,
     "crosscheck": lambda: crosscheck(a.inp, a.out)}[a.cmd]()


if __name__ == "__main__":
    main()
