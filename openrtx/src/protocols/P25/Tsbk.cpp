/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/Tsbk.hpp"
#include <cstring>

using namespace P25;

/*
 * Units of the identifier updates: the base frequency counts steps of 5 Hz,
 * the spacing steps of 125 Hz; the transmit offset of IDEN_UP counts steps
 * of 250 kHz, the one of the VHF/UHF and TDMA updates channel spacings.
 */
static constexpr uint32_t BASE_STEP_HZ = 5;
static constexpr uint32_t SPACING_STEP_HZ = 125;
static constexpr int32_t OFFSET_STEP_HZ = 250000;

/*
 * Microslots of the synchronisation broadcast: 7.5 ms each, 8000 a minute.
 */
static constexpr uint32_t MICROSLOTS_PER_MINUTE = 8000;
static constexpr uint32_t SECONDS_PER_MINUTE = 60;
static constexpr uint16_t SYNC_YEAR_BASE = 2000;

static uint16_t read16(const uint8_t *p)
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

static uint32_t read24(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 16) | (p[1] << 8) | p[2];
}

static uint32_t read32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8)
         | p[3];
}

/*
 * Service options octet: emergency, protected, duplex, packet mode, a
 * reserved bit and the priority.
 */
static Tsbk::ServiceOptions serviceOptions(const uint8_t octet)
{
    Tsbk::ServiceOptions opts;
    opts.emergency = (octet >> 7) & 0x01;
    opts.encrypted = (octet >> 6) & 0x01;
    opts.duplex = (octet >> 5) & 0x01;
    opts.packet = (octet >> 4) & 0x01;
    opts._reserved = 0;
    opts.priority = octet & 0x07;
    return opts;
}

Tsbk::Tsbk() : type(Kind::NONE), op(0)
{
    memset(&msg, 0, sizeof(msg));
}

Tsbk::~Tsbk()
{
}

bool Tsbk::decode(const uint8_t *octets)
{
    type = Kind::NONE;
    op = octets[0] & OPCODE_MASK;

    const uint8_t mfid = octets[1];
    if ((octets[0] & PROTECTED) != 0)
        return false;
    if ((mfid != MFID_STANDARD) && (mfid != MFID_STANDARD_ALT))
        return false;

    memset(&msg, 0, sizeof(msg));
    return decodeArgs(octets + ARGS_OFFSET);
}

bool Tsbk::decodeArgs(const uint8_t *args)
{
    switch (op) {
        case GRP_V_CH_GRANT:
            decodeGrant(args);
            break;

        case GRP_V_CH_GRANT_UPDT:
            decodeUpdate(args);
            break;

        case GRP_V_CH_GRANT_UPDT_EXP:
            decodeExplicitUpdate(args);
            break;

        case UU_V_CH_GRANT:
        case UU_V_CH_GRANT_UPDT:
            decodeUnitGrant(args);
            break;

        case ACK_RSP_FNE:
        case QUE_RSP:
        case DENY_RSP:
            decodeResponse(args);
            break;

        case IDEN_UP:
        case IDEN_UP_VU:
        case IDEN_UP_TDMA:
            decodeIdentifier(args);
            break;

        case NET_STS_BCST:
            decodeNetworkStatus(args);
            break;

        case RFSS_STS_BCST:
        case ADJ_STS_BCST:
            decodeSiteStatus(args);
            break;

        case SCCB:
            decodeSecondary(args, false);
            break;

        case SCCB_EXP:
            decodeSecondary(args, true);
            break;

        case SYNC_BCST:
            decodeSync(args);
            break;

        default:
            return false;
    }

    return true;
}

/*
 * Group voice channel grant: service options, channel, group, source.
 */
void Tsbk::decodeGrant(const uint8_t *args)
{
    type = Kind::GROUP_GRANT;
    msg.grant.options = serviceOptions(args[0]);
    msg.grant.channel = read16(args + 1);
    msg.grant.target = read16(args + 3);
    msg.grant.source = read24(args + 5);
}

/*
 * Unit to unit voice channel grant and its update: channel, target unit,
 * source unit. They carry no service options.
 */
void Tsbk::decodeUnitGrant(const uint8_t *args)
{
    type = Kind::UNIT_GRANT;
    msg.grant.channel = read16(args);
    msg.grant.target = read24(args + 2);
    msg.grant.source = read24(args + 5);
    msg.grant.update = (op == UU_V_CH_GRANT_UPDT);
}

/*
 * Group voice grant update: two channel and group pairs. A site with one
 * call to announce sends it twice.
 */
void Tsbk::decodeUpdate(const uint8_t *args)
{
    type = Kind::GROUP_UPDATE;
    msg.update.channel[0] = read16(args);
    msg.update.group[0] = read16(args + 2);
    msg.update.channel[1] = read16(args + 4);
    msg.update.group[1] = read16(args + 6);

    const bool same = (msg.update.channel[0] == msg.update.channel[1])
                   && (msg.update.group[0] == msg.update.group[1]);
    msg.update.count = same ? 1 : 2;
}

/*
 * Explicit group voice grant update: service options, a reserved octet,
 * the outbound and inbound channels, the group.
 */
void Tsbk::decodeExplicitUpdate(const uint8_t *args)
{
    type = Kind::GROUP_UPDATE;
    msg.update.options = serviceOptions(args[0]);
    msg.update.channel[0] = read16(args + 2);
    msg.update.group[0] = read16(args + 6);
    msg.update.count = 1;
    msg.update.explicitOptions = true;
}

/*
 * Acknowledge, queued and deny responses: the service requested in the low
 * six bits of the first octet, the reason code (none in an ACK), and the
 * target unit in the last three octets.
 */
void Tsbk::decodeResponse(const uint8_t *args)
{
    type = Kind::RESPONSE;
    msg.response.opcode = op;
    msg.response.serviceType = args[0] & OPCODE_MASK;
    msg.response.reason = (op == ACK_RSP_FNE) ? 0 : args[1];
    msg.response.target = read24(args + 5);
}

/*
 * Identifier updates: the identifier in the high nibble of the first
 * octet, then fields that differ by kind, and the spacing (10 bits) and
 * the base frequency (32 bits) in the last five octets.
 *
 * - IDEN_UP: bandwidth (9 bits), offset sign, offset (8 bits);
 * - IDEN_UP_VU: bandwidth (4 bits), offset sign, offset (13 bits);
 * - IDEN_UP_TDMA: channel type (4 bits), offset sign, offset (13 bits).
 *
 * A set sign bit is a positive offset.
 */
void Tsbk::decodeIdentifier(const uint8_t *args)
{
    type = Kind::IDENTIFIER;

    Identifier &id = msg.identifier;
    id.iden = args[0] >> 4;
    id.spacing = (((args[2] & 0x03) << 8) | args[3]) * SPACING_STEP_HZ;
    id.base = read32(args + 4) * BASE_STEP_HZ;
    id.tdma = (op == IDEN_UP_TDMA);
    id.type = id.tdma ? (args[0] & 0x0F) : 0;

    bool positive;
    int32_t offset;
    if (op == IDEN_UP) {
        positive = (args[1] & 0x04) != 0;
        const int32_t steps = ((args[1] & 0x03) << 6) | (args[2] >> 2);
        offset = steps * OFFSET_STEP_HZ;
    } else {
        positive = (args[1] & 0x80) != 0;
        const int32_t steps = ((args[1] & 0x7F) << 6) | (args[2] >> 2);
        offset = steps * static_cast<int32_t>(id.spacing);
    }

    id.txOffset = positive ? offset : -offset;
}

/*
 * Network status: LRA, WACN (20 bits), system (12 bits), control channel,
 * system service class.
 */
void Tsbk::decodeNetworkStatus(const uint8_t *args)
{
    type = Kind::NETWORK_STATUS;

    Status &st = msg.status;
    st.lra = args[0];
    st.wacn = read24(args + 1) >> 4;
    st.sysId = read16(args + 3) & 0x0FFF;
    st.channel = read16(args + 5);
    st.ssc = args[7];
}

/*
 * RFSS and adjacent status: LRA, flags (4 bits), system (12 bits), RFSS,
 * site, control channel, system service class.
 */
void Tsbk::decodeSiteStatus(const uint8_t *args)
{
    type = (op == ADJ_STS_BCST) ? Kind::ADJACENT : Kind::RFSS_STATUS;

    Status &st = msg.status;
    st.lra = args[0];
    st.sysId = read16(args + 1) & 0x0FFF;
    st.rfss = args[3];
    st.site = args[4];
    st.channel = read16(args + 5);
    st.ssc = args[7];
}

/*
 * Secondary control channel broadcasts: RFSS, site, then two channels each
 * followed by its service class; the explicit form gives one channel, its
 * inbound channel taking the second place.
 */
void Tsbk::decodeSecondary(const uint8_t *args, const bool explicitChannel)
{
    type = Kind::SECONDARY_CC;

    Secondary &sc = msg.secondary;
    sc.rfss = args[0];
    sc.site = args[1];
    sc.channel[0] = read16(args + 2);
    sc.channel[1] = read16(args + 5);
    sc.count = 2;
    if (explicitChannel || (sc.channel[0] == sc.channel[1]))
        sc.count = 1;
}

/*
 * Synchronisation broadcast, from its second octet: flags US, IST, MM and
 * the minute correction; the local time offset valid flag and offset; year
 * (7 bits), month (4), day (5), hour (5), minute (6), microslots (13). A
 * year of zero means the site sends no time.
 */
void Tsbk::decodeSync(const uint8_t *args)
{
    type = Kind::SYNC;

    Sync &s = msg.sync;
    const uint8_t year = args[3] >> 1;
    s.valid = (year != 0);
    s.external = ((args[1] >> 2) & 0x01) != 0;
    s.offsetValid = ((args[2] >> 6) & 0x01) != 0;

    const uint8_t lto = args[2] & 0x3F;
    const int8_t halfHours = static_cast<int8_t>(lto & 0x1F);
    s.localOffset = ((lto & 0x20) != 0) ? -halfHours : halfHours;

    s.year = SYNC_YEAR_BASE + year;
    s.month = ((args[3] & 0x01) << 3) | (args[4] >> 5);
    s.day = args[4] & 0x1F;
    s.hour = args[5] >> 3;
    s.minute = ((args[5] & 0x07) << 3) | (args[6] >> 5);

    const uint32_t slots = ((args[6] & 0x1F) << 8) | args[7];
    uint32_t second = (slots * SECONDS_PER_MINUTE) / MICROSLOTS_PER_MINUTE;
    if (second >= SECONDS_PER_MINUTE)
        second = SECONDS_PER_MINUTE - 1;
    s.second = static_cast<uint8_t>(second);
}
