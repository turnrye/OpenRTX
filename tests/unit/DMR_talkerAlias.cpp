/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>

#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/TalkerAlias.h"

/*
 * Talker alias link controls, ETSI TS 102 361-2 tables 7.4 and 7.5. They were
 * encoded by a separate Python script that packs the code units into one bit
 * stream after the format and length, as clause 5.4.3 sizes it. The 7-bit and
 * ISO 8-bit ones decode the same in OpenGD77 (decodeTA() in
 * firmware/source/user_interface/uiUtilities.c).
 */
static constexpr uint8_t LC_LENGTH = 9;

/* "OpenRTX", 7-bit, header only. */
static const uint8_t SEVEN_BIT_SHORT[][LC_LENGTH] = {
    { 0x04, 0x00, 0x0F, 0x3F, 0x86, 0x5D, 0xD4, 0xAA, 0x58 },
};

/* "AB1CDE Ryan Turner, Memphis TN!", 7-bit, 31 characters: the longest. */
static const uint8_t SEVEN_BIT_LONG[][LC_LENGTH] = {
    { 0x04, 0x00, 0x3F, 0x06, 0x13, 0x18, 0x71, 0x22, 0xA0 },
    { 0x05, 0x00, 0xA5, 0xE7, 0x0E, 0xE4, 0x15, 0x3A, 0xF2 },
    { 0x06, 0x00, 0xDD, 0x97, 0x92, 0xC4, 0x13, 0x72, 0xED },
    { 0x07, 0x00, 0xE1, 0xA3, 0x4F, 0x34, 0x15, 0x27, 0x21 },
};

/* "Müller DL", ISO 8-bit. */
static const uint8_t ISO8[][LC_LENGTH] = {
    { 0x04, 0x00, 0x52, 0x4D, 0xFC, 0x6C, 0x6C, 0x65, 0x72 },
    { 0x05, 0x00, 0x20, 0x44, 0x4C, 0x00, 0x00, 0x00, 0x00 },
};

/* "Grüße ✓ 73", UTF-8, 14 bytes. */
static const uint8_t UTF8[][LC_LENGTH] = {
    { 0x04, 0x00, 0x9C, 0x47, 0x72, 0xC3, 0xBC, 0xC3, 0x9F },
    { 0x05, 0x00, 0x65, 0x20, 0xE2, 0x9C, 0x93, 0x20, 0x37 },
    { 0x06, 0x00, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

/* "OpenR✓ 73", UTF-8, the check mark split across header and block 1. */
static const uint8_t UTF8_SPLIT[][LC_LENGTH] = {
    { 0x04, 0x00, 0x96, 0x4F, 0x70, 0x65, 0x6E, 0x52, 0xE2 },
    { 0x05, 0x00, 0x9C, 0x93, 0x20, 0x37, 0x33, 0x00, 0x00 },
};

/* "电台 OpenRTX 📻", UTF-16BE, 13 code units: the longest. */
static const uint8_t UTF16[][LC_LENGTH] = {
    { 0x04, 0x00, 0xDA, 0x75, 0x35, 0x53, 0xF0, 0x00, 0x20 },
    { 0x05, 0x00, 0x00, 0x4F, 0x00, 0x70, 0x00, 0x65, 0x00 },
    { 0x06, 0x00, 0x6E, 0x00, 0x52, 0x00, 0x54, 0x00, 0x58 },
    { 0x07, 0x00, 0x00, 0x20, 0xD8, 0x3D, 0xDC, 0xFB, 0x00 },
};

/* "电台 OpR📻", UTF-16BE, the surrogate pair split across blocks 1 and 2. */
static const uint8_t UTF16_SPLIT[][LC_LENGTH] = {
    { 0x04, 0x00, 0xD0, 0x75, 0x35, 0x53, 0xF0, 0x00, 0x20 },
    { 0x05, 0x00, 0x00, 0x4F, 0x00, 0x70, 0x00, 0x52, 0xD8 },
    { 0x06, 0x00, 0x3D, 0xDC, 0xFB, 0x00, 0x00, 0x00, 0x00 },
};

/*
 * Block 1 as received off the air and logged in DSD-FME (src/dsd_alias.c,
 * dmr_talker_alias_lc_blocks()), where it decodes as "Joann".
 */
static const uint8_t JOANN_BLOCK1[LC_LENGTH] = { 0x05, 0x00, 0x4A, 0x6F, 0x61,
                                                 0x6E, 0x6E, 0x00, 0xFF };

/**
 * Feed one link control to the alias.
 */
static bool add(struct dmrTalkerAlias *ta, const uint8_t *lc)
{
    struct dmrTalkerAliasLc pdu;

    REQUIRE(dmr_parseTalkerAliasLc(lc, &pdu) == 0);
    return dmrTalkerAlias_add(ta, &pdu);
}

/**
 * Get the text of the alias, and the result of getting it.
 */
static std::string text(const struct dmrTalkerAlias *ta, int *ret,
                        const size_t size = DMR_TA_TEXT_SIZE)
{
    char buf[DMR_TA_TEXT_SIZE];

    *ret = dmrTalkerAlias_getText(ta, buf, size);
    REQUIRE(strlen(buf) < size);
    return std::string(buf);
}

/**
 * Feed a whole alias, in order, and check its text.
 */
template <size_t N>
static void check(const uint8_t (&lcs)[N][LC_LENGTH], const char *expected)
{
    struct dmrTalkerAlias ta;
    int ret;

    dmrTalkerAlias_reset(&ta);
    for (size_t i = 0; i < N; i++)
        REQUIRE(add(&ta, lcs[i]));

    REQUIRE(text(&ta, &ret) == expected);
    REQUIRE(ret == 0);
}

TEST_CASE("DMR talker alias, each format", "[dmr][ta]")
{
    check(SEVEN_BIT_SHORT, "OpenRTX");
    check(SEVEN_BIT_LONG, "AB1CDE Ryan Turner, Memphis TN!");
    check(ISO8, "Müller DL");
    check(UTF8, "Grüße ✓ 73");
    check(UTF16, "电台 OpenRTX 📻");
}

TEST_CASE("DMR talker alias, characters across link controls", "[dmr][ta]")
{
    check(UTF8_SPLIT, "OpenR✓ 73");
    check(UTF16_SPLIT, "电台 OpR📻");
}

TEST_CASE("DMR talker alias, blocks out of order", "[dmr][ta]")
{
    struct dmrTalkerAlias ta;
    int ret;

    dmrTalkerAlias_reset(&ta);
    REQUIRE(add(&ta, SEVEN_BIT_LONG[3]));
    REQUIRE(add(&ta, SEVEN_BIT_LONG[1]));

    // Blocks without a header cannot be read
    REQUIRE(text(&ta, &ret) == "");
    REQUIRE(ret == -ENODATA);

    REQUIRE(add(&ta, SEVEN_BIT_LONG[0]));
    REQUIRE(text(&ta, &ret) == "AB1CDE Ryan Tur");
    REQUIRE(ret == -EAGAIN);

    // Repeats change nothing
    REQUIRE_FALSE(add(&ta, SEVEN_BIT_LONG[3]));
    REQUIRE_FALSE(add(&ta, SEVEN_BIT_LONG[0]));

    REQUIRE(add(&ta, SEVEN_BIT_LONG[2]));
    REQUIRE(text(&ta, &ret) == "AB1CDE Ryan Turner, Memphis TN!");
    REQUIRE(ret == 0);
}

TEST_CASE("DMR talker alias, partial aliases", "[dmr][ta]")
{
    struct dmrTalkerAlias ta;
    int ret;

    dmrTalkerAlias_reset(&ta);
    REQUIRE(text(&ta, &ret) == "");
    REQUIRE(ret == -ENODATA);

    SECTION("7-bit, the first block missing")
    {
        add(&ta, SEVEN_BIT_LONG[0]);
        add(&ta, SEVEN_BIT_LONG[2]);
        REQUIRE(text(&ta, &ret) == "AB1CDE ");
        REQUIRE(ret == -EAGAIN);
    }

    SECTION("UTF-8 holds back a character cut by a missing block")
    {
        add(&ta, UTF8_SPLIT[0]);
        REQUIRE(text(&ta, &ret) == "OpenR");
        REQUIRE(ret == -EAGAIN);
    }

    SECTION("UTF-16 holds back a surrogate pair cut by a missing block")
    {
        add(&ta, UTF16_SPLIT[0]);
        add(&ta, UTF16_SPLIT[1]);
        REQUIRE(text(&ta, &ret) == "电台 OpR");
        REQUIRE(ret == -EAGAIN);
    }

    SECTION("A header for a different alias drops the blocks held")
    {
        add(&ta, SEVEN_BIT_LONG[0]);
        add(&ta, SEVEN_BIT_LONG[1]);
        REQUIRE(add(&ta, ISO8[0]));
        REQUIRE(text(&ta, &ret) == "Müller");
        REQUIRE(ret == -EAGAIN);
    }

    SECTION("A real block arriving before its header")
    {
        // 8-bit header for an 11-character alias, "KC1ABC" then the block
        const uint8_t header[] = { 0x04, 0x00, 0x56, 0x4B, 0x43,
                                   0x31, 0x41, 0x42, 0x43 };
        add(&ta, JOANN_BLOCK1);
        add(&ta, header);
        REQUIRE(text(&ta, &ret) == "KC1ABCJoann");
        REQUIRE(ret == 0);
    }

    SECTION("Reset forgets everything")
    {
        add(&ta, SEVEN_BIT_SHORT[0]);
        dmrTalkerAlias_reset(&ta);
        REQUIRE(text(&ta, &ret) == "");
        REQUIRE(ret == -ENODATA);
    }
}

TEST_CASE("DMR talker alias, length limits", "[dmr][ta]")
{
    struct dmrTalkerAlias ta;
    int ret;

    SECTION("A shorter length cuts the alias")
    {
        uint8_t header[LC_LENGTH];
        memcpy(header, SEVEN_BIT_SHORT[0], LC_LENGTH);
        header[2] = (header[2] & 0xC1) | (4 << 1);

        dmrTalkerAlias_reset(&ta);
        add(&ta, header);
        REQUIRE(text(&ta, &ret) == "Open");
        REQUIRE(ret == 0);
    }

    SECTION("A zero length is an empty alias")
    {
        uint8_t header[LC_LENGTH];
        memcpy(header, SEVEN_BIT_SHORT[0], LC_LENGTH);
        header[2] &= 0xC1;

        dmrTalkerAlias_reset(&ta);
        add(&ta, header);
        REQUIRE(text(&ta, &ret) == "");
        REQUIRE(ret == 0);
    }

    SECTION("A length past what four link controls carry is cut to fit")
    {
        // UTF-16 can carry 13 code units; claim 31
        uint8_t header[LC_LENGTH];
        memcpy(header, UTF16[0], LC_LENGTH);
        header[2] |= 0x1F << 1;

        dmrTalkerAlias_reset(&ta);
        add(&ta, header);
        for (size_t i = 1; i < 4; i++)
            add(&ta, UTF16[i]);

        REQUIRE(text(&ta, &ret) == "电台 OpenRTX 📻");
        REQUIRE(ret == 0);
    }

    SECTION("Padding after a short alias ends it")
    {
        // ISO 8-bit, claiming 13 characters where 9 are sent
        uint8_t header[LC_LENGTH];
        memcpy(header, ISO8[0], LC_LENGTH);
        header[2] = (header[2] & 0xC1) | (13 << 1);

        dmrTalkerAlias_reset(&ta);
        add(&ta, header);
        add(&ta, ISO8[1]);
        REQUIRE(text(&ta, &ret) == "Müller DL");
        REQUIRE(ret == 0);
    }

    SECTION("A small buffer cuts the text between characters")
    {
        dmrTalkerAlias_reset(&ta);
        for (const auto &lc : UTF8)
            add(&ta, lc);

        // "Grü" is four bytes; "Grüß" would need six and a terminator
        REQUIRE(text(&ta, &ret, 6) == "Grü");
        REQUIRE(ret == -ENOSPC);
        REQUIRE(text(&ta, &ret, 1) == "");
        REQUIRE(ret == -ENOSPC);
    }

    SECTION("The longest text fits the documented size")
    {
        // ISO 8-bit, 27 characters of two UTF-8 bytes each
        uint8_t lcs[4][LC_LENGTH];
        for (uint8_t i = 0; i < 4; i++) {
            lcs[i][0] = DMR_FLCO_TA_HEADER + i;
            lcs[i][1] = 0x00;
            memset(&lcs[i][2], 0xE9, DMR_TA_DATA_LENGTH);
        }
        lcs[0][2] = (DMR_TA_FORMAT_ISO8 << 6) | (27 << 1);

        dmrTalkerAlias_reset(&ta);
        for (const auto &lc : lcs)
            add(&ta, lc);

        std::string expected;
        for (int i = 0; i < 27; i++)
            expected += "é";

        REQUIRE(text(&ta, &ret) == expected);
        REQUIRE(ret == 0);
        REQUIRE(expected.size() == DMR_TA_TEXT_SIZE - 1);
    }
}

TEST_CASE("DMR talker alias, invalid characters", "[dmr][ta]")
{
    struct dmrTalkerAlias ta;
    int ret;

    SECTION("Control codes")
    {
        // 7-bit, "A", BEL, "B"
        const uint8_t lc[] = { 0x04, 0x00, 0x07, 0x04, 0x3C,
                               0x20, 0x00, 0x00, 0x00 };
        dmrTalkerAlias_reset(&ta);
        add(&ta, lc);
        REQUIRE(text(&ta, &ret) == "A?B");
        REQUIRE(ret == 0);
    }

    SECTION("Broken UTF-8")
    {
        // A stray continuation byte, then a lead byte the alias ends after
        const uint8_t lc[] = { 0x04, 0x00, 0x88, 0x41, 0x9C,
                               0x42, 0xE2, 0x00, 0x00 };
        dmrTalkerAlias_reset(&ta);
        add(&ta, lc);
        REQUIRE(text(&ta, &ret) == "A?B?");
        REQUIRE(ret == 0);
    }

    SECTION("A lone UTF-16 surrogate")
    {
        // "A", a low surrogate, "B"
        const uint8_t lc[] = { 0x04, 0x00, 0xC6, 0x00, 0x41,
                               0xDC, 0x00, 0x00, 0x42 };
        dmrTalkerAlias_reset(&ta);
        add(&ta, lc);
        REQUIRE(text(&ta, &ret) == "A?B");
        REQUIRE(ret == 0);
    }
}
