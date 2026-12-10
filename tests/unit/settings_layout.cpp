/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" {
#include "core/settings.h"
}

/*
 * The settings are stored as they sit in memory, so their layout is part of
 * what a radio reads back after an update. The DMR settings come after the
 * callsign and the word of common bit fields, in four bytes of ID, four of
 * destination and one byte of bit fields, so adding one in a spare bit leaves
 * the rest where it was. The P25 settings follow them.
 */
static_assert(offsetof(struct settings, dmr_id)
                  == offsetof(struct settings, callsign)
                         + sizeof(settings::callsign) + sizeof(uint32_t),
              "the DMR settings follow the common bit fields");
static_assert(offsetof(struct settings, dmr_talkgroup)
                  == offsetof(struct settings, dmr_id) + sizeof(uint32_t),
              "the DMR destination follows the DMR ID");
static_assert(offsetof(struct settings, p25_srcId)
                  == offsetof(struct settings, dmr_talkgroup) + sizeof(uint32_t)
                         + 1,
              "the DMR bit fields take a single byte before the P25 settings");

/* The byte holding the DMR bit fields, as stored. */
static uint8_t dmrFlags(const struct settings &s)
{
    uint8_t b;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s)
               + offsetof(struct settings, p25_srcId) - 1,
           1);
    return b;
}

TEST_CASE("Settings keep each DMR bit field in its place", "[settings]")
{
    struct settings s;
    memset(&s, 0, sizeof(s));

    s.dmr_colorcode = 0x0F;
    REQUIRE(dmrFlags(s) == 0x0F);
    s.dmr_colorcode = 0;

    s.dmr_timeslot = 1;
    REQUIRE(dmrFlags(s) == 0x10);
    s.dmr_timeslot = 0;

    s.dmr_rx_promisc = 1;
    REQUIRE(dmrFlags(s) == 0x20);
    s.dmr_rx_promisc = 0;

    s.dmr_private_call = 1;
    REQUIRE(dmrFlags(s) == 0x40);
    s.dmr_private_call = 0;

    s.dmr_alias_off = 1;
    REQUIRE(dmrFlags(s) == 0x80);
}

TEST_CASE("Settings keep the P25 call type in a spare bit", "[settings]")
{
    struct settings s;
    memset(&s, 0, sizeof(s));

    s.p25_private_call = 1;
    uint8_t b;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s)
               + offsetof(struct settings, p25_nac) + sizeof(uint16_t),
           1);
    REQUIRE(b == 0x02);
    REQUIRE(default_settings.p25_private_call == 0);
    REQUIRE(settings_p25DstMax(&s) == P25_UNIT_ID_MAX);
    s.p25_private_call = 0;
    REQUIRE(settings_p25DstMax(&s) == P25_TALKGROUP_MAX);
}

TEST_CASE("Settings default to DMR group calls", "[settings]")
{
    REQUIRE(default_settings.dmr_private_call == 0);
    REQUIRE(default_settings.dmr_talkgroup == 9);
}

/*
 * The talker alias bit was spare and stored as 0, so it is set to leave the
 * alias out: settings saved before it existed keep sending the alias.
 */
TEST_CASE("Settings default to sending the DMR talker alias", "[settings]")
{
    REQUIRE(default_settings.dmr_alias_off == 0);
}
