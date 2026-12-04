/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include "protocols/DMR/LcRotation.h"
#include "protocols/DMR/LinkControl.h"

/* A link control told apart by its opcode alone. */
static std::vector<uint8_t> lcOf(uint8_t flco)
{
    std::vector<uint8_t> lc(DMR_LC_LENGTH, 0);
    lc[0] = flco;
    return lc;
}

/* The opcodes of the next superframes' link controls. */
static std::vector<uint8_t> opcodes(struct dmrLcRotation *rot, size_t count)
{
    std::vector<uint8_t> out;
    for (size_t i = 0; i < count; i++)
        out.push_back(dmr_lcOpcode(dmrLcRotation_next(rot)));
    return out;
}

TEST_CASE("DMR link control rotation, voice only", "[dmr][rotation]")
{
    struct dmrLcRotation rot;
    uint8_t voice[DMR_LC_LENGTH];
    dmr_buildVoiceLc(voice, true, 9, 3101003);

    dmrLcRotation_reset(&rot, voice);
    for (int i = 0; i < 8; i++)
        REQUIRE(memcmp(dmrLcRotation_next(&rot), voice, DMR_LC_LENGTH) == 0);
}

TEST_CASE("DMR link control rotation, in-band data every other superframe",
          "[dmr][rotation]")
{
    struct dmrLcRotation rot;
    const auto voice = lcOf(DMR_FLCO_GROUP);
    dmrLcRotation_reset(&rot, voice.data());

    SECTION("An alias in the header alone")
    {
        REQUIRE(dmrLcRotation_add(&rot, lcOf(DMR_FLCO_TA_HEADER).data()) == 0);
        REQUIRE(
            opcodes(&rot, 6)
            == std::vector<uint8_t>({ 0x00, 0x04, 0x00, 0x04, 0x00, 0x04 }));
    }

    SECTION("A two-block alias and a position")
    {
        REQUIRE(dmrLcRotation_add(&rot, lcOf(DMR_FLCO_TA_HEADER).data()) == 0);
        REQUIRE(dmrLcRotation_add(&rot, lcOf(DMR_FLCO_TA_BLOCK1).data()) == 0);
        REQUIRE(dmrLcRotation_add(&rot, lcOf(DMR_FLCO_GPS_INFO).data()) == 0);
        REQUIRE(
            opcodes(&rot, 12)
            == std::vector<uint8_t>({ 0x00, 0x04, 0x00, 0x05, 0x00, 0x08, 0x00,
                                      0x04, 0x00, 0x05, 0x00, 0x08 }));
    }

    SECTION("A full alias and a position, and no more")
    {
        for (uint8_t flco = DMR_FLCO_TA_HEADER; flco <= DMR_FLCO_GPS_INFO;
             flco++)
            REQUIRE(dmrLcRotation_add(&rot, lcOf(flco).data()) == 0);
        REQUIRE(dmrLcRotation_add(&rot, lcOf(0x09).data()) == -ENOSPC);

        REQUIRE(opcodes(&rot, 10)
                == std::vector<uint8_t>({ 0x00, 0x04, 0x00, 0x05, 0x00, 0x06,
                                          0x00, 0x07, 0x00, 0x08 }));
    }
}

TEST_CASE("DMR link control rotation starts over on reset", "[dmr][rotation]")
{
    struct dmrLcRotation rot;
    dmrLcRotation_reset(&rot, lcOf(DMR_FLCO_GROUP).data());
    dmrLcRotation_add(&rot, lcOf(DMR_FLCO_TA_HEADER).data());
    dmrLcRotation_add(&rot, lcOf(DMR_FLCO_TA_BLOCK1).data());
    opcodes(&rot, 3);

    dmrLcRotation_reset(&rot, lcOf(DMR_FLCO_PRIVATE).data());
    REQUIRE(opcodes(&rot, 4)
            == std::vector<uint8_t>({ 0x03, 0x03, 0x03, 0x03 }));
}
