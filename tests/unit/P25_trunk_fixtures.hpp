/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_TRUNK_FIXTURES_H
#define P25_TRUNK_FIXTURES_H

/*
 * Synthetic trunking signalling blocks for the P25 trunking tests, built
 * from field values with made-up identities: never captured off the air.
 * The CRC octets are left zero; DataUnit::writeBlock() fills them in when
 * a block goes into a TSDU.
 */

#include <array>
#include <cstddef>
#include <cstdint>

#include "protocols/P25/Tsbk.hpp"

namespace P25Fixture
{

static constexpr uint32_t WACN = 0xABCDE;   ///< Made-up WACN.
static constexpr uint16_t SYS_ID = 0x123;   ///< Made-up system.
static constexpr uint16_t NAC = 0x293;      ///< Made-up NAC.
static constexpr uint8_t RFSS = 1;          ///< Made-up RFSS.
static constexpr uint8_t SITE = 2;          ///< Made-up site.
static constexpr uint8_t IDEN = 1;          ///< Identifier of the plan.
static constexpr uint32_t BASE = 440000000; ///< Its base, 440 MHz.
static constexpr uint32_t SPACING = 6250;   ///< Its spacing.
static constexpr uint16_t CC = 0x1010;      ///< Control channel, 440.1 MHz.
static constexpr uint16_t VC_A = 0x1020;    ///< Voice channel, 440.2 MHz.
static constexpr uint16_t VC_B = 0x1030;    ///< Voice channel, 440.3 MHz.
static constexpr uint16_t ALT = 0x1040;     ///< Secondary CC, 440.4 MHz.
static constexpr uint16_t TG_A = 100;       ///< A talkgroup.
static constexpr uint16_t TG_B = 200;       ///< Another talkgroup.
static constexpr uint32_t UNIT_A = 1001;    ///< A unit.
static constexpr uint32_t UNIT_B = 1002;    ///< Another unit.

/// Service options of a clear call, priority 4.
static constexpr uint8_t CLEAR = 0x04;
/// Service options of an encrypted call, priority 4.
static constexpr uint8_t ENCRYPTED = 0x44;

using Block = std::array<uint8_t, 12>;

static inline Block block(const uint8_t opcode)
{
    Block b = {};
    b[0] = 0x80 | opcode;
    return b;
}

static inline void put16(Block &b, const size_t at, const uint32_t v)
{
    b[at] = (v >> 8) & 0xFF;
    b[at + 1] = v & 0xFF;
}

static inline void put24(Block &b, const size_t at, const uint32_t v)
{
    b[at] = (v >> 16) & 0xFF;
    put16(b, at + 1, v);
}

/**
 * Outbound frequency of a channel of the made-up plan.
 */
static inline uint32_t frequency(const uint16_t channel)
{
    return BASE + ((channel & 0x0FFF) * SPACING);
}

/**
 * IDEN_UP_VU: identifier IDEN on BASE, SPACING apart, +5 MHz inbound.
 */
static inline Block identifier(const uint8_t iden = IDEN,
                               const uint32_t base = BASE)
{
    const uint32_t steps = 5000000 / SPACING;
    const uint32_t spacing = SPACING / 125;
    Block b = block(P25::Tsbk::IDEN_UP_VU);
    b[2] = (iden << 4) | 0x05;
    b[3] = 0x80 | ((steps >> 6) & 0x7F);
    b[4] = ((steps & 0x3F) << 2) | ((spacing >> 8) & 0x03);
    b[5] = spacing & 0xFF;
    put16(b, 6, (base / 5) >> 16);
    put16(b, 8, base / 5);
    return b;
}

static inline Block networkStatus()
{
    Block b = block(P25::Tsbk::NET_STS_BCST);
    b[2] = 0x01;
    put24(b, 3, (WACN << 4) | (SYS_ID >> 8));
    b[6] = SYS_ID & 0xFF;
    put16(b, 7, CC);
    b[9] = 0x60;
    return b;
}

static inline Block rfssStatus()
{
    Block b = block(P25::Tsbk::RFSS_STS_BCST);
    b[2] = 0x01;
    put16(b, 3, 0x1000 | SYS_ID);
    b[5] = RFSS;
    b[6] = SITE;
    put16(b, 7, CC);
    b[9] = 0x60;
    return b;
}

static inline Block secondary()
{
    Block b = block(P25::Tsbk::SCCB);
    b[2] = RFSS;
    b[3] = SITE;
    put16(b, 4, ALT);
    b[6] = 0x04;
    put16(b, 7, ALT);
    b[9] = 0x04;
    return b;
}

static inline Block groupGrant(const uint16_t channel, const uint16_t group,
                               const uint32_t source,
                               const uint8_t options = CLEAR)
{
    Block b = block(P25::Tsbk::GRP_V_CH_GRANT);
    b[2] = options;
    put16(b, 3, channel);
    put16(b, 5, group);
    put24(b, 7, source);
    return b;
}

static inline Block groupUpdate(const uint16_t ch1, const uint16_t group1,
                                const uint16_t ch2, const uint16_t group2)
{
    Block b = block(P25::Tsbk::GRP_V_CH_GRANT_UPDT);
    put16(b, 2, ch1);
    put16(b, 4, group1);
    put16(b, 6, ch2);
    put16(b, 8, group2);
    return b;
}

static inline Block unitGrant(const uint16_t channel, const uint32_t target,
                              const uint32_t source)
{
    Block b = block(P25::Tsbk::UU_V_CH_GRANT);
    put16(b, 2, channel);
    put24(b, 4, target);
    put24(b, 7, source);
    return b;
}

/**
 * SYNC_BCST: 2026-01-02 03:04:05 UTC.
 */
static inline Block sync()
{
    const uint32_t year = 26, month = 1, day = 2, hour = 3, minute = 4;
    const uint32_t slots = (5 * 8000) / 60 + 1;
    Block b = block(P25::Tsbk::SYNC_BCST);
    b[3] = 0x04;
    b[5] = (year << 1) | (month >> 3);
    b[6] = ((month & 0x07) << 5) | day;
    b[7] = (hour << 3) | (minute >> 3);
    b[8] = ((minute & 0x07) << 5) | (slots >> 8);
    b[9] = slots & 0xFF;
    return b;
}

} // namespace P25Fixture

#endif // P25_TRUNK_FIXTURES_H
