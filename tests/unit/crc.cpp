/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "core/crc.h"

/* The check string of the CRC catalogues. */
static constexpr char CHECK[] = "123456789";

TEST_CASE("CRC-16/X-25 gives the catalogue check value", "[crc]")
{
    REQUIRE(crc_x25(CHECK, strlen(CHECK)) == 0x906E);
}

TEST_CASE("CRC-16/X-25 differs from the XMODEM crc_ccitt", "[crc]")
{
    /* crc_ccitt is CRC-16/XMODEM, whose check value is 0x31C3. */
    REQUIRE(crc_ccitt(CHECK, strlen(CHECK)) == 0x31C3);
    REQUIRE(crc_x25(CHECK, strlen(CHECK)) != crc_ccitt(CHECK, strlen(CHECK)));
}

TEST_CASE("CRC-16/X-25 of no data is zero", "[crc]")
{
    /* The initial value 0xFFFF, complemented. */
    REQUIRE(crc_x25(CHECK, 0) == 0x0000);
}

TEST_CASE("CRC-16/X-25 catches every single bit error", "[crc]")
{
    uint8_t buf[sizeof(CHECK) - 1];
    const uint16_t good = crc_x25(CHECK, sizeof(buf));

    for (size_t bit = 0; bit < (sizeof(buf) * 8); bit++) {
        memcpy(buf, CHECK, sizeof(buf));
        buf[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        REQUIRE(crc_x25(buf, sizeof(buf)) != good);
    }
}

static constexpr size_t CHECK_LEN = sizeof(CHECK) - 1;

TEST_CASE("CRC check values", "[crc]")
{
    // M17 CRC (spec 2.5.4), CRC-16/XMODEM
    REQUIRE(crc_m17(CHECK, CHECK_LEN) == 0x772B);
    REQUIRE(crc_ccitt(CHECK, CHECK_LEN) == 0x31C3);

    // CRC-32/ISO-HDLC (zlib), and from the MSB-first one CRC-32/MPEG-2 and
    // CRC-32/BZIP2
    REQUIRE(crc_32(CHECK, CHECK_LEN) == 0xCBF43926);
    REQUIRE(crc_32Msb(0xFFFFFFFF, CHECK, CHECK_LEN) == 0x0376E6E7);
    REQUIRE((crc_32Msb(0xFFFFFFFF, CHECK, CHECK_LEN) ^ 0xFFFFFFFF)
            == 0xFC891918);
}

TEST_CASE("CRC-32 MSB first runs block by block", "[crc]")
{
    uint32_t whole = crc_32Msb(0, CHECK, CHECK_LEN);
    uint32_t parts = crc_32Msb(0, CHECK, 4);
    parts = crc_32Msb(parts, &CHECK[4], CHECK_LEN - 4);
    REQUIRE(parts == whole);
    REQUIRE(crc_32Msb(whole, CHECK, 0) == whole);
}
