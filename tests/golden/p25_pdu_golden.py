#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
# SPDX-FileCopyrightText: NICTA/CVL, op25 p25craft.py
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Golden-vector generator for the OpenRTX P25 packet-data classes.
#
# The trellis / interleave / CRC / header-builder functions below are quoted
# (with printing removed) from op25's p25craft.py transmitter toolkit
# (Copyright NICTA/CVL, GPLv3+), fetched at boatbod/op25 commit
# 0fff0311c1fe6712bd5535f14a9265bd461e4e6a:
#   op25/gr-op25_repeater/apps/tx/p25craft.py
# Run from the repo root:
#   python3 tests/golden/p25_pdu_golden.py
# and paste the emitted arrays into the unit tests as INDEPENDENT vectors:
# the C++ encoder/decoder must agree with the reference generator, not only
# with each other (a self-paired round trip proves consistency, not
# correctness).
#

def split_dibits(n, count):
    output = []
    for i in range(count):
        output.append((n >> ((count - i - 1) * 2)) & 3)
    return output

def combine_dibits(input):
    n = 0
    for i in input:
        n = (n << 2) | i
    return n

def data_interleave(input):
    assert len(input) == 98
    output = []
    for j in range(0, 97, 8):
        output.extend(input[j:j+2])
    for i in range(2, 7, 2):
        for j in range(0, 89, 8):
            output.extend(input[i+j:i+j+2])
    return output

def trellis_1_2_encode(input):
    input = list(input)
    input.append(0)
    output = []
    state = 0
    table = (
        ((0, 2), (3, 0), (0, 1), (3, 3)),
        ((3, 2), (0, 0), (3, 1), (0, 3)),
        ((2, 1), (1, 3), (2, 2), (1, 0)),
        ((1, 1), (2, 3), (1, 2), (2, 0)))
    for i in range(len(input)):
        output.extend(table[state][input[i]])
        state = input[i]
    return output

def crc_ccitt(data):
    g = (1 << 12) | (1 << 5) | 1
    crc = 0
    for i in range(79, -1, -1):
        crc <<= 1
        if (((crc >> 16) ^ (data >> i)) & 1):
            crc ^= g
    crc = (crc & 0xffff) ^ 0xffff
    return crc

def crc_32(data, length):
    g = 0x04c11db7
    crc = 0
    for i in range(length - 1, -1, -1):
        crc <<= 1
        if (((crc >> 32) ^ (data >> i)) & 1):
            crc ^= g
    crc = (crc & 0xffffffff) ^ 0xffffffff
    return crc

def crc_9(serial, data):
    data |= (serial << 128)
    g = (1 << 6) | (1 << 4) | (1 << 3) | 1
    crc = 0
    for i in range(134, -1, -1):
        crc <<= 1
        if (((crc >> 9) ^ (data >> i)) & 1):
            crc ^= g
    crc = (crc & 0x1ff) ^ 0x1ff
    return crc

# construct_upduh / construct_cpduh from p25craft.py, printing removed.
# 96-bit header, bit0 = LAST transmitted bit (LSB of the 12 octets).
def upduh(io, sapid, mfid, llid, btf, poc, dho, fmf=1):
    duformat = 0x15
    hdr = io << 93
    hdr |= duformat << 88
    hdr |= 0x3 << 86
    hdr |= sapid << 80
    hdr |= mfid << 72
    hdr |= llid << 48
    hdr |= fmf << 47
    hdr |= btf << 40
    hdr |= poc << 32
    hdr |= dho << 16
    hdr |= crc_ccitt(hdr >> 16)
    return hdr

def cpduh(io, sapid, mfid, llid, btf, poc, syn, ns, fsnf, dho):
    duformat = 0x16
    hdr = io << 93
    hdr |= duformat << 88
    hdr |= 1 << 94          # A/N
    hdr |= 0x3 << 86
    hdr |= sapid << 80
    hdr |= mfid << 72
    hdr |= llid << 48
    hdr |= 0x1 << 47
    hdr |= btf << 40
    hdr |= poc << 32
    hdr |= syn << 31
    hdr |= ns << 28
    hdr |= fsnf << 24
    hdr |= dho << 16
    hdr |= crc_ccitt(hdr >> 16)
    return hdr

def emit(name, data, comment=None):
    if comment:
        print("// " + comment)
    print("static const uint8_t %s[] = {" % name)
    for i in range(0, len(data), 12):
        print("    " + ", ".join("0x%02x" % b for b in data[i:i+12]) + ",")
    print("};\n")

def main():
    emit("golden_pdu_header_ea",
         upduh(1, 0x1f, 0x00, 0x123456, 2, 3, 14).to_bytes(12, "big"),
         "unconfirmed U-PDU, EA SAP, I/O=1, LLID=0x123456, BTF=2, POC=3, DHO=14")
    emit("golden_pdu_header_bcast",
         upduh(1, 0x04, 0x00, 0xFFFFFF, 0, 0, 2).to_bytes(12, "big"),
         "unconfirmed, SAP=4 packet data, LLID broadcast, BTF=0, DHO=2")
    emit("golden_pdu_header_conf",
         cpduh(1, 0x1f, 0x00, 0x000001, 127, 11, 0, 5, 8, 14).to_bytes(12, "big"),
         "confirmed, BTF=127, POC=11, N(S)=5, FSNF=8 (last frag of 8), DHO=14")

    # Second header (BAAA-B 5.7 extended addressing): header format, I/O=0,
    # LLID field carries the SOURCE, SAP field carries the inner SAP,
    # octets 6-9 unused (zero, FMF included).
    emit("golden_pdu_second_header",
         upduh(0, 0x04, 0x00, 0x654321, 0, 0, 0, fmf=0).to_bytes(12, "big"),
         "EA second header: source LLID=0x654321, inner SAP=4")

    # Trellis + interleave golden: 12 info octets -> 98 channel dibits.
    # Emitted as ONE SYMBOL VALUE (0..3) PER ENTRY, interleaved order,
    # matching the OpenRTX coded-dibit arrays (which pack two dibits per
    # octet; the test unpacks before comparing).
    info = bytes(range(12))
    dibits = split_dibits(int.from_bytes(info, "big"), 48)
    interleaved = data_interleave(trellis_1_2_encode(dibits))
    assert len(interleaved) == 98
    emit("golden_trellis_interleaved", interleaved,
         "trellis_1_2 + data_interleave of info octets 0x00..0x0b: 98 "
         "dibit values, interleaved order")

    # CRC goldens
    h = upduh(1, 0x1f, 0x00, 0x123456, 2, 3, 14)
    print("// crc_ccitt(10 octets of golden_pdu_header_ea): 0x%04x\n"
          % crc_ccitt(h >> 16))
    payload = b"openrtx p25 text golden payload"
    print("// crc_32(%r): 0x%08x\n"
          % (payload, crc_32(int.from_bytes(payload, "big"), len(payload) * 8)))
    print("// crc_9(serial=7, 16 octets 00..0f): 0x%03x\n"
          % crc_9(7, int.from_bytes(bytes(range(16)), "big")))

if __name__ == "__main__":
    main()
