#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5", "protobuf==7.37.0", "grpcio-tools==1.86.1"]
# ///
"""ID-5100 head <-> main link over core/peer: reference and bench tool.

The link is an rtxlink line (frames: SOH, port, length, payload, CRC) carrying
core/peer's protobuf messages (openrtx/src/core/peer/peer.proto). Each half of
the radio can be tested alone:

  play-main PORT   The computer stands in for the MAIN unit, the radio. Connect a
                   3.3 V USB-TTL adapter to the head's J3 UART. Answers the head's
                   hello, sends it the state, applies and echoes every change the
                   head proposes (and prints it), feeds it RSSI, squelch, battery
                   and clock, and serves its settings area and a codeplug from
                   --store FILE.json (a small demo codeplug without it).
                   --stats prints the head's UI timing every second; --tap X,Y
                   injects touches (head debug builds, -Did5100_debug=true).
  play-head PORT   The computer stands in for the HEAD, a UI. Talks to the main
                   unit (or the QEMU RX610 model via socket://host:port): proposes
                   a channel from the command line and prints what the main
                   reports. Transmit stays disabled unless --allow-tx.
  store PORT ACTION  The computer reads or writes the main's storage as a head
                   would: `show`, `dump OUT.json`, or `load IN.json`.
  enter-loader PORT  Send the loader port's frame once: a running head hands over
                   to Icom's resident loader, to be reflashed over the cable.
  selftest         Round-trip tests.

PORT is a serial device (/dev/tty.usbserial-*) or socket://host:port.
"""
from __future__ import annotations
import argparse, hashlib, importlib, json, os, struct, sys, tempfile, time

LINK_BAUD = 38400
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROTO = os.path.join(ROOT, "openrtx", "src", "core", "peer", "peer.proto")

# rtxlink framing (core/rtxlink/FrameCodec.hpp); a peer link carries core/peer's
# longest message at most (PEER_PB_H_MAX_SIZE, core/peer/Node.hpp PAYLOAD)
SOH, FRAME_TIMEOUT = 0x01, 0.5


def _peer_payload() -> int:
    header = open(os.path.join(os.path.dirname(PROTO), "peer.pb.h")).read()
    defs = dict(l.split()[1:3] for l in header.splitlines() if l.startswith("#define") and len(l.split()) == 3)
    return int(defs[defs["PEER_PB_H_MAX_SIZE"]])


MAX_PAYLOAD = _peer_payload()
# core/peer's ports (core/peer.h), and the ID-5100's (ID5100_main/id5100_ports.h)
PORT_LINK, PORT_STATE, PORT_VALUES, PORT_EVENTS, PORT_STORE = 0x10, 0x11, 0x12, 0x13, 0x14
PORT_LOADER, PORT_DEBUG_STATS, PORT_DEBUG_TAP = 0x20, 0x21, 0x22
PROTO_VERSION = 1

_pb = None


def pb():
    """peer.proto as a Python module, generated once per version of the file."""
    global _pb
    if _pb is None:
        src = open(PROTO, "rb").read()
        out = os.path.join(tempfile.gettempdir(), "openrtx-peer-" + hashlib.sha256(src).hexdigest()[:12])
        if not os.path.exists(os.path.join(out, "peer_pb2.py")):
            from grpc_tools import protoc
            os.makedirs(out, exist_ok=True)
            if protoc.main(["protoc", f"-I{os.path.dirname(PROTO)}", f"--python_out={out}", PROTO]) != 0:
                raise RuntimeError("protoc failed on peer.proto")
        sys.path.insert(0, out)
        _pb = importlib.import_module("peer_pb2")
    return _pb


# ---- rtxlink frames -----------------------------------------------------------------

def crc_aug(data: bytes) -> int:
    """CRC-16/AUG-CCITT (core/crc.c crc_augCcitt)."""
    crc = 0x1D0F
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def frame(port: int, payload: bytes = b"") -> bytes:
    body = bytes([port]) + struct.pack("<H", len(payload)) + payload
    return bytes([SOH]) + body + struct.pack(">H", crc_aug(body))


class Rx:
    """Byte-stream receiver, as FrameCodec decodes; yields (port, payload)."""

    def __init__(self, max_payload=MAX_PAYLOAD):
        self.buf, self.start, self.dropped, self.max = bytearray(), 0.0, 0, max_payload

    def _resync(self, frm):
        i = self.buf.find(bytes([SOH]), frm)
        self.buf = self.buf[i:] if i >= 0 else bytearray()
        self.start = time.monotonic()

    def feed(self, data: bytes):
        for b in data:
            now = time.monotonic()
            if self.buf and now - self.start > FRAME_TIMEOUT:
                self.dropped += 1
                self.buf.clear()
            if not self.buf:
                if b != SOH:
                    continue
                self.start = now
            self.buf.append(b)
            while self.buf:
                if self.buf[0] != SOH:
                    self._resync(0)
                    continue
                if len(self.buf) < 4:
                    break
                n = struct.unpack("<H", self.buf[2:4])[0]
                if n > self.max:
                    self.dropped += 1
                    self._resync(1)
                    continue
                if len(self.buf) < 6 + n:
                    break
                if crc_aug(bytes(self.buf[1:6 + n])) != 0:
                    self.dropped += 1
                    self._resync(1)
                    continue
                port, payload = self.buf[1], bytes(self.buf[4:4 + n])
                self.buf = self.buf[6 + n:]
                self.start = now
                yield port, payload


# ---- codeplug records (core/peer/cps_records.h) and the settings area ---------------

K_NVM, K_CHANNEL, K_CONTACT, K_BANK, K_INFO = range(5)
CHANNEL_LEN, CONTACT_LEN, BANK_HDR_LEN, BANK_MAX_CH = 158, 39, 34, 239
AREA_SIZE = 512                                                # a UI's settings area
CAPS = {K_CHANNEL: 1024, K_CONTACT: 256, K_BANK: 41}          # what the main's EEPROM holds
STORE_STATES = ["ok", "not-initialised", "unsupported", "failed"]
CTCSS = [670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148, 1188, 1230,
         1273, 1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899,
         1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541]
MODES = {"NONE": 0, "FM": 1, "DMR": 2, "M17": 3}
OPSTATUS = {0: "OFF", 1: "RX", 2: "TX"}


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


# The settings area: settings.c and vfo.c as a UI lays them out (core/peer/peer_storage.c)
AREA_VFO, AREA_SETTINGS_A, AREA_SETTINGS_B = 0x000, 0x100, 0x180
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


def crc_ccitt_false(data: bytes) -> int:
    """CRC-16/CCITT-FALSE (core/crc.c crc_ccittFalse): poly 0x1021, init 0xFFFF."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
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
    """OpenRTX's struct settings (core/settings.h), little-endian, as many fields as b holds."""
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


def area_settings(area: bytes):
    """The settings settings.c would load from a settings area: the newer valid copy, or None."""
    best = None
    for off in (AREA_SETTINGS_A, AREA_SETTINGS_B):
        magic, length, counter, crc = struct.unpack("<IHHH", area[off:off + 10])
        if magic != SETTINGS_MAGIC or not 20 <= length <= 0x80 - 10:
            continue
        hdr = area[off:off + 8] + b"\0\0" + area[off + 10:off + 10 + length]
        if crc not in (crc_ccitt(hdr), crc_ccitt(hdr[:length])):  # as readAndCheckStore(): whole store, or the old CRC
            continue
        if best is None or counter > best[0]:
            best = (counter, area[off + 10:off + 10 + length])
    return unpack_settings(best[1]) if best else None


def area_vfo(area: bytes):
    """The VFO vfo.c would load from a settings area (16-byte slices, each after its CRC-8), or None."""
    data = bytearray()
    for i in range(10):                                        # 2 + 158 bytes in 16-byte slices
        sl = area[AREA_VFO + 17 * i:AREA_VFO + 17 * (i + 1)]
        if crc_onewire(sl[1:]) != sl[0]:
            return None
        data += sl[1:]
    if struct.unpack("<H", data[:2])[0] != CPS_VERSION:
        return None
    return unpack_channel(bytes(data[2:160]))


def describe_area(area: bytes) -> dict:
    return {"settings": area_settings(area), "vfo": area_vfo(area)}


# ---- describing frames ----------------------------------------------------------------

def describe(port: int, payload: bytes) -> str:
    """One line for a frame, for logs; the names the QEMU integration test greps for."""
    p = pb()
    try:
        if port == PORT_LINK:
            m = p.LinkMsg.FromString(payload)
            kind = m.WhichOneof("msg")
            if kind == "hello":
                return f"LINK HELLO role {m.hello.role}"
            if kind == "hello_ack":
                a = m.hello_ack
                return f"LINK HELLO_ACK epoch {a.epoch:#010x} origin {a.origin} front {a.front}"
            if kind == "pong":
                return f"LINK PONG dropped {m.pong.dropped}"
            return f"LINK {(kind or '?').upper()}"
        if port == PORT_STATE:
            m = p.StateMsg.FromString(payload)
            g = m.WhichOneof("group")
            fields = ", ".join(f"{f.name}={v}" for f, v in getattr(m, g).ListFields()) if g else ""
            kind = p.StateKind.Name(m.kind).replace("STATE_", "")
            ref = f" v{m.version}" + (f" base {m.base_version}" if m.HasField("base_version") else "") \
                + (f" origin {m.origin}" if m.HasField("origin") else "") + (f" seq {m.seq}" if m.HasField("seq") else "")
            return f"STATE {kind} {g}{ref} {{{fields}}}"
        if port == PORT_VALUES:
            m = p.Values.FromString(payload)
            return "VALUES " + ", ".join(f"{f.name}={v}" if f.type != f.TYPE_MESSAGE else
                                          f"{f.name}={v.hour:02}:{v.minute:02}:{v.second:02}"
                                          for f, v in m.ListFields())
        if port == PORT_EVENTS:
            m = p.KeyState.FromString(payload)
            return f"EVENTS source {m.source} held {m.held:#x}"
        if port == PORT_STORE:
            m = p.StoreMsg.FromString(payload)
            kind = m.WhichOneof("msg")
            if kind == "state":
                st = m.state.state
                return f"STORE STATE {STORE_STATES[st] if st < 4 else st} gen {m.state.cps_gen}"
            if kind == "reply":
                r = m.reply
                return (f"STORE REPLY {p.StoreStatus.Name(r.status).replace('STORE_', '')} "
                        f"{p.StoreKind.Name(r.kind).replace('KIND_', '')} index {r.index} ({len(r.data)} bytes)")
            r = getattr(m, kind)
            return (f"STORE {kind.upper()} {p.StoreKind.Name(r.kind).replace('KIND_', '')} index {r.index}"
                    + (f" len {r.length}" if r.HasField("length") else f" ({len(r.data)} bytes)"))
        if port == PORT_LOADER:
            return "TARGET ENTER_LOADER"
        if port == PORT_DEBUG_STATS:
            return f"TARGET DEBUG_STATS ({len(payload)} bytes)"
        if port == PORT_DEBUG_TAP:
            return f"TARGET DEBUG_TAP {struct.unpack('<HHH', payload[:6])}"
    except Exception as e:                                       # noqa: BLE001 - a log line, never an error
        return f"port {port:#04x} UNDECODED {payload.hex()} ({e})"
    return f"port {port:#04x} {payload.hex()}"


# ---- messages -----------------------------------------------------------------------

def link_msg(**kw) -> bytes:
    return frame(PORT_LINK, pb().LinkMsg(**kw).SerializeToString())


def store_req(write: bool, kind: int, index: int, data: bytes = b"", length: int = 0) -> bytes:
    p = pb()
    req = p.StoreReq(kind=kind, index=index)
    if write:
        req.data = data
        return frame(PORT_STORE, p.StoreMsg(write=req).SerializeToString())
    req.length = length
    return frame(PORT_STORE, p.StoreMsg(read=req).SerializeToString())


def time_msg(t: time.struct_time):
    return pb().Time(hour=t.tm_hour, minute=t.tm_min, second=t.tm_sec, day=t.tm_wday + 1, date=t.tm_mday,
                     month=t.tm_mon, year=t.tm_year % 100)


def open_port(url: str):
    import serial
    return serial.serial_for_url(url, baudrate=LINK_BAUD, timeout=0.02)


# ---- play-main: the computer as the radio ---------------------------------------------

DEMO_STORE = {
    "state": "ok", "area": None, "contacts": [{"name": "ALL", "mode": "M17", "info": "ffffffffffff"}],
    "channels": [{"name": "Simplex 2m", "rx": 146520000, "tx": 146520000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Simplex 70cm", "rx": 446000000, "tx": 446000000, "mode": "FM", "bw": 25, "power": 5000},
                 {"name": "Repeater", "rx": 146940000, "tx": 146340000, "mode": "FM", "bw": 25, "power": 5000,
                  "tx_tone": 100.0, "rx_tone": None, "sql": 5},
                 {"name": "M17 MEM", "rx": 441112500, "tx": 441112500, "mode": "M17", "bw": 12.5, "power": 5000,
                  "m17_dest": "M17-MEM C", "meta": "OpenRTX ID-5100", "sql": 3}],
    "banks": [{"name": "Simplex", "channels": [0, 1]}]}


class Store:
    """What the main's storage does (ID5100_main/store.c), over a JSON file."""
    KEYS = {K_CHANNEL: ("channels", pack_channel, unpack_channel), K_CONTACT: ("contacts", pack_contact, unpack_contact),
            K_BANK: ("banks", pack_bank, unpack_bank)}

    def __init__(self, path=None):
        self.path = path
        d = json.load(open(path)) if path else json.loads(json.dumps(DEMO_STORE))
        self.state = STORE_STATES.index(d.get("state", "ok"))
        self.area = bytearray(bytes.fromhex(d["area"]) if d.get("area") else b"\xff" * AREA_SIZE)
        self.area_written = bool(d.get("area"))
        self.recs = {k: [pack(x) for x in d.get(name, [])] for k, (name, pack, _) in self.KEYS.items()}
        self.gen = 1

    def save(self):
        if not self.path:
            return
        d = {"state": STORE_STATES[self.state], "area": self.area.hex() if self.area_written else None,
             "decoded": describe_area(bytes(self.area)) if self.area_written else None}
        for k, (name, _, unpack) in self.KEYS.items():
            d[name] = [unpack(r) for r in self.recs[k]]
        json.dump(d, open(self.path, "w"), indent=1)

    def handle(self, m):
        """The reply to a storage request (a StoreMsg), as a StoreMsg."""
        p = pb()
        write = m.WhichOneof("msg") == "write"
        req = m.write if write else m.read
        r = p.StoreReply(kind=req.kind, index=req.index)
        if req.kind == K_NVM:
            n = len(req.data) if write else req.length
            if not 0 < n or req.index + n > AREA_SIZE:
                r.status = p.STORE_BAD_REQUEST
            elif write:
                self.area[req.index:req.index + n] = req.data
                self.area_written = True
                r.status = p.STORE_OK if self.state == 0 else p.STORE_NOT_INIT
                self.save()
            elif not self.area_written:
                r.status = p.STORE_NOT_FOUND
            else:
                r.status, r.data = p.STORE_OK, bytes(self.area[req.index:req.index + n])
            return p.StoreMsg(reply=r)
        counts = [len(self.recs[k]) if self.state == 0 else 0 for k in (K_CHANNEL, K_CONTACT, K_BANK)]
        if not write:
            if req.kind == K_INFO:
                r.status = p.STORE_OK
                r.data = struct.pack("<7H", *counts, CAPS[K_CHANNEL], CAPS[K_CONTACT], CAPS[K_BANK], BANK_MAX_CH)
            elif req.kind not in self.KEYS:
                r.status = p.STORE_BAD_REQUEST
            elif req.index >= counts[req.kind - 1]:
                r.status = p.STORE_NOT_FOUND if self.state == 0 else p.STORE_NOT_INIT
            else:
                r.status, r.data = p.STORE_OK, self.recs[req.kind][req.index]
            return p.StoreMsg(reply=r)
        r.status = self.write(req.kind, req.index, bytes(req.data))
        if r.status == p.STORE_OK:
            self.gen = (self.gen + 1) & 0xFFFF
            self.save()
        return p.StoreMsg(reply=r)

    def write(self, kind, index, rec):
        p = pb()
        if self.state != 0:
            return p.STORE_NOT_INIT
        if kind == K_INFO:
            if len(rec) != 6:
                return p.STORE_BAD_REQUEST
            new = struct.unpack("<3H", rec)
            if any(n > len(self.recs[k]) for n, k in zip(new, (K_CHANNEL, K_CONTACT, K_BANK))):
                return p.STORE_BAD_REQUEST
            for n, k in zip(new, (K_CHANNEL, K_CONTACT, K_BANK)):
                del self.recs[k][n:]
            return p.STORE_OK
        if kind not in self.KEYS:
            return p.STORE_BAD_REQUEST
        size = {K_CHANNEL: CHANNEL_LEN, K_CONTACT: CONTACT_LEN}.get(kind)
        if kind == K_BANK and len(rec) >= BANK_HDR_LEN:
            n = struct.unpack("<H", rec[32:34])[0]
            size = BANK_HDR_LEN + 2 * n if n <= BANK_MAX_CH else -1
        if len(rec) != size:
            return p.STORE_BAD_REQUEST
        recs = self.recs[kind]
        if index > len(recs):
            return p.STORE_BAD_REQUEST
        if index >= CAPS[kind]:
            return p.STORE_FULL
        if index == len(recs):
            recs.append(rec)
        else:
            recs[index] = rec
        return p.STORE_OK


class Radio:
    """The radio's side of the state: the groups, a version each, every proposal applied and echoed."""
    # The ID-5100 has two receivers (CONFIG_DUAL_RX): the other tuner's groups too
    GROUPS = ("tuning", "channel", "vfo", "settings", "tuning_alt", "channel_alt", "vfo_alt")

    def __init__(self):
        p = pb()
        ch = dict(mode=1, bandwidth=1, power_mw=5000, rx_frequency=146520000, tx_frequency=146520000,
                  name="VFO", fm_rx_tone_en=False, fm_rx_tone=0, fm_tx_tone_en=False, fm_tx_tone=0, sql_level=3)
        alt = dict(ch, rx_frequency=446000000, tx_frequency=446000000)
        self.groups = {"tuning": p.Tuning(tuner_mode=0, channel_index=0, step_index=4, selected=0, dual_rx=True),
                       "channel": p.Channel(**ch), "vfo": p.Channel(**ch), "settings": p.Settings(callsign="N0CALL"),
                       "tuning_alt": p.Tuning(tuner_mode=0, channel_index=0), "channel_alt": p.Channel(**alt),
                       "vfo_alt": p.Channel(**alt)}
        self.version = {g: 1 for g in self.GROUPS}
        self.epoch = int(time.time()) & 0xFFFFFFFF

    def full(self, g):
        p = pb()
        m = p.StateMsg(kind=p.STATE_FULL, version=self.version[g])
        getattr(m, g).CopyFrom(self.groups[g])
        return frame(PORT_STATE, m.SerializeToString())

    def propose(self, m):
        """Apply a UI's proposal; the delta to echo."""
        p = pb()
        g = m.WhichOneof("group")
        self.groups[g].MergeFrom(getattr(m, g))
        self.version[g] += 1
        d = p.StateMsg(kind=p.STATE_DELTA, version=self.version[g], origin=1, seq=m.seq)
        getattr(d, g).CopyFrom(getattr(m, g))
        return g, frame(PORT_STATE, d.SerializeToString())


def play_main(args):
    p = pb()
    port, rx = open_port(args.port), Rx()
    radio, store = Radio(), Store(args.store)
    taps = [tuple(int(v) for v in t.split(",")) for t in args.tap or []]
    t_tap, n_tap, t_values, t_time, t_store, rssi = time.monotonic() + args.tap_every, 0, 0.0, 0.0, 0.0, -130
    print(f"playing MAIN on {args.port} @ {LINK_BAUD}; Ctrl-C to stop")
    while True:
        for prt, payload in rx.feed(port.read(512)):
            if prt == PORT_LINK:
                m = p.LinkMsg.FromString(payload)
                kind = m.WhichOneof("msg")
                if kind in ("hello", "ping") and (kind == "hello" or not getattr(radio, "up", False)):
                    print(f"HELLO from the head (proto {m.hello.proto_version})" if kind == "hello" else "head already up")
                    port.write(link_msg(hello_ack=p.HelloAck(proto_version=PROTO_VERSION, epoch=radio.epoch,
                                                             front=True, origin=1)))
                    for g in Radio.GROUPS:
                        port.write(radio.full(g))
                    radio.up = True
                elif kind == "ping":
                    port.write(link_msg(pong=p.Pong(dropped=rx.dropped)))
                elif kind == "shutdown":
                    print("SHUTDOWN: the head saved its settings")
            elif prt == PORT_STATE:
                m = p.StateMsg.FromString(payload)
                if m.kind == p.STATE_PROPOSAL:
                    g, echo = radio.propose(m)
                    port.write(echo)
                    print(f"PROPOSAL {g}: " + ", ".join(f"{f.name}={v}" for f, v in getattr(m, g).ListFields()))
                elif m.kind == p.STATE_SYNC_REQ:
                    for g in Radio.GROUPS:
                        port.write(radio.full(g))
            elif prt == PORT_VALUES:
                m = p.Values.FromString(payload)
                print("VALUES from the head:", ", ".join(f"{f.name}={v}" for f, v in m.ListFields()))
            elif prt == PORT_STORE:
                m = p.StoreMsg.FromString(payload)
                if m.WhichOneof("msg") in ("read", "write"):
                    reply = store.handle(m)
                    port.write(frame(PORT_STORE, reply.SerializeToString()))
                    print(describe(prt, payload), "->", describe(PORT_STORE, reply.SerializeToString()))
            elif prt == PORT_DEBUG_STATS and args.stats:
                print(describe(prt, payload), flush=True)
        now = time.monotonic()
        if taps and now >= t_tap:
            x, y = taps[n_tap % len(taps)]
            t_tap, n_tap = now + args.tap_every, n_tap + 1
            port.write(frame(PORT_DEBUG_TAP, struct.pack("<HHH", x, y, args.tap_hold)))
            print(f"DEBUG_TAP ({x}, {y}) for {args.tap_hold} ms", flush=True)
        if now - t_values >= 0.1:
            t_values, rssi = now, (rssi + 2 if rssi < -50 else -130)
            v = p.Values(rssi=rssi, op_status=2 if args.ptt else 1, squelch=rssi > -110, vbat_mv=13800, ptt=args.ptt)
            port.write(frame(PORT_VALUES, v.SerializeToString()))
        if now - t_time >= 1.0:
            t_time = now
            port.write(frame(PORT_VALUES, p.Values(time=time_msg(time.gmtime())).SerializeToString()))
        if now - t_store >= 1.0:
            t_store = now
            st = p.StoreMsg(state=p.StoreState(state=store.state, cps_gen=store.gen))
            port.write(frame(PORT_STORE, st.SerializeToString()))


# ---- the computer as a head --------------------------------------------------------------

class Requester:
    """Storage requests to a main unit as a head makes them, one at a time, with retries."""

    def __init__(self, port):
        self.port, self.rx = open_port(port), Rx()
        self.up = False

    def link(self, timeout=5.0):
        p = pb()
        end = time.monotonic() + timeout
        while not self.up and time.monotonic() < end:
            self.port.write(link_msg(hello=p.Hello(proto_version=PROTO_VERSION, role=p.ROLE_UI)))
            t = time.monotonic() + 0.3
            while time.monotonic() < t and not self.up:
                for prt, payload in self.rx.feed(self.port.read(512)):
                    if prt == PORT_LINK and p.LinkMsg.FromString(payload).WhichOneof("msg") == "hello_ack":
                        self.up = True
        if not self.up:
            raise TimeoutError("no answer to the hello")

    def ask(self, write, kind, index, data=b"", length=0, tries=4, timeout=1.0):
        p = pb()
        self.link()
        for _ in range(tries):
            self.port.write(store_req(write, kind, index, data, length))
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                for prt, payload in self.rx.feed(self.port.read(512)):
                    if prt != PORT_STORE:
                        continue
                    m = p.StoreMsg.FromString(payload)
                    if m.WhichOneof("msg") == "reply" and (m.reply.kind, m.reply.index) == (kind, index):
                        return m.reply
        raise TimeoutError(f"no answer to {'write' if write else 'read'} {kind}/{index}")

    def area(self):
        r = self.ask(False, K_NVM, 0, length=AREA_SIZE)
        return r.status, bytes(r.data)

    def dump(self) -> dict:
        p = pb()
        st, raw = self.area()
        counts = struct.unpack("<7H", self.ask(False, K_INFO, 0).data)
        d = {"area": raw.hex() if st == p.STORE_OK else None, "decoded": describe_area(raw) if st == p.STORE_OK else None}
        for k, (name, _, unpack) in Store.KEYS.items():
            d[name] = []
            for i in range(counts[k - 1]):
                r = self.ask(False, k, i)
                if r.status != p.STORE_OK:
                    raise IOError(f"{name}[{i}]: {p.StoreStatus.Name(r.status)}")
                d[name].append(unpack(bytes(r.data)))
        return d

    def load(self, d: dict):
        p = pb()
        if d.get("area"):
            raw = bytes.fromhex(d["area"])
            for off in range(0, AREA_SIZE, 256):
                r = self.ask(True, K_NVM, off, raw[off:off + 256])
                print(f"settings area 0x{off:03x}: {p.StoreStatus.Name(r.status)}")
        r = self.ask(True, K_INFO, 0, struct.pack("<3H", 0, 0, 0))
        if r.status != p.STORE_OK:
            raise IOError(f"clearing the codeplug: {p.StoreStatus.Name(r.status)}")
        for k, (name, pack, _) in Store.KEYS.items():
            for i, x in enumerate(d.get(name, [])):
                r = self.ask(True, k, i, pack(x))
                if r.status != p.STORE_OK:
                    raise IOError(f"{name}[{i}]: {p.StoreStatus.Name(r.status)}")
            print(f"{name}: {len(d.get(name, []))} written")


def store_cmd(args):
    r = Requester(args.port)
    if args.action == "show":
        d = r.dump()
        print(f"settings and VFO: {json.dumps(d['decoded'])}")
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
    p = pb()
    port, rx = open_port(args.port), Rx()
    up, synced, versions, t_hello, t_ping, last = False, set(), {}, 0.0, 0.0, None
    tone = _tone(args.tone) if args.tone else 0
    want = p.Channel(rx_frequency=int(args.freq), tx_frequency=int(args.freq + args.offset), mode=1,
                     bandwidth=1 if args.bw == 25 else 0, sql_level=args.sql, power_mw=args.power,
                     fm_rx_tone_en=bool(args.tone), fm_rx_tone=tone, fm_tx_tone_en=bool(args.tone), fm_tx_tone=tone,
                     rx_only=not args.allow_tx)
    proposed = False
    print(f"playing HEAD on {args.port}; proposing RX {args.freq / 1e6:.4f} MHz")
    while True:
        now = time.monotonic()
        if not up and now - t_hello >= 0.2:
            t_hello = now
            port.write(link_msg(hello=p.Hello(proto_version=PROTO_VERSION, role=p.ROLE_UI)))
        if up and now - t_ping >= 1.0:
            t_ping = now
            port.write(link_msg(ping=True))
        if up and len(synced) == 4 and not proposed:
            port.write(frame(PORT_STATE, p.StateMsg(kind=p.STATE_PROPOSAL, channel=want, seq=1,
                                                    base_version=versions["channel"]).SerializeToString()))
            proposed = True
        for prt, payload in rx.feed(port.read(512)):
            if prt == PORT_LINK:
                m = p.LinkMsg.FromString(payload)
                if m.WhichOneof("msg") == "hello_ack":
                    up = True
                    print(f"HELLO_ACK: main proto {m.hello_ack.proto_version}, epoch {m.hello_ack.epoch:#010x}, "
                          f"origin {m.hello_ack.origin}")
            elif prt == PORT_STATE:
                m = p.StateMsg.FromString(payload)
                g = m.WhichOneof("group")
                versions[g] = m.version
                if m.kind == p.STATE_FULL:
                    synced.add(g)
                print(describe(prt, payload))
            elif prt == PORT_VALUES:
                v = p.Values.FromString(payload)
                cur = (v.op_status, v.rssi, v.squelch, v.ptt, v.vbat_mv) if v.HasField("rssi") else last
                if cur != last and v.HasField("rssi"):
                    print(f"STATUS {OPSTATUS.get(v.op_status)} RSSI {v.rssi} dBm sql {'OPEN' if v.squelch else 'closed'} "
                          f"ptt {'ON' if v.ptt else 'off'} vbat {v.vbat_mv / 1000:.2f} V")
                    last = cur
                elif args.verbose:
                    print(describe(prt, payload))
            elif args.verbose:
                print(describe(prt, payload))


def enter_loader(args):
    port = open_port(args.port)
    port.write(frame(PORT_LOADER))
    port.flush()
    print(f"loader port frame sent on {args.port}")


def selftest():
    assert crc_aug(b"123456789") == 0xE5CC
    p = pb()
    f = frame(PORT_STATE, p.StateMsg(kind=p.STATE_DELTA, version=3, channel=p.Channel(sql_level=5)).SerializeToString())
    bad = bytearray(f)
    bad[5] ^= 1
    r = Rx()
    got = list(r.feed(b"\x55\x00" + bytes(bad) + f + frame(PORT_LINK, b"\x18\x01")))
    assert [g[0] for g in got] == [PORT_STATE, PORT_LINK] and r.dropped >= 1, got
    assert "DELTA channel v3" in describe(*got[0]) and "sql_level=5" in describe(*got[0])
    assert describe(PORT_LINK, b"\x28\x01") == "LINK POWER_OFF" and describe(PORT_LINK, b"\x30\x01") == "LINK SHUTDOWN"
    norm = lambda d: {k: v for k, v in d.items() if v not in (None, False)}
    for ch in DEMO_STORE["channels"]:
        rec = pack_channel(ch)
        assert len(rec) == CHANNEL_LEN
        assert norm(unpack_channel(rec)) == norm({"sql": 3, **ch, **({"info": "00" * 5} if ch["mode"] == "M17" else {})}), ch
    area = bytearray(b"\xff" * AREA_SIZE)
    sett = struct.pack("<BBBb12sI", 37, 0x87, 0, -12, b"K0RET", 6 | 5 << 4 | 1 << 9 | 1 << 13 | 1 << 14)
    hdr = struct.pack("<IHHH", SETTINGS_MAGIC, len(sett), 4, 0) + sett
    area[AREA_SETTINGS_B:AREA_SETTINGS_B + len(hdr)] = hdr[:8] + struct.pack("<H", crc_ccitt(hdr)) + sett
    s = area_settings(bytes(area))
    assert s["brightness"] == 37 and s["utc_timezone"] == -12 and s["callsign"] == "K0RET" and s["crisp_text"]
    st = Store()
    rep = st.handle(p.StoreMsg(read=p.StoreReq(kind=K_NVM, index=0, length=4))).reply
    assert rep.status == p.STORE_NOT_FOUND
    st.handle(p.StoreMsg(write=p.StoreReq(kind=K_NVM, index=0x100, data=b"OPN")))
    rep = st.handle(p.StoreMsg(read=p.StoreReq(kind=K_NVM, index=0xFF, length=4))).reply
    assert rep.status == p.STORE_OK and rep.data == b"\xffOPN"
    m17 = pack_channel(DEMO_STORE["channels"][3])
    assert st.handle(p.StoreMsg(write=p.StoreReq(kind=K_CHANNEL, index=4, data=m17))).reply.status == p.STORE_OK
    assert st.handle(p.StoreMsg(write=p.StoreReq(kind=K_CHANNEL, index=6, data=m17))).reply.status == p.STORE_BAD_REQUEST
    print("ALL PYTHON TESTS PASS")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    pm = sub.add_parser("play-main")
    pm.add_argument("port")
    pm.add_argument("--ptt", action="store_true")
    pm.add_argument("--store", help="settings area + codeplug JSON (see `store dump`); demo codeplug if omitted")
    pm.add_argument("--stats", action="store_true", help="print the head's UI timing every second")
    pm.add_argument("--tap", action="append", metavar="X,Y",
                    help="inject a touch at X,Y (head debug builds); repeat to cycle through several")
    pm.add_argument("--tap-every", type=float, default=2.0, metavar="S", help="seconds between injected taps (2)")
    pm.add_argument("--tap-hold", type=int, default=80, metavar="MS", help="how long an injected tap is held (80 ms)")
    so = sub.add_parser("store")
    so.add_argument("port")
    so.add_argument("action", choices=["show", "dump", "load"])
    so.add_argument("file", nargs="?")
    ph = sub.add_parser("play-head")
    ph.add_argument("port")
    ph.add_argument("--freq", type=float, default=146.52e6)
    ph.add_argument("--offset", type=float, default=0)
    ph.add_argument("--bw", type=float, choices=[12.5, 25], default=25)
    ph.add_argument("--sql", type=int, default=3)
    ph.add_argument("--tone", type=float)
    ph.add_argument("--power", type=int, default=5000)
    ph.add_argument("--allow-tx", action="store_true")
    ph.add_argument("--verbose", action="store_true")
    el = sub.add_parser("enter-loader")
    el.add_argument("port")
    sub.add_parser("selftest")
    a = ap.parse_args()
    {"play-main": lambda: play_main(a), "play-head": lambda: play_head(a), "enter-loader": lambda: enter_loader(a),
     "store": lambda: store_cmd(a), "selftest": selftest}[a.cmd]()


if __name__ == "__main__":
    main()
