/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdio>

#include "platform/targets/ID5100_main/m17_bits.h"

// The CRC-32 of the frames a little-endian host encodes: the ID-5100's
// big-endian main must put the same bits on the air (its console's
// "m17 bits", checked in tests/integration/id5100_qemu.py)
static constexpr uint32_t M17_BITS_CRC = 0x3E29D66A;

TEST_CASE("ID-5100 M17 frames: encode, decode, the reference bits",
          "[id5100][m17]")
{
    struct m17BitsResult r;
    m17Bits_run(&r);

    std::printf("m17 bits crc %08X type %04X\nlsf", (unsigned)r.crc, r.type);
    for (uint8_t b : r.lsf)
        std::printf(" %02X", b);
    std::printf("\nframes");
    for (uint32_t c : r.frameCrc)
        std::printf(" %08X", (unsigned)c);
    std::printf("\n");
    CHECK(r.lsfOk);
    CHECK(r.gnssOk);
    CHECK(r.streamsOk == M17_BITS_STREAMS);
    CHECK(r.eosOk);
    CHECK(r.lichOk);
    CHECK(r.softLsfOk);
    CHECK(r.softStreamsOk == M17_BITS_STREAMS);
    CHECK(r.crc == M17_BITS_CRC);
}
