/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/DSTAR/Header.hpp"

using namespace DStar;

TEST_CASE("D-STAR header CRC of a synthetic simplex header", "[dstar]")
{
    Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy("N0CALL");
    h.setSuffix("TEST");
    h.updateCrc();

    REQUIRE(h[39] == 0xC0);
    REQUIRE(h[40] == 0x42);
    REQUIRE(h.crcValid());
}

TEST_CASE("D-STAR header CRC of a published repeater header", "[dstar]")
{
    /* The header of G4KLX's "The Format of D-Star Slow Data", rebuilt from
     * its fields: its CRC bytes are 45 26. */
    Header h;
    h.setFlag(0, FLAG1_REPEATER);
    h.setRpt2("DB0DF  B");
    h.setRpt1("DB0DF  B");
    h.setUr("CQCQCQ");
    h.setMy("DO6TOB");
    h.updateCrc();

    REQUIRE(h[39] == 0x45);
    REQUIRE(h[40] == 0x26);
}

TEST_CASE("D-STAR header fields in their places on the air", "[dstar]")
{
    Header h;
    h.setRpt2("rpt2");
    h.setRpt1("RPT1");
    h.setUr("CQCQCQTOOLONG");
    h.setMy("n0call");
    h.setSuffix("abc");

    REQUIRE(memcmp(h.data() + 3, "RPT2    RPT1    CQCQCQTON0CALL  ABC ", 36)
            == 0);

    char call[CALLSIGN_SIZE + 1];
    char sfx[SUFFIX_SIZE + 1];
    h.my(call);
    REQUIRE(strcmp(call, "N0CALL") == 0);
    h.ur(call);
    REQUIRE(strcmp(call, "CQCQCQTO") == 0);
    h.rpt1(call);
    REQUIRE(strcmp(call, "RPT1") == 0);
    h.rpt2(call);
    REQUIRE(strcmp(call, "RPT2") == 0);
    h.suffix(sfx);
    REQUIRE(strcmp(sfx, "ABC") == 0);

    /* Spaces inside a field stay, padding goes. */
    h.setRpt1("DB0DF  B");
    h.rpt1(call);
    REQUIRE(strcmp(call, "DB0DF  B") == 0);
}

TEST_CASE("D-STAR header CRC catches a changed field", "[dstar]")
{
    Header h;
    h.setMy("N0CALL");
    h.updateCrc();
    REQUIRE(h.crcValid());

    h[30] ^= 0x01;
    REQUIRE(h.crcValid() == false);

    h.clear();
    REQUIRE(h.flag(0) == 0);

    char call[CALLSIGN_SIZE + 1];
    h.my(call);
    REQUIRE(call[0] == '\0');
}
