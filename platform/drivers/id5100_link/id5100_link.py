#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5"]
# ///
"""ID-5100 head <-> main link (v2, rtx-level split): reference + bench tool.

Each half of the radio can be tested alone:

  play-main PORT   The computer stands in for the MAIN unit. Connect a 3.3 V USB-TTL
                   adapter to the head's J3 UART. Answers HELLO, feeds the head RSSI,
                   squelch, battery and clock, and prints every radio configuration the
                   head's OpenRTX UI sends (so you see tuning, mode and tone changes).
                   Serves settings and a codeplug from --store FILE.json (written back
                   when the head changes them; a small demo codeplug without it).
  play-head PORT   The computer stands in for the HEAD. Talks to the main unit (or the
                   QEMU RX610 model via socket://host:port): tunes it from the command
                   line and prints RSSI / squelch / PTT / battery it reports.
                   Transmit stays disabled unless --allow-tx.
  store PORT ACTION  The computer stands in for the HEAD's storage side: `show` the
                   settings and codeplug the main holds, `dump OUT.json` them, or
                   `load IN.json` (replaces the codeplug, writes the settings).
  enter-loader PORT  Send ENTER_LOADER once: a running head hands over to Icom's
                   resident loader, to be reflashed over the cable.
  selftest         Round-trip tests.
  crosscheck IN OUT  Decode C-written frames from IN, write Python frames to OUT.

PORT is a serial device (/dev/tty.usbserial-*) or socket://host:port.
"""
from __future__ import annotations
import argparse, json, struct, sys, time

PROTO_VERSION = 2
LINK_BAUD = 38400
HELLO, RTX_CONFIG, PLATFORM, SET_TIME, SHUTDOWN, PING = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
SETTINGS_GET, SETTINGS_PUT, CPS_READ, CPS_WRITE = 0x08, 0x09, 0x0A, 0x0B
HELLO_ACK, RTX_STATUS, M17_INFO, TIME, PONG, ENTER_LOADER = 0x81, 0x82, 0x83, 0x84, 0x86, 0x88
SETTINGS, CPS_RECORD, STORE_RESULT, STORE_STATE = 0x89, 0x8A, 0x8B, 0x8C
NAMES = {v: k for k, v in globals().items() if isinstance(v, int) and k.isupper() and k not in ("PROTO_VERSION", "LINK_BAUD")}
CFG_BW, CFG_TX_DISABLE, CFG_PTT_DISABLE, CFG_SCAN = 0x03, 0x04, 0x08, 0x10
CFG_RX_TONE_EN, CFG_TX_TONE_EN, CFG_TONE_EN = 0x20, 0x40, 0x80
ST_SQL_OPEN, ST_PTT, ST_LSF_OK = 0x01, 0x02, 0x04
OPMODES = {0: "NONE", 1: "FM", 2: "DMR", 3: "M17"}
OPSTATUS = {0: "OFF", 1: "RX", 2: "TX"}

# ---- storage (v2): status, state, record kinds and records --------------------------
OK, NOT_FOUND, NOT_INIT, BAD_REQUEST, IO_ERROR, FULL = range(6)
STATUS = {OK: "OK", NOT_FOUND: "NOT_FOUND", NOT_INIT: "NOT_INIT", BAD_REQUEST: "BAD_REQUEST", IO_ERROR: "IO_ERROR", FULL: "FULL"}
STORE_STATES = ["ok", "not-initialised", "unsupported", "failed"]
K_SETTINGS, K_CHANNEL, K_CONTACT, K_BANK, K_INFO = range(5)
CHANNEL_LEN, CONTACT_LEN, BANK_HDR_LEN, BANK_MAX_CH, SETTINGS_LEN = 94, 39, 34, 239, 84
SETTINGS_VERSION, SETTINGS_MAX = 1, 240
CAPS = {K_CHANNEL: 1024, K_CONTACT: 512, K_BANK: 62}          # what the main's EEPROM holds
CTCSS = [670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148, 1188, 1230,
         1273, 1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899,
         1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541]
MODES = {"NONE": 0, "FM": 1, "DMR": 2, "M17": 3}


def _str(b: bytes) -> str:
    return b.split(b"\x00")[0].decode(errors="replace")


def _tone(hz):
    return 0 if hz is None else CTCSS.index(int(round(hz * 10)))


def pack_channel(c: dict) -> bytes:
    """OpenRTX channel_t as its binary codeplug stores it (little-endian, packed, bit-fields from bit 0)."""
    mode = MODES.get(c.get("mode", "FM"), c.get("mode"))
    bw = 1 if c.get("bw", 25) == 25 else 0
    head = struct.pack("<BBIIIBB32s32s", mode, bw | (4 if c.get("rx_only") else 0), c.get("power", 5000), c["rx"],
                       c.get("tx", c["rx"]), 0, 0, c.get("name", "").encode()[:31], c.get("descr", "").encode()[:31])
    geo = bytes.fromhex(c.get("geo", "00" * 9))
    if mode == MODES["FM"]:
        rt, tt = c.get("rx_tone"), c.get("tx_tone")
        info = bytes([(1 if rt else 0) | _tone(rt) << 1, (1 if tt else 0) | _tone(tt) << 1, 0, 0, 0])
    else:
        info = bytes.fromhex(c.get("info", "00" * 5))
    return head + geo + info


def unpack_channel(b: bytes) -> dict:
    mode, flags, power, rx, tx, _, _, name, descr = struct.unpack("<BBIIIBB32s32s", b[:80])
    c = {"name": _str(name), "rx": rx, "tx": tx, "mode": {v: k for k, v in MODES.items()}.get(mode, mode),
         "bw": 25 if flags & 3 == 1 else 12.5, "power": power, "rx_only": bool(flags & 4)}
    if _str(descr):
        c["descr"] = _str(descr)
    if any(b[80:89]):
        c["geo"] = b[80:89].hex()
    if mode == MODES["FM"]:
        c["rx_tone"] = CTCSS[b[89] >> 1] / 10 if b[89] & 1 and b[89] >> 1 < len(CTCSS) else None
        c["tx_tone"] = CTCSS[b[90] >> 1] / 10 if b[90] & 1 and b[90] >> 1 < len(CTCSS) else None
    else:
        c["info"] = b[89:94].hex()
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


SETTINGS_FIELDS = ("brightness", "contrast", "sql_level", "vox_level", "utc_timezone", "gps_enabled", "callsign",
                   "timer_can", "vp_flags", "m17_can_rx", "m17_dest", "show_battery_icon", "gps_set_time", "m17_meta_text")
SETTINGS_FMT = "<BBBBbB10sBBB10sBB53s"


def pack_settings(s: dict) -> bytes:
    """Head settings record: version, settings_t without the reflector, VFO channel."""
    v = [s[k].encode() if isinstance(s[k], str) else int(s[k]) for k in SETTINGS_FIELDS]
    return bytes([SETTINGS_VERSION]) + struct.pack(SETTINGS_FMT, *v) + pack_channel(s["vfo"])


def unpack_settings(b: bytes):
    if len(b) != 1 + SETTINGS_LEN + CHANNEL_LEN or b[0] != SETTINGS_VERSION:
        return None
    s = dict(zip(SETTINGS_FIELDS, struct.unpack(SETTINGS_FMT, b[1:1 + SETTINGS_LEN])))
    for k in ("callsign", "m17_dest", "m17_meta_text"):
        s[k] = _str(s[k])
    for k in ("gps_enabled", "m17_can_rx", "show_battery_icon", "gps_set_time"):
        s[k] = bool(s[k])
    s["vfo"] = unpack_channel(b[1 + SETTINGS_LEN:])
    return s


DEMO_STORE = {
    "state": "ok", "settings": None, "contacts": [{"name": "ALL", "mode": "M17", "info": "ffffffffffff"}],
    "channels": [{"name": "Simplex 2m", "rx": 146520000, "tx": 146520000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Simplex 70cm", "rx": 446000000, "tx": 446000000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Repeater", "rx": 146940000, "tx": 146340000, "mode": "FM", "bw": 25, "power": 5000,
                  "tx_tone": 100.0, "rx_tone": None}],
    "banks": [{"name": "Simplex", "channels": [0, 1]}]}


class Store:
    """What the main unit's EEPROM store does (platform/targets/ID5100_main/store.c), over a JSON file."""
    KEYS = {K_CHANNEL: ("channels", pack_channel, unpack_channel), K_CONTACT: ("contacts", pack_contact, unpack_contact),
            K_BANK: ("banks", pack_bank, unpack_bank)}

    def __init__(self, path=None):
        self.path = path
        d = json.load(open(path)) if path else json.loads(json.dumps(DEMO_STORE))
        self.state = STORE_STATES.index(d.get("state", "ok"))
        s = d.get("settings")
        self.settings = bytes.fromhex(s) if isinstance(s, str) else (pack_settings(s) if s else b"")
        self.recs = {k: [pack(x) for x in d.get(name, [])] for k, (name, pack, _) in self.KEYS.items()}
        self.gen = 1

    def save(self):
        if not self.path:
            return
        s = unpack_settings(self.settings) if self.settings else None
        d = {"state": STORE_STATES[self.state], "settings": s if s or not self.settings else self.settings.hex()}
        for k, (name, _, unpack) in self.KEYS.items():
            d[name] = [unpack(r) for r in self.recs[k]]
        json.dump(d, open(self.path, "w"), indent=1)

    def handle(self, mtype: int, body: bytes):
        """Replies (type, body) to one storage request, None for other messages."""
        if mtype == SETTINGS_GET:
            return SETTINGS, bytes([OK if self.settings else NOT_FOUND, self.state]) + self.settings
        if mtype == SETTINGS_PUT:
            st = BAD_REQUEST if not 0 < len(body) <= SETTINGS_MAX else (OK if self.state == 0 else NOT_INIT)
            if st != BAD_REQUEST:
                self.settings = bytes(body)
                self.save()
            return STORE_RESULT, struct.pack("<BBH", st, K_SETTINGS, 0)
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
    store = Store(args.store)
    print(f"playing MAIN on {args.port} @ {LINK_BAUD}; Ctrl-C to stop")
    while True:
        for mtype, _, body in rx.feed(port.read(512)):
            reply = store.handle(mtype, body)
            if reply:
                port.write(frame(reply[0], seq, reply[1])); seq += 1
                st = reply[1][0]
                print(f"{NAMES[mtype]} {body[:3].hex() if mtype in (CPS_READ, CPS_WRITE) else ''} -> {STATUS.get(st, st)}")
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
        now = time.monotonic()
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

    def settings(self):
        b = self.ask(SETTINGS_GET, b"", SETTINGS)
        return b[0], b[1], b[2:]

    def read(self, kind, index):
        b = self.ask(CPS_READ, struct.pack("<BH", kind, index), CPS_RECORD, kind, index)
        return b[0], b[4:]

    def write(self, kind, index, rec):
        return self.ask(CPS_WRITE, struct.pack("<BH", kind, index) + rec, STORE_RESULT, kind, index)[0]

    def dump(self) -> dict:
        st, state, raw = self.settings()
        s = unpack_settings(raw) if st == OK else None
        _, info = self.read(K_INFO, 0)
        counts = struct.unpack("<7H", info)
        d = {"state": STORE_STATES[state] if state < 4 else state, "settings": s if s or st != OK else raw.hex()}
        for k, (name, _, unpack) in Store.KEYS.items():
            d[name] = []
            for i in range(counts[k - 1]):
                st, rec = self.read(k, i)
                if st != OK:
                    raise IOError(f"{name}[{i}]: {STATUS.get(st, st)}")
                d[name].append(unpack(rec))
        return d

    def load(self, d: dict):
        s = d.get("settings")
        if s:
            raw = bytes.fromhex(s) if isinstance(s, str) else pack_settings(s)
            st = self.ask(SETTINGS_PUT, raw, STORE_RESULT, K_SETTINGS, 0)[0]
            print(f"settings: {STATUS.get(st, st)}")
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
        print(f"storage {d['state']}; settings: {json.dumps(d['settings'])}")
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
        assert norm(unpack_channel(rec)) == norm(ch), ch
    assert pack_channel(DEMO_STORE["channels"][2])[89:91] == bytes([0, 1 | 12 << 1])     # TX tone 100.0 = index 12
    sett = {"brightness": 37, "contrast": 0x87, "sql_level": 4, "vox_level": 0, "utc_timezone": -12, "gps_enabled": True,
            "callsign": "K0RET", "timer_can": 6, "vp_flags": 0x10, "m17_can_rx": False, "m17_dest": "", "show_battery_icon": False,
            "gps_set_time": True, "m17_meta_text": "OpenRTX", "vfo": DEMO_STORE["channels"][0]}
    raw = pack_settings(sett); assert len(raw) == 179 and raw[1] == 37
    u = unpack_settings(raw); u["vfo"] = norm(u["vfo"]); assert u == sett
    st = Store()
    assert st.handle(SETTINGS_GET, b"")[1][:2] == bytes([NOT_FOUND, 0])
    assert st.handle(SETTINGS_PUT, raw)[1][0] == OK and st.handle(SETTINGS_GET, b"")[1][2:] == raw
    assert unpack_bank(st.handle(CPS_READ, struct.pack("<BH", K_BANK, 0))[1][4:]) == DEMO_STORE["banks"][0]
    assert st.handle(CPS_READ, struct.pack("<BH", K_CHANNEL, 3))[1][0] == NOT_FOUND
    assert st.handle(CPS_WRITE, struct.pack("<BH", K_CHANNEL, 3) + pack_channel(sett["vfo"]))[1][0] == OK
    assert st.handle(CPS_WRITE, struct.pack("<BH", K_CHANNEL, 5) + pack_channel(sett["vfo"]))[1][0] == BAD_REQUEST
    assert struct.unpack("<7H", st.handle(CPS_READ, struct.pack("<BH", K_INFO, 0))[1][4:])[:3] == (4, 1, 1)
    print("ALL PYTHON TESTS PASS")


def crosscheck(inp, out):
    with open(inp, "rb") as fh:
        got = list(Rx().feed(fh.read()))
    names = [NAMES[t] for t, _, _ in got]
    assert names == ["RTX_CONFIG", "RTX_STATUS", "PING", "CPS_READ", "STORE_STATE"], names
    c = unpack_rtx_config(got[0][2]); s = unpack_rtx_status(got[1][2])
    assert c["rx_freq"] == 146520000 and c["src_addr"] == "K0RET" and s["rssi"] == -97
    assert got[3][2] == struct.pack("<BH", K_BANK, 0x1234) and got[4][2] == struct.pack("<BH", 1, 0xBEEF)
    print(f"Python decoded C frames: {names}; {describe_config(c)}")
    st = {"cfg_seq_applied": 1, "op_status": 1, "flags": 0, "rssi": -120, "vbat_mv": 12000, "mic_level": 0}
    rec = struct.pack("<BBH", OK, K_BANK, 0x1234) + pack_bank({"name": "Simplex", "channels": [2, 0, 1]})
    with open(out, "wb") as fh:
        fh.write(frame(HELLO_ACK, 0, struct.pack("<BHB", PROTO_VERSION, 1, 1)) + frame(CPS_RECORD, 1, rec)
                 + frame(RTX_STATUS, 2, pack_rtx_status(st)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    pm = sub.add_parser("play-main"); pm.add_argument("port"); pm.add_argument("--ptt", action="store_true")
    pm.add_argument("--store", help="settings + codeplug JSON (see `store dump`); demo codeplug if omitted")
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
