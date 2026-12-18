/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/Golay24128.h"
#include "protocols/P25/P25Utils.h"
#include "protocols/P25/RS241213.h"
#include <cstring>

using namespace P25;

/// Bits of data a Golay (24,12) codeword carries.
static constexpr unsigned GOLAY_DATA_BITS = 12;
/// Octets of a Golay (24,12) codeword.
static constexpr size_t GOLAY_BYTES = 3;

static uint16_t read16(const uint8_t *p)
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

static uint32_t read24(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 16) | (p[1] << 8) | p[2];
}

static unsigned readBits(const uint8_t *in, const size_t pos, const unsigned n)
{
    unsigned v = 0;
    for (unsigned i = 0; i < n; i++) {
        const size_t b = pos + i;
        v = (v << 1) | ((in[b / 8] >> (7 - (b % 8))) & 0x01);
    }

    return v;
}

static void writeBits(uint8_t *out, const size_t pos, const unsigned n,
                      const unsigned v)
{
    for (unsigned i = 0; i < n; i++) {
        const size_t b = pos + i;
        const uint8_t mask = 0x80 >> (b % 8);
        if ((v >> (n - 1 - i)) & 0x01)
            out[b / 8] |= mask;
        else
            out[b / 8] &= ~mask;
    }
}

LinkControl::LinkControl() :
    targetId(0), sourceId(0), opts(Tsbk::options(0)), type(Kind::NONE)
{
    memset(&calls, 0, sizeof(calls));
}

LinkControl::~LinkControl()
{
}

bool LinkControl::decode(const uint8_t *octets)
{
    type = Kind::NONE;
    targetId = 0;
    sourceId = 0;
    opts = Tsbk::options(0);
    memset(&calls, 0, sizeof(calls));

    const uint8_t lcf = octets[0];
    const uint8_t mfid = octets[1];
    const bool standard = (mfid == MFID_STANDARD)
                       || (mfid == MFID_STANDARD_ALT);

    switch (lcf) {
        case GRP_V_CH_USR:
            if (standard == false)
                return false;
            type = Kind::GROUP_VOICE;
            opts = Tsbk::options(octets[2]);
            targetId = read16(octets + 4);
            sourceId = read24(octets + 6);
            break;

        case UU_V_CH_USR:
            if (standard == false)
                return false;
            type = Kind::UNIT_VOICE;
            opts = Tsbk::options(octets[2]);
            targetId = read24(octets + 3);
            sourceId = read24(octets + 6);
            break;

        case GRP_V_CH_UPDT:
            type = Kind::GROUP_UPDATE;
            calls.channel[0] = read16(octets + 1);
            calls.group[0] = read16(octets + 3);
            calls.channel[1] = read16(octets + 5);
            calls.group[1] = read16(octets + 7);
            calls.count = ((calls.channel[0] == calls.channel[1])
                           && (calls.group[0] == calls.group[1])) ?
                              1 :
                              2;
            break;

        case GRP_V_CH_UPDT_EXP:
            type = Kind::GROUP_UPDATE;
            calls.options = Tsbk::options(octets[1]);
            calls.explicitOptions = true;
            calls.group[0] = read16(octets + 2);
            calls.channel[0] = read16(octets + 4);
            calls.count = 1;
            break;

        case CALL_TERM:
            type = Kind::CALL_TERMINATION;
            targetId = read24(octets + 6);
            break;

        default:
            return false;
    }

    return true;
}

bool LinkControl::fromTdulc(const uint8_t *unit, uint8_t *octets)
{
    // Twelve extended Golay codewords, the status symbols left out
    uint8_t raw[TDULC_CODEWORDS * GOLAY_BYTES];
    CP25Utils::decode(unit, raw, TDULC_START, TDULC_STOP);

    uint8_t rs[RS_BYTES];
    for (size_t i = 0; i < TDULC_CODEWORDS; i++) {
        const unsigned data = CGolay24128::decode24128(raw + (i * GOLAY_BYTES));
        writeBits(rs, i * GOLAY_DATA_BITS, GOLAY_DATA_BITS, data);
    }

    CRS241213 code;
    if (code.decode(rs) == false)
        return false;

    memcpy(octets, rs, BYTES);
    return true;
}

void LinkControl::toTdulc(const uint8_t *octets, uint8_t *unit)
{
    uint8_t rs[RS_BYTES] = {};
    memcpy(rs, octets, BYTES);

    CRS241213 code;
    code.encode(rs);

    uint8_t raw[TDULC_CODEWORDS * GOLAY_BYTES];
    for (size_t i = 0; i < TDULC_CODEWORDS; i++) {
        const unsigned data = readBits(rs, i * GOLAY_DATA_BITS,
                                       GOLAY_DATA_BITS);
        const unsigned word = CGolay24128::encode24128(data);
        uint8_t *w = raw + (i * GOLAY_BYTES);
        w[0] = (word >> 16) & 0xFF;
        w[1] = (word >> 8) & 0xFF;
        w[2] = word & 0xFF;
    }

    CP25Utils::encode(raw, unit, TDULC_START, TDULC_STOP);
}
