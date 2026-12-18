# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Direct-carrier FSK modes beyond core's: the encoders, each to a core.Table.

Every mode here is a sequence of carrier offsets over time (FM/FSK of the
RF carrier itself, no audio path):

- ft4      WSJT-X FT4 (77-bit message, CRC-14, LDPC(174,91), 4-GFSK)
- wspr     WSPR (callsign, 4-character grid, dBm; 4-FSK, 2-minute periods)
- msk144   WSJT-X MSK144 (2000 bit/s MSK, 72 ms frame repeated)
- pocsag   POCSAG 512 / 1200 / 2400 bd pager messages (ITU-R M.584)
- psk31    BPSK31 as phase pulses of an FM carrier (G3PLX varicode)
- g3ruh    9600 bd AX.25 UI frame, G3RUH scrambled
- rtty75 / rtty100 / ...-850   faster ITA2 RTTY through core.rtty_table
- fsk441   WSJT FSK441 meteor scatter (441 bd 4-FSK, 3 symbols a character)

make_table(mode, message, **kw) returns the table or raises KeyError for a
mode it does not know (core.make_table chains here). WSJT-X's own tools
encode wherever one exists (ft8code for FT4's 77 bits, msk144code); the
rest are from their specifications and are verified by independent
decoders in tests/platform/digimodes_modes_test.py.

Needs numpy only.
"""
import dataclasses
import re

import numpy as np

from . import core


def _bits(value, n):
    """`value` as `n` bits, MSB first."""
    return [(value >> (n - 1 - i)) & 1 for i in range(n)]


def _wsjtx_lines(tool, message):
    return core._run(tool, message).splitlines()


def _bits_after(lines, header):
    """The 0/1 digits on the line after `header` (ft8code's bit fields)."""
    for i, line in enumerate(lines):
        if line.strip().startswith(header):
            digits = lines[i + 1].strip()
            if digits and set(digits) <= {"0", "1"}:
                return [int(c) for c in digits]
    raise ValueError(f"no {header!r} bits in:\n" + "\n".join(lines))


def ft8code_bits(message):
    """WSJT-X ft8code's fields for a message: (77 message bits, 14 CRC bits,
    83 parity bits). The 77 bits are WSJT-X's pack77, common to FT8 and FT4."""
    lines = _wsjtx_lines("ft8code", message)
    return (_bits_after(lines, "Source-encoded message, 77 bits"),
            _bits_after(lines, "14-bit CRC"), _bits_after(lines, "83 Parity bits"))


# ---- FT4 -------------------------------------------------------------------

# The LDPC(174,91) parity as a linear map of the 77 message bits: row r is
# parity bit r, MSB = message bit 0, 80 bits (3 pad) in hex. WSJT-X's
# generator acts on [message | CRC-14] (91 bits), but the CRC is itself
# linear in the message, so valid inputs only span 77 dimensions and the
# 83x91 generator cannot be recovered from codewords; this 83x77 map (the
# generator composed with the CRC) is what is determined, and is all an
# encoder needs. Derived by derive_ldpc_parity() from ft8code (WSJT-X
# 3.0.2) on ~210 messages of every type (random free text, telemetry and
# standard calls, and ft8code -T's examples), consistent on all of them;
# the test re-derives it.
_LDPC_PARITY_HEX = (
    "13521879b41f43a39468 66aba6f76f05360be7e8 ac839acf7f19ab34cc30 adf4ac5057945e064428 "
    "5c0afef62c4a462cdd88 13b1a967b283ece178c8 4c74408982e0ada71ee8 c30e66bd90fbd5e00398 "
    "82815ff88a65b8314a38 006c27c3c70083c0a588 d953b183730ac0349190 48cb67d29be2a2b789b0 "
    "8ceb0cb3f5b6a72832f0 57d921f43b24db868ca8 1ccccea63f8d44bcd5d8 2a36c2c78c16a0d56058 "
    "a0e7f567f61ad81f2c30 8a13768f68a3bab14f90 bd6b89d09172490f3ce8 d7b46de62f3c65fda7d8 "
    "df3d97532f03a3d96678 1ef4ecdd98290d007f90 97fe3ef2b09aeb085618 01cecdfc2a4844d39780 "
    "7ef65aae8078cb3296b8 c68b351cca199d7c0658 210c329383012f60e298 56ecc8e8629152fb3b60 "
    "c986504b903150b760b8 359ad66bdcf4b82d63d0 0ba4dcd9dad3b436c4a0 043461fc77c417003740 "
    "8c23f6f5c7d69c8f5508 24d46bead0a5856b5f68 a8f79d3f167318e40a60 e04ae51ae7ee3c976100 "
    "965e5639d6006cd638e8 f1a76c4a3871adac66c0 1c54dbc7847216ac4258 3ed293b3821a85a490b8 "
    "c01a3878d6745395d7a8 41cecddc2ac844df9780 8bd924585aa0eda3f638 71afc6b439c7415b6a68 "
    "353c48f50ece6772af30 fbdf9425ead752d8cf90 bf463459a4f0f40472a8 aceb0db7f5b6a72833f0 "
    "8ccaf30853fb5d437b58 684c4f83b812b9c96b88 5061950b015fdb874098 f3fe52a6fbde182e99a0 "
    "77f0fa7be1903d93d9f8 ba786a8222723896bad8 6f656b0a454d72c87068 b0c803c4ce349a149d80 "
    "e25f394cd03103782410 13f85406e840bed442c0 25ab1bfb5ef209b703d8 a3274716a5ca1f0a0890 "
    "55b97a0b94e4a2dee348 4cc97dd5d8f797a3af30 e78a4fe26ea744748dd8 8e9a90774c2e1bb20d38 "
    "288a516c82952b79c4a0 b6fa0c61339be469b480 54e5b30b77a34e7e9040 18faaf5a4809539ce298 "
    "c8aabae44e2861d64738 99bfc23a61d7cc446300 5b3b33d471a21c63c370 f21d761d71ce6c1aa440 "
    "c146d38964ed13b78398 ac143c2010edb7a7e2c0 88d15fbb4d96f1225f18 e46ff9767fc4a7463e80 "
    "e3ead3e470a655e2ede0 eaff4652381456da9160 e3dae6fedbf2fb363e88 0e4ba4f0d99ee1723168 "
    "127d0ab4e3c3569a5868 525f741bca91bd148680 bf89a4e4b4570a9c3c40 ")
LDPC_PARITY = np.array([_bits(int(h, 16) >> 3, 77) for h in _LDPC_PARITY_HEX.split()],
                       dtype=np.uint8)
assert LDPC_PARITY.shape == (83, 77)

# FT4's message scrambling vector (WSJT-X genft4.f90 rvec), XORed into the
# 77 message bits before CRC and LDPC
FT4_RVEC = [int(c) for c in (
    "01001010010111101000100110"
    "11010010110000100010100111"
    "1001010101011011111000101")]
assert len(FT4_RVEC) == 77
# FT4's four 4x4 sync arrays (genft4.f90 icos4a..d)
FT4_COSTAS = ([0, 1, 3, 2], [1, 0, 2, 3], [2, 3, 1, 0], [3, 2, 0, 1])
FT4_NSPS = 576                          # samples per symbol at 12 kHz: 48 ms


def crc14(bits77):
    """WSJT-X's CRC-14 (polynomial 0x2757, boost augmented_crc) of 77 message
    bits: the bits padded to 96 with zeros (encode174_91's 12 bytes), MSB first."""
    reg = 0
    for b in list(bits77) + [0] * 19:
        top = reg >> 13
        reg = ((reg << 1) | int(b)) & 0x3FFF
        if top:
            reg ^= 0x2757
    return _bits(reg, 14)


def ldpc_codeword(bits77):
    """The 174-bit LDPC(174,91) codeword: message, CRC-14, 83 parity bits."""
    m = np.array(bits77, dtype=np.uint8)
    parity = (LDPC_PARITY.astype(np.int64) @ m) % 2
    return list(m) + crc14(bits77) + [int(p) for p in parity]


def derive_ldpc_parity(messages):
    """How LDPC_PARITY was made: ft8code on `messages` (they must span all 77
    message bits: random free text, telemetry, standard calls, and ft8code -T's
    examples of every i3.n3 type), then [message | parity] row-reduced over
    GF(2). Returns the 83x77 map; raises if the messages do not span 77 bits
    or if a message's parity disagrees. Run once, offline:
      LDPC_PARITY == derive_ldpc_parity(...)  (what the test checks on a few)."""
    rows = []
    for msg in messages:
        m, _, p = ft8code_bits(msg)
        rows.append(m + p)
    a = np.array(rows, dtype=np.uint8)
    r = 0
    for c in range(77):
        piv = np.nonzero(a[r:, c])[0]
        if not len(piv):
            raise ValueError(f"messages do not span message bit {c}")
        a[[r, r + piv[0]]] = a[[r + piv[0], r]]
        for i in np.nonzero(a[:, c])[0]:
            if i != r:
                a[i] ^= a[r]
        r += 1
    if a[77:].any():
        raise ValueError("parity is not linear in the message bits")
    return a[:77, 77:].T.copy()


def ft4_tones(message):
    """103 FT4 tones (WSJT-X genft4.f90): ft8code's 77 bits XOR rvec, the
    LDPC codeword, bit pairs (first bit the MSB) Gray-coded to 0,1,3,2, and
    the four sync arrays at symbols 0, 33, 66, 99."""
    m, _, _ = ft8code_bits(message)
    cw = ldpc_codeword([a ^ b for a, b in zip(m, FT4_RVEC)])
    gray = (0, 1, 3, 2)
    data = [gray[2 * cw[2 * i] + cw[2 * i + 1]] for i in range(87)]
    a, b, c, d = FT4_COSTAS
    return a + data[:29] + b + data[29:58] + c + data[58:] + d


def ft4_table(message, ramp_ms=24.0, audio_hz=1500.0):
    """FT4: 103 symbols of 48 ms (576 samples at 12 kHz), 20.833 Hz spacing,
    7.5 s periods, the signal 0.5 s in. WSJT-X shapes FT4 as GFSK (BT 1);
    here a raised-cosine transition of `ramp_ms` stands in."""
    return core.Table("ft4", ft4_tones(message), [1] * 103, 48000,
                      round(core.AUDIO_RATE / FT4_NSPS * 1000), ramp_ms, 7.5, 0.5, message,
                      audio_hz, path="any", ramp_shape="cosine")


# ---- WSPR ------------------------------------------------------------------

# WSPR's 162-symbol sync vector (WSJT-X wsprd / wsprcode "Sync symbols")
WSPR_SYNC = [int(c) for c in (
    "110000001000111000100101111000000010010100000010110011010001101000011010"
    "101010010010110001101010001000001001001110110011010001110000010100110000"
    "000110101100011000")]
assert len(WSPR_SYNC) == 162
WSPR_POLYS = (0xF2D05351, 0xE4613C47)


def _wspr_char(c):
    if c.isdigit():
        return ord(c) - 48
    if "A" <= c <= "Z":
        return ord(c) - 55
    if c == " ":
        return 36
    raise ValueError(f"bad WSPR callsign character {c!r}")


def wspr_bits(call, grid, dbm):
    """The 50 source bits of a standard WSPR message (G4JNT's "The WSPR
    Coding Process"; WSJT-X wsprcode): 28 callsign bits, 15 grid bits, 7
    power bits."""
    call, grid = call.upper().strip(), grid.upper().strip()
    if len(call) < 3 or not call[2].isdigit():
        call = " " + call
    call = call.ljust(6)
    if len(call) != 6 or not call[2].isdigit() or len(grid) != 4:
        raise ValueError(f"not a standard WSPR callsign / grid: {call!r} {grid!r}")
    c = [_wspr_char(ch) for ch in call]
    if c[1] == 36 or any(0 <= x < 10 for x in c[3:]):
        raise ValueError(f"not a standard WSPR callsign: {call!r}")
    n = c[0]
    n = n * 36 + c[1]
    n = n * 10 + c[2]
    for x in c[3:]:
        n = n * 27 + (x - 10)
    g0, g1 = ord(grid[0]) - 65, ord(grid[1]) - 65
    m = (179 - 10 * g0 - int(grid[2])) * 180 + 10 * g1 + int(grid[3])
    m = m * 128 + int(dbm) + 64
    return _bits(n, 28) + _bits(m, 22)


def wspr_tones(call, grid, dbm):
    """162 WSPR tones: K=32 r=1/2 convolutional code (polynomials 0xF2D05351,
    0xE4613C47) over the 50 bits and 31 zero tail bits, bit-reversed-index
    interleaving, each symbol = sync + 2 * data."""
    reg, sym = 0, []
    for b in wspr_bits(call, grid, dbm) + [0] * 31:
        reg = ((reg << 1) | b) & 0xFFFFFFFF
        for p in WSPR_POLYS:
            sym.append(bin(reg & p).count("1") & 1)
    inter = [0] * 162
    p = 0
    for i in range(256):
        j = int(f"{i:08b}"[::-1], 2)
        if j < 162:
            inter[j] = sym[p]
            p += 1
    return [s + 2 * d for s, d in zip(WSPR_SYNC, inter)]


def wspr_table(message="", call=None, grid=None, dbm=None, ramp_ms=50.0, audio_hz=1500.0):
    """WSPR: 162 symbols of 8192/12000 s, 12000/8192 Hz spacing (1.465 Hz),
    a 2-minute period starting 1 s in. `message` "K1ABC FN42 37" or kwargs.
    A slow lever's mode: a 1.46 Hz shift held for 683 ms."""
    w = message.split()
    call = call or w[0]
    grid = grid or w[1]
    dbm = int(dbm if dbm is not None else w[2])
    return core.Table("wspr", wspr_tones(call, grid, dbm), [1] * 162, 682667,
                      round(12000 / 8192 * 1000), ramp_ms, 120.0, 1.0,
                      f"{call.upper()} {grid.upper()} {dbm}", audio_hz,
                      unit_ns=round(8192 / 12000 * 1e9), path="slow")


# ---- MSK144 ----------------------------------------------------------------

MSK144_SYNC = [0, 1, 1, 1, 0, 0, 1, 0]  # genmsk_128_90 s8, at bits 0 and 56


def msk144_tones(message):
    """144 MSK144 tones from WSJT-X's msk144code ("Channel symbols"): tone 0
    = 1000 Hz, tone 1 = 2000 Hz audio (WSJT-X's MSK144 modulator)."""
    lines = _wsjtx_lines("msk144code", message)
    for i, line in enumerate(lines):
        if line.startswith("Channel symbols"):
            digits = "".join(x.strip() for x in lines[i + 1:i + 3])
            if len(digits) == 144 and set(digits) <= {"0", "1"}:
                return [int(c) for c in digits]
    raise ValueError(f"msk144code gave no tones for {message!r}")


def msk144_bits_from_tones(tones):
    """The 144 channel bits (sync + LDPC(128,90) codeword) behind msk144code's
    tones. genmsk_128_90 builds half-sine OQPSK (= MSK), baseband I + jQ:
    I carries the odd bits (0-based) on bit pairs [2i, 2i+2), Q the even bits
    on [2i-1, 2i+1) (bit 0's two half-pulses at the frame's two ends). Its
    bit interval k is then at the higher frequency (tone 1) when, with
    b = 2 * bit - 1,
      k even:  b[k] != b[k+1],    k odd:  b[k] == b[k+1]  (b[144] = b[0]),
    which this inverts from the known first sync bit (0). The second sync
    (bits 56..63) and the wrap-around coming out right checks it."""
    b = [-1]
    for k in range(143):
        if k % 2 == 0:
            b.append(-b[k] if tones[k] else b[k])
        else:
            b.append(b[k] if tones[k] else -b[k])
    bits = [(x + 1) // 2 for x in b]
    if bits[56:64] != MSK144_SYNC or (tones[143] == 1) != (b[143] == b[0]):
        raise ValueError("MSK144 tones do not follow the I/Q convention")
    return bits


def msk144_oqpsk(bits, sps):
    """genmsk_128_90's own construction (complex baseband I + jQ, centred
    between the tones), `sps` samples per bit: I = the odd bits, Q = the even
    bits one bit earlier (circular), each a half-sine two bits long. The FM
    form of msk144_tones() must match it up to a constant phase."""
    b = 2 * np.asarray(bits, dtype=float) - 1
    n = 144 * sps
    pp = np.sin(np.pi * np.arange(2 * sps) / (2 * sps))
    xi, xq = np.zeros(n), np.zeros(n)
    for i in range(72):
        xi[2 * i * sps:(2 * i + 2) * sps] = b[2 * i + 1] * pp
        q = (np.arange(2 * sps) + (2 * i - 1) * sps) % n
        xq[q] = b[2 * i] * pp
    return xi + 1j * xq


def msk144_table(message, period=15.0, ramp_ms=0.1, audio_hz=1000.0, repeat=None):
    """MSK144: 144 bits of 0.5 ms at tone spacing 1000 Hz (tone 0 at
    `audio_hz` = 1000 Hz in a USB receiver), rectangular frequency pulses and
    continuous phase (each bit +-pi/2: MSK), the 72 ms frame repeated for the
    period (208 frames in 15 s). Needs the fast lever."""
    if repeat is None:
        repeat = int(period / 0.072)
    return core.Table("msk144", msk144_tones(message), [1] * 144, 500, 1000000, ramp_ms,
                      float(period), 0.0, message, audio_hz, path="fast", repeat=repeat,
                      ramp_shape="cosine")


# ---- POCSAG ----------------------------------------------------------------

POCSAG_SYNC = 0x7CD215D8
POCSAG_IDLE = 0x7A89C197
POCSAG_BCH_POLY = 0x769                 # x^10+x^9+x^8+x^6+x^5+x^3+1
POCSAG_NUMERIC = "0123456789*U -)("     # BCD 0x0..0xF (0xA spare, shown *)


def pocsag_codeword(data21):
    """A POCSAG codeword (ITU-R M.584 Annex 1): 21 data bits, BCH(31,21)
    check bits (generator x^10+x^9+x^8+x^6+x^5+x^3+1), even parity."""
    reg = data21 << 10
    for i in range(30, 9, -1):
        if reg & (1 << i):
            reg ^= POCSAG_BCH_POLY << (i - 10)
    cw = (data21 << 11) | (reg << 1)
    return cw | (bin(cw).count("1") & 1)


def _lsb_first(value, n):
    return [(value >> i) & 1 for i in range(n)]


def pocsag_codewords(address, function, text, numeric=False):
    """The codewords after the preamble: batches of sync + 16 codewords, the
    address codeword (18 high address bits, 2 function bits) in frame
    address % 8, then the message codewords (flag 1, 20 data bits: 7-bit
    characters or 4-bit BCD digits, each LSB first), an idle codeword after,
    idle filling the last batch."""
    if numeric:
        data = []
        for ch in text:
            data += _lsb_first(POCSAG_NUMERIC.index(ch), 4)
        while len(data) % 20:
            data += _lsb_first(POCSAG_NUMERIC.index(" "), 4)
    else:
        data = []
        for ch in text:
            data += _lsb_first(ord(ch) & 0x7F, 7)
        while len(data) % 20:                   # pad with EOT, then zeros
            data += _lsb_first(0x04, 7)[: 20 - len(data) % 20]
    msgs = [pocsag_codeword((1 << 20) | int("".join(map(str, data[i:i + 20])), 2))
            for i in range(0, len(data), 20)]
    slots = [POCSAG_IDLE] * (2 * (address % 8))
    slots.append(pocsag_codeword(((address >> 3) << 2) | (function & 3)))
    slots += msgs + [POCSAG_IDLE]
    while len(slots) % 16:
        slots.append(POCSAG_IDLE)
    out = []
    for i in range(0, len(slots), 16):
        out += [POCSAG_SYNC] + slots[i:i + 16]
    return out


def pocsag_bits(address, function, text, numeric=False, preamble=576):
    """The transmitted bits: `preamble` bits of 1010..., then the codewords
    MSB first."""
    bits = [(i + 1) % 2 for i in range(preamble)]
    for cw in pocsag_codewords(address, function, text, numeric):
        bits += _bits(cw, 32)
    return bits


def _pocsag_args(message, address, function, text, numeric):
    """`message` "1234567:A:HELLO" (A alpha / N numeric / a function digit
    0-3, alpha) or the kwargs."""
    if message:
        parts = message.split(":", 2)
        if len(parts) != 3:
            raise ValueError("POCSAG message is ADDRESS:A|N|0-3:TEXT")
        address = int(parts[0])
        kind = parts[1].upper()
        if kind == "N":
            numeric, function = True, 0 if function is None else function
        elif kind == "A":
            function = 3 if function is None else function
        else:
            function = int(kind)
        text = parts[2]
    if function is None:
        function = 0 if numeric else 3
    if not 0 <= address < (1 << 21):
        raise ValueError("POCSAG addresses are 21 bits")
    return address, function, text or "", numeric


def pocsag_table(message="", baud=1200, address=None, function=None, text=None,
                 numeric=False, deviation_hz=4500.0, preamble=576, ramp_ms=None):
    """POCSAG at 512, 1200 or 2400 bd, FSK +-`deviation_hz`, binary 1 the
    LOWER frequency, the ITU-R M.584 convention: multimon-ng decodes it with
    its polarity forced to "normal" (-P normal) and not "inverted". Tone 0 =
    -4.5 kHz = a 1, tone 1 = +4.5 kHz = a 0; `audio_hz` -4500 puts the
    channel centre on the dial. One unit per bit; cosine transitions of a
    quarter bit."""
    address, function, text, numeric = _pocsag_args(message, address, function, text,
                                                    numeric)
    if baud not in (512, 1200, 2400):
        raise ValueError("POCSAG is 512, 1200 or 2400 bd")
    bits = pocsag_bits(address, function, text, numeric, preamble)
    unit_ns = round(1e9 / baud)
    if ramp_ms is None:
        ramp_ms = 250.0 / baud
    msg = f"{address}:{'N' if numeric else function}:{text}"
    return core.Table(f"pocsag{baud}", [1 - b for b in bits], [1] * len(bits),
                      round(unit_ns / 1000), round(2 * deviation_hz * 1000), ramp_ms,
                      0.0, 0.0, msg, -deviation_hz, unit_ns=unit_ns, path="fast",
                      ramp_shape="cosine")


# ---- PSK31 -----------------------------------------------------------------

# G3PLX's PSK31 varicode for ASCII 0..127 (the PSK31 specification; checked
# identical to fldigi's src/psk/pskvaricode.cxx): no code has "00" inside,
# every code starts and ends with 1, characters are separated by "00".
PSK31_VARICODE = (
    "1010101011 1011011011 1011101101 1101110111 1011101011 1101011111 1011101111 1011111101 "
    "1011111111 11101111 11101 1101101111 1011011101 11111 1101110101 1110101011 "
    "1011110111 1011110101 1110101101 1110101111 1101011011 1101101011 1101101101 1101010111 "
    "1101111011 1101111101 1110110111 1101010101 1101011101 1110111011 1011111011 1101111111 "
    "1 111111111 101011111 111110101 111011011 1011010101 1010111011 101111111 "
    "11111011 11110111 101101111 111011111 1110101 110101 1010111 110101111 "
    "10110111 10111101 11101101 11111111 101110111 101011011 101101011 110101101 "
    "110101011 110110111 11110101 110111101 111101101 1010101 111010111 1010101111 "
    "1010111101 1111101 11101011 10101101 10110101 1110111 11011011 11111101 "
    "101010101 1111111 111111101 101111101 11010111 10111011 11011101 10101011 "
    "11010101 111011101 10101111 1101111 1101101 101010111 110110101 101011101 "
    "101110101 101111011 1010101101 111110111 111101111 111111011 1010111111 101101101 "
    "1011011111 1011 1011111 101111 101101 11 111101 1011011 "
    "101011 1101 111101011 10111111 11011 111011 1111 111 "
    "111111 110111111 10101 10111 101 110111 1111011 1101011 "
    "11011111 1011101 111010101 1010110111 110111011 1010110101 1011010111 1110110101").split()
assert len(PSK31_VARICODE) == 128 and len(set(PSK31_VARICODE)) == 128
assert all(c[0] == c[-1] == "1" and "00" not in c for c in PSK31_VARICODE)
PSK31_DECODE = {c: chr(i) for i, c in enumerate(PSK31_VARICODE)}
PSK31_BAUD = 31.25
PSK31_UNITS = 8                         # units a bit: 4 ms each
PSK31_PULSE = 4                         # units a reversal pulse holds its level


def psk31_bits(text, preamble=32, postamble=32):
    """Varicode bits: a bit of carrier, `preamble` reversals (0s), each
    character's code + "00", `postamble` bits of carrier (1s)."""
    bits = [1] + [0] * preamble
    for ch in text:
        code = ord(ch)
        if code < 128:
            bits += [int(c) for c in PSK31_VARICODE[code]] + [0, 0]
    return bits + [1] * postamble


def psk31_table(text, preamble=32, postamble=32, ramp_ms=4.0, audio_hz=1000.0):
    """BPSK31 on an FM carrier: a 0 bit is a phase reversal, sent as a
    frequency pulse whose integral is half a cycle, centred on the bit
    boundary; a 1 bit leaves the carrier alone. 4 ms units, 8 a bit; a pulse
    holds level +-A for PSK31_PULSE units (16 ms) with `ramp_ms` raised-cosine
    transitions (the DSP's: the rise in the pulse's first ramp, the fall in
    the next symbol's), whose areas cancel, so the integral is exactly
    A * 16 ms: A = 31.25 Hz. Successive pulses alternate in sign (levels
    [0, +A, -A]), and their count is made even, so the mean is 0 for an
    AC-coupled lever. The pulse starts
    (PSK31_PULSE + ramp/unit) / 2 units before the boundary so it is centred
    on it; the phase holds for the middle ~8 ms of each bit."""
    unit_s = 1 / PSK31_BAUD / PSK31_UNITS
    a_mhz = round(0.5 / (PSK31_PULSE * unit_s) * 1000)
    ramp_units = ramp_ms / 1000 / unit_s
    lead = int(round((PSK31_PULSE + ramp_units) / 2))
    bits = psk31_bits(text, preamble, postamble)
    if bits.count(0) % 2:                       # an even count of pulses: mean exactly 0
        bits.insert(len(bits) - postamble, 0)   # (a third 0 after a code is still a gap)
    lv = [0] * (len(bits) * PSK31_UNITS)
    sign = 1
    for k, b in enumerate(bits):
        if b == 0 and k:
            s = k * PSK31_UNITS - lead
            lv[s:s + PSK31_PULSE] = [1 if sign > 0 else 2] * PSK31_PULSE
            sign = -sign
    t = core.Table("psk31", lv, [1] * len(lv), round(unit_s * 1e6), a_mhz, ramp_ms, 0.0,
                   0.0, text, audio_hz, levels_mhz=[0, a_mhz, -a_mhz], path="fast",
                   ramp_shape="cosine")
    return t.merged()


# ---- G3RUH 9600 bd AX.25 ---------------------------------------------------

def crc16_x25(data):
    """CRC-16/X.25 (the AX.25 FCS): reflected 0x1021, init and xorout 0xFFFF."""
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc ^ 0xFFFF


def _ax25_addr(call, last, command):
    call, _, ssid = call.upper().partition("-")
    if not 1 <= len(call) <= 6 or not call.isalnum():
        raise ValueError(f"bad AX.25 callsign {call!r}")
    b = bytes((ord(c) << 1) for c in call.ljust(6))
    return b + bytes([(0xE0 if command else 0x60) | (int(ssid or 0) << 1) | int(last)])


def ax25_ui_frame(src, dst, text, digis=()):
    """An AX.25 UI frame (AX.25 2.2): destination, source, digipeaters,
    control 0x03, PID 0xF0, the text, and the FCS (low byte first)."""
    calls = [dst, src, *digis]
    addr = b"".join(_ax25_addr(c, i == len(calls) - 1, i == 0) for i, c in enumerate(calls))
    body = addr + b"\x03\xf0" + text.encode("latin-1")
    fcs = crc16_x25(body)
    return body + bytes([fcs & 0xFF, fcs >> 8])


def hdlc_bits(frame, preamble_flags, tail_flags):
    """HDLC: flags, the frame LSB first with a 0 stuffed after five 1s, flags."""
    flag = _lsb_first(0x7E, 8)
    bits = flag * preamble_flags
    ones = 0
    for byte in frame:
        for b in _lsb_first(byte, 8):
            bits.append(b)
            ones = ones + 1 if b else 0
            if ones == 5:
                bits.append(0)
                ones = 0
    return bits + flag * tail_flags


def nrzi(bits, state=0):
    """NRZI: a 0 changes the level, a 1 keeps it."""
    out = []
    for b in bits:
        if not b:
            state ^= 1
        out.append(state)
    return out


def g3ruh_scramble(bits, lfsr=0):
    """The G3RUH / K9NG self-synchronising scrambler, 1 + x^12 + x^17:
    y[n] = x[n] ^ y[n-12] ^ y[n-17] (direwolf's, after NRZI)."""
    out = []
    for b in bits:
        y = (b ^ (lfsr >> 16) ^ (lfsr >> 11)) & 1
        lfsr = ((lfsr << 1) | y) & 0x1FFFF
        out.append(y)
    return out


def _ax25_args(message, src, dst, text):
    if message:
        head, _, text = message.partition(":")
        src, _, rest = head.partition(">")
        dst, *digis = rest.split(",")
        return src, dst, digis, text
    return src, dst, [], text or ""


def g3ruh_table(message="", src=None, dst=None, text=None, txdelay_ms=100.0, tail_flags=12,
                deviation_hz=3000.0, ramp_ms=None):
    """A 9600 bd G3RUH AX.25 UI frame ("SRC>DST[,DIGI...]:text" or kwargs):
    `txdelay_ms` of flags, the HDLC frame, `tail_flags` flags, NRZI then the
    G3RUH scrambler; scrambled 1 = tone 1 = +`deviation_hz`, 0 = tone 0 =
    -deviation (`audio_hz` -3000: the channel centre on the dial; G3RUH is
    polarity-blind). A raised-cosine transition of one bit stands in for
    the modem's raised-cosine filter."""
    src, dst, digis, text = _ax25_args(message, src, dst, text)
    frame = ax25_ui_frame(src, dst, text, digis)
    n_pre = max(1, int(round(txdelay_ms / 1000 * 9600 / 8)))
    bits = g3ruh_scramble(nrzi(hdlc_bits(frame, n_pre, tail_flags)))
    unit_ns = round(1e9 / 9600)
    if ramp_ms is None:
        ramp_ms = 1000 / 9600
    msg = f"{src.upper()}>{','.join([dst.upper()] + [d.upper() for d in digis])}:{text}"
    return core.Table("g3ruh", bits, [1] * len(bits), round(unit_ns / 1000),
                      round(2 * deviation_hz * 1000), ramp_ms, 0.0, 0.0, msg, -deviation_hz,
                      unit_ns=unit_ns, path="fast", ramp_shape="cosine")


# ---- RTTY, faster ----------------------------------------------------------

def rtty_fast_table(text, baud=75.0, shift_hz=170, ramp_ms=None, **kw):
    """core.rtty_table at 75 / 100 bd (or any), 170 or 850 Hz shift, with the
    DSP's raised-cosine transitions (a fifth of a bit) and the exact unit.
    Mark idles around the text, so the mean is not 0: on an AC-coupled
    lever the low corner must be well under 1 Hz (see the test)."""
    if ramp_ms is None:
        ramp_ms = 200.0 / baud
    t = core.rtty_table(text, baud=baud, shift_hz=shift_hz, ramp_ms=ramp_ms, **kw)
    name = f"rtty{baud:g}" + ("" if shift_hz == 170 else f"-{shift_hz:g}")
    return dataclasses.replace(t, mode=name, unit_ns=round(1e9 / baud / 2), path="any",
                               ramp_shape="cosine")


# ---- FSK441 ----------------------------------------------------------------

# WSJT's FSK441 alphabet (WSJT abc441.f90, data c): a character's code is
# its index here, sent as three base-4 digits, MSB first, tone = digit. The
# blanks at 0, 21 and 42 (and 48..63) are unused codes (000, 111, 222 would
# be one long tone); the space is code 15. Checked against MSHV's
# lookup_FSK441_TXRX (LZ2HV/MSHV src/config_msg_all.h), indexed by ASCII.
FSK441_CHARS = " 123456789.,?/# $ABCD FGHIJKLMNOPQRSTUVWXY 0EZ*!"
FSK441_SPACE = 15
FSK441_UNUSED = (0, 21, 42)
FSK441_BAUD = 441


def fsk441_code(ch):
    """A character's FSK441 code; unknown characters become spaces."""
    i = FSK441_CHARS.find(ch.upper())
    return FSK441_SPACE if ch == " " or i <= 0 or i in FSK441_UNUSED else i


def fsk441_tones(text):
    """3 tones a character (WSJT abc441): the code in base 4, MSB first."""
    tones = []
    for ch in text:
        i = fsk441_code(ch)
        tones += [i >> 4, (i >> 2) & 3, i & 3]
    return tones


def fsk441_table(text, period=30.0, ramp_ms=0.3, audio_hz=882.0, repeat=None):
    """FSK441: 441 bd, 4 tones 441 Hz apart (882..2205 Hz audio), the
    message (a space added to part the copies) repeated for the period. Tone 0
    at 882 Hz (WSJT: tone = (digit + 2) * 11025 / 25). Needs the fast lever."""
    text = text.upper() if text.endswith(" ") else text.upper() + " "
    tones = fsk441_tones(text)
    if repeat is None:
        repeat = max(1, int(period * FSK441_BAUD / len(tones)))
    unit_ns = round(1e9 / FSK441_BAUD)
    return core.Table("fsk441", tones, [1] * len(tones), round(unit_ns / 1000), 441000,
                      ramp_ms, float(period), 0.0, text, audio_hz, unit_ns=unit_ns,
                      path="fast", repeat=repeat, ramp_shape="cosine")


def mean_offset_hz(table):
    """The table's time-weighted mean offset from tone 0 (Hz). An AC-coupled
    (fast) lever holds the carrier's mean at its rest frequency, so tone 0
    lands this far below the rest: the host tunes the rest carrier to tone 0
    + this. PSK31's is 0 (alternating pulses); see the test for the rest."""
    w = np.asarray(table.units, dtype=float)
    lv = np.array([table.offset_mhz(t) for t in table.tones], dtype=float)
    return float(np.sum(lv * w) / w.sum() / 1000)


# ---- APRS: AX.25 on 1200 bd AFSK (Bell 202) -------------------------------------

AFSK_MARK_HZ = 1200.0      # a 1 after NRZI (Bell 202, as direwolf / APRS 1.0.1)
AFSK_SPACE_HZ = 2200.0
AFSK_LEVELS = 128          # the DSP's FSK feature 2


def aprs_position(lat, lon, symbol="/>", comment=""):
    """An APRS position report's information field without timestamp,
    "!DDMM.mmN/DDDMM.mmW>comment" (APRS 1.0.1 ch. 8): `symbol` is the table
    character and the symbol code."""
    ns, ew = ("N" if lat >= 0 else "S"), ("E" if lon >= 0 else "W")
    lat, lon = abs(lat), abs(lon)
    la = f"{int(lat):02d}{(lat - int(lat)) * 60:05.2f}{ns}"
    lo = f"{int(lon):03d}{(lon - int(lon)) * 60:05.2f}{ew}"
    return f"!{la}{symbol[0]}{lo}{symbol[1]}{comment}"


def aprs_frame_text(message="", source=None, dest="APRS", path="WIDE1-1", lat=None, lon=None,
                    symbol="/>", comment="", status=None):
    """The TNC2 form "SRC>DEST,PATH:info" of an APRS packet: `message` as it is
    when it has the SRC>...: header, else the information field (text) from
    `source`; or a position (lat / lon, comment) or a status (">text")."""
    if message and ">" in message.split(":", 1)[0] and ":" in message:
        return message
    if source is None:
        raise ValueError("APRS needs the source callsign (--source), or a whole "
                         "\"SRC>APRS,PATH:info\" message")
    if lat is not None and lon is not None:
        info = aprs_position(lat, lon, symbol, comment or message or "")
    elif status is not None:
        info = ">" + status
    else:
        info = message or ""
    hops = [p for p in (path or "").split(",") if p]
    return f"{source.upper()}>{','.join([dest.upper()] + [h.upper() for h in hops])}:{info}"


def afsk1200_table(message="", source=None, dest="APRS", path="WIDE1-1", lat=None, lon=None,
                   symbol="/>", comment="", status=None, txdelay_ms=300.0, tail_flags=4,
                   deviation_hz=3000.0, sample_rate=12000, emphasis_db=0.0):
    """An APRS / AX.25 UI frame on 1200 bd Bell 202 AFSK as an FM carrier's
    deviation, sampled for the DSP's FSK player: `txdelay_ms` of flags (300
    ms), the HDLC frame (FCS, bit stuffing), `tail_flags` flags, NRZI, then a
    phase-continuous tone (1200 Hz mark for a 1, 2200 Hz space) whose
    deviation is sampled at `sample_rate` (12000: one DSP period of 4 / 48000
    s) onto 128 evenly spaced levels across +-`deviation_hz`. The DSP's
    raised-cosine transition, one period long, interpolates between samples.
    `emphasis_db` lifts the space tone, for receivers that de-emphasise.
    audio_hz is -deviation: the channel centre (the mean, AFSK being
    balanced) sits on the dial."""
    tnc2 = aprs_frame_text(message, source, dest, path, lat, lon, symbol, comment, status)
    src, dst, digis, text = _ax25_args(tnc2, None, None, None)
    frame = ax25_ui_frame(src, dst, text, digis)
    n_pre = max(1, int(round(txdelay_ms / 1000 * 1200 / 8)))
    bits = nrzi(hdlc_bits(frame, n_pre, tail_flags))
    spb = sample_rate / 1200.0
    n = int(np.ceil(len(bits) * spb))
    k = np.minimum((np.arange(n) / spb).astype(int), len(bits) - 1)
    lvl = np.array(bits)[k]
    f = np.where(lvl == 1, AFSK_MARK_HZ, AFSK_SPACE_HZ)
    amp = np.where(lvl == 1, 1.0, 10 ** (emphasis_db / 20))
    amp = amp / amp.max()
    ph = 2 * np.pi * np.cumsum(f) / sample_rate
    x = amp * np.sin(ph)
    idx = np.clip(np.round((x + 1) / 2 * (AFSK_LEVELS - 1)), 0, AFSK_LEVELS - 1).astype(int)
    levels = [round((-1 + 2 * i / (AFSK_LEVELS - 1)) * deviation_hz * 1000)
              for i in range(AFSK_LEVELS)]
    levels = [v - levels[0] for v in levels]
    unit_ns = round(1e9 / sample_rate)
    return core.Table("aprs", idx.tolist(), [1] * n, round(unit_ns / 1000), 0, unit_ns / 1e6,
                      0.0, 0.0, tnc2, -deviation_hz, levels_mhz=levels, unit_ns=unit_ns,
                      path="fast", ramp_shape="cosine")


# ---- by name -----------------------------------------------------------------

MODES = ("ft4", "wspr", "msk144", "aprs", "afsk1200", "pocsag512", "pocsag1200",
         "pocsag2400", "pocsag",
         "psk31", "g3ruh", "rtty75", "rtty100", "rtty75-850", "rtty100-850", "rtty-850",
         "fsk441")


def make_table(mode, message, **kw):
    """A table by mode name (MODES); KeyError for a mode not here."""
    m = mode.lower()
    if m == "ft4":
        return ft4_table(message, **kw)
    if m == "wspr":
        return wspr_table(message, **kw)
    if m == "msk144":
        return msk144_table(message, **kw)
    mm = re.fullmatch(r"pocsag(512|1200|2400)?", m)
    if mm:
        if mm.group(1):
            kw["baud"] = int(mm.group(1))
        return pocsag_table(message, **kw)
    if m in ("psk31", "bpsk31"):
        return psk31_table(message, **kw)
    if m in ("g3ruh", "ax25-9600", "9600"):
        return g3ruh_table(message, **kw)
    if m in ("aprs", "afsk1200", "ax25-1200", "1200"):
        return afsk1200_table(message, **kw)
    mm = re.fullmatch(r"rtty(\d+(?:\.\d+)?)?(?:-(\d+))?", m)
    if mm and (mm.group(1) or mm.group(2)):
        kw.setdefault("baud", float(mm.group(1) or 45.45))
        kw.setdefault("shift_hz", int(mm.group(2) or 170))
        return rtty_fast_table(message, **kw)
    if m == "fsk441":
        return fsk441_table(message, **kw)
    raise KeyError(mode)
