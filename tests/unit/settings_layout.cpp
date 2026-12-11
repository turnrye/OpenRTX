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

/*
 * The retired P25 call type keeps its bit, so the emergency state after it
 * stays where saved settings have it.
 */
TEST_CASE("Settings keep the retired P25 call type bit", "[settings]")
{
    struct settings s;
    memset(&s, 0, sizeof(s));

    s._p25_retired = 1;
    uint8_t b;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s)
               + offsetof(struct settings, p25_nac) + sizeof(uint16_t),
           1);
    REQUIRE(b == 0x02);
    REQUIRE(default_settings._p25_retired == 0);

    s._p25_retired = 0;
    s.p25_emergency = 1;
    memcpy(&b,
           reinterpret_cast<const uint8_t *>(&s)
               + offsetof(struct settings, p25_nac) + sizeof(uint16_t),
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
 * The private call settings are appended after the transmit timeout and the
 * P25 trunking byte, in one byte: settings saved before them read back with
 * it set to whatever was there, which the state checks.
 */
static_assert(offsetof(struct settings, dstar_suffix)
                  == offsetof(struct settings, tx_timeout) + 3,
              "the private call settings take the byte after the trunking");

TEST_CASE("Settings default to a 10 s call hang time, answering calls",
          "[settings]")
{
    REQUIRE(default_settings.call_hang * CALL_HANG_STEP_S == 10);
    REQUIRE(default_settings.call_answer_off == 0);
    REQUIRE(default_settings._call_reserved == 0);
}

static_assert(offsetof(struct settings, tetra_issi)
                  == offsetof(struct settings, dstar_message)
                         + sizeof(settings::dstar_message),
              "the TETRA settings follow the D-STAR message");

TEST_CASE("Settings default to a D-STAR simplex call to all", "[settings]")
{
    REQUIRE(strcmp(default_settings.dstar_suffix, "") == 0);
    REQUIRE(strcmp(default_settings.dstar_ur, "CQCQCQ") == 0);
    REQUIRE(strcmp(default_settings.dstar_rpt1, "DIRECT") == 0);
    REQUIRE(strcmp(default_settings.dstar_rpt2, "DIRECT") == 0);
    REQUIRE(strcmp(default_settings.dstar_message, "OpenRTX") == 0);
}

static_assert(offsetof(struct settings, tetra_scan)
                  == offsetof(struct settings, tetra_mnc) + sizeof(uint16_t)
                         + 1,
              "the TETRA bit fields take a single byte, then the scan list");
static_assert(sizeof(struct settings)
                  == offsetof(struct settings, tetra_scan)
                         + (TETRA_SCAN_MAX * sizeof(uint32_t)),
              "the TETRA scan list is the end of the settings");

TEST_CASE("Settings keep each TETRA bit field in its place", "[settings]")
{
    struct settings s;
    memset(&s, 0, sizeof(s));
    const uint8_t *flags = reinterpret_cast<const uint8_t *>(&s)
                         + offsetof(struct settings, tetra_scan) - 1;

    s.tetra_direct = 1;
    REQUIRE(*flags == 0x01);
    s.tetra_private_call = 1;
    REQUIRE(*flags == 0x03);
    s.tetra_rx_all = 1;
    REQUIRE(*flags == 0x07);
}

TEST_CASE("Settings default to TETRA direct mode and group calls", "[settings]")
{
    REQUIRE(default_settings.tetra_issi == 0);
    REQUIRE(default_settings.tetra_dstId == 1);
    REQUIRE(default_settings.tetra_mcc == TETRA_MCC_DEFAULT);
    REQUIRE(default_settings.tetra_mnc == TETRA_MNC_DEFAULT);
    REQUIRE(default_settings.tetra_direct == 1);
    REQUIRE(default_settings.tetra_private_call == 0);
    REQUIRE(default_settings.tetra_rx_all == 1);
    for (size_t i = 0; i < TETRA_SCAN_MAX; i++)
        REQUIRE(default_settings.tetra_scan[i] == 0);
}
