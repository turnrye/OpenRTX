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
 * M17 ones, in four bytes of ID, four of destination and one byte of bit
 * fields, so adding one in a spare bit leaves the rest where it was. The P25
 * settings follow them.
 */
static_assert(offsetof(settings_t, dmr_id)
                  == offsetof(settings_t, M17_meta_text)
                         + sizeof(settings_t::M17_meta_text),
              "the DMR settings follow the last of the other settings");
static_assert(offsetof(settings_t, dmr_talkgroup)
                  == offsetof(settings_t, dmr_id) + sizeof(uint32_t),
              "the DMR destination follows the DMR ID");
static_assert(offsetof(settings_t, p25_srcId)
                  == offsetof(settings_t, dmr_talkgroup) + sizeof(uint32_t) + 1,
              "the DMR bit fields take a single byte before the P25 settings");

/* The byte holding the DMR bit fields, as stored. */
static uint8_t dmrFlags(const settings_t &s)
{
    uint8_t b;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s)
               + offsetof(settings_t, p25_srcId) - 1,
           1);
    return b;
}

TEST_CASE("Settings keep each DMR bit field in its place", "[settings]")
{
    settings_t s;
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

/*
 * The retired P25 call type keeps its bit, so the emergency state after it
 * stays where saved settings have it.
 */
TEST_CASE("Settings keep the retired P25 call type bit", "[settings]")
{
    settings_t s;
    memset(&s, 0, sizeof(s));

    s._p25_retired = 1;
    uint8_t b;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s) + offsetof(settings_t, p25_nac)
               + sizeof(uint16_t),
           1);
    REQUIRE(b == 0x02);
    REQUIRE(default_settings._p25_retired == 0);

    s._p25_retired = 0;
    s.p25_emergency = 1;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s) + offsetof(settings_t, p25_nac)
               + sizeof(uint16_t),
           1);
    REQUIRE(b == 0x04);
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

/*
 * The private call settings are appended after the transmit timeout, in one
 * byte: settings saved before them read back with it set to whatever was
 * there, which the state checks.
 */
static_assert(offsetof(settings_t, tx_timeout) + 2 == sizeof(settings_t),
              "the private call settings take the last byte");

TEST_CASE("Settings default to a 10 s call hang time, answering calls",
          "[settings]")
{
    REQUIRE(default_settings.call_hang * CALL_HANG_STEP_S == 10);
    REQUIRE(default_settings.call_answer_off == 0);
    REQUIRE(default_settings._call_reserved == 0);
}
