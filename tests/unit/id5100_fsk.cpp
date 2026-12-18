/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdlib>

#include "Id5100Fsk.hpp"

using namespace id5100;

/// FT8: 79 symbols of 160 ms at 6.25 Hz (WSJT-X ft8code, "CQ K1ABC FN42")
static constexpr uint8_t FT8_TONES[79] = {
    3, 1, 4, 0, 6, 5, 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 5, 4,
    7, 6, 7, 0, 4, 6, 0, 6, 0, 2, 1, 5, 3, 3, 4, 3, 3, 1, 4, 0,
    6, 5, 2, 7, 3, 6, 0, 1, 1, 0, 4, 7, 5, 1, 7, 0, 0, 7, 3, 3,
    4, 7, 4, 5, 4, 5, 5, 1, 3, 3, 5, 4, 3, 1, 4, 0, 6, 5, 2,
};

/// A guessed 2 m REFC calibration: 5 Hz per count, the stock centre 117
static constexpr FskCal CAL_2M = { 5000, 0, 0, 117 };

/** CRC-16/CCITT-FALSE, bit by bit, to check the sequencer's. */
static uint16_t refCrc(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= static_cast<uint16_t>(p[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) :
                                   static_cast<uint16_t>(crc << 1);
    }

    return crc;
}

static void loadFt8(FskSequencer &s, uint32_t rampUs = 0)
{
    REQUIRE(s.load(160000, 6250, 79, rampUs) == 0);
    for (uint8_t t : FT8_TONES)
        REQUIRE(s.append(t, 1) == 0);
}

TEST_CASE("FSK band check keeps to 144-148 and 420-450 MHz", "[id5100][fsk]")
{
    REQUIRE(fskBandAllowed(144174000, 144174050));
    REQUIRE(fskBandAllowed(144000000, 148000000));
    REQUIRE(fskBandAllowed(420000000, 450000000));
    REQUIRE(fskBandAllowed(432174000, 432174100));

    REQUIRE_FALSE(fskBandAllowed(143999999, 144000100));
    REQUIRE_FALSE(fskBandAllowed(147999900, 148000001));
    REQUIRE_FALSE(fskBandAllowed(146520000, 440000000));
    REQUIRE_FALSE(fskBandAllowed(137000000, 137000100)); // stock TX, not ham
    REQUIRE_FALSE(fskBandAllowed(162550000, 162550100));
    REQUIRE_FALSE(fskBandAllowed(449999999, 450000001));
    REQUIRE_FALSE(fskBandAllowed(460000000, 460000100));
    REQUIRE_FALSE(fskBandAllowed(144200000, 144100000)); // inverted range
}

TEST_CASE("FSK table load, append and checksum", "[id5100][fsk]")
{
    FskSequencer s;

    REQUIRE(s.load(160000, 6250, 0, 0) == -EINVAL);
    REQUIRE(s.load(160000, 6250, FskSequencer::MAX_SYMBOLS + 1, 0) == -EINVAL);
    REQUIRE(s.load(0, 6250, 10, 0) == -EINVAL);
    REQUIRE(s.load(1000, 6250, 10, 2000) == -EINVAL); // ramp > unit

    REQUIRE(s.load(160000, 6250, 3, 0) == 0);
    REQUIRE(s.append(1, 0) == -EINVAL);
    REQUIRE(s.append(1, 1) == 0);
    REQUIRE(s.append(2, 2) == 0);
    REQUIRE(s.append(3, 3) == 0);
    REQUIRE(s.append(4, 4) == -ENOSPC);
    REQUIRE(s.size() == 3);
    REQUIRE(s.expected() == 3);
    REQUIRE(s.durationUs() == 6 * 160000ull);

    const uint8_t bytes[] = { 1, 1, 2, 2, 3, 3 };
    REQUIRE(s.checksum() == refCrc(bytes, sizeof(bytes)));

    // The reference matches the standard check value
    const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    REQUIRE(refCrc(check, sizeof(check)) == 0x29B1);

    SECTION("a new load empties the table")
    {
        REQUIRE(s.load(22000, 170000, 2, 0) == 0);
        REQUIRE(s.size() == 0);
    }
}

TEST_CASE("FSK tone to REFC mapping", "[id5100][fsk]")
{
    int32_t refc, da;

    FskSequencer::map(CAL_2M, 0, refc, da, 0);
    REQUIRE(refc == 0);
    REQUIRE(da == 0);
    FskSequencer::map(CAL_2M, 6250, refc, da, 0);  // 1.25 counts
    REQUIRE(refc == 1);
    FskSequencer::map(CAL_2M, 12500, refc, da, 0); // 2.5 rounds away
    REQUIRE(refc == 3);
    FskSequencer::map(CAL_2M, -12500, refc, da, 0);
    REQUIRE(refc == -3);
    FskSequencer::map(CAL_2M, 43750, refc, da, 0); // FT8 tone 7
    REQUIRE(refc == 9);

    SECTION("a trim that lowers the frequency as it rises")
    {
        const FskCal neg = { -4800, 0, 0, 117 };
        FskSequencer::map(neg, 48000, refc, da, 0);
        REQUIRE(refc == -10);
    }

    SECTION("DA0 takes what REFC leaves")
    {
        const FskCal fine = { 5000, 500, 0, 117 }; // 0.5 Hz per DA count
        FskSequencer::map(fine, 6250, refc, da, 0);
        REQUIRE(refc == 1);
        REQUIRE(da == 3); // 1.25 Hz / 0.5, rounded away
        FskSequencer::map(fine, 8000, refc, da, 0);
        REQUIRE(refc == 2);
        REQUIRE(da == -4);

        // Against a positive integral the DA0 value must be negative
        FskSequencer::map(fine, 6250, refc, da, 1);
        REQUIRE(refc == 2);
        REQUIRE(da == -8); // -3.75 Hz / 0.5 = -7.5, away
        FskSequencer::map(fine, 6250, refc, da, -1);
        REQUIRE(refc == 1);
        REQUIRE(da == 3);
    }

    SECTION("DA0 saturates at its swing")
    {
        const FskCal tiny = { 5000, 1, 0, 117 }; // 1 mHz per count
        FskSequencer::map(tiny, 2000, refc, da, 0);
        REQUIRE(refc == 0);
        REQUIRE(da == FskSequencer::DA_MAX);
    }
}

TEST_CASE("FSK FT8 timing table", "[id5100][fsk]")
{
    FskSequencer s;
    loadFt8(s);
    REQUIRE(s.durationUs() == 12640000ull);
    REQUIRE(s.start(CAL_2M, 0) == 0);

    // Every symbol starts on its 160 ms boundary, with its tone
    for (size_t i = 0; i < 79; i++) {
        const uint32_t t0 = static_cast<uint32_t>(i * 160000);
        FskSequencer::Output o = s.update(t0);
        REQUIRE_FALSE(o.done);
        REQUIRE(s.position() == i);
        int32_t refc, da;
        FskSequencer::map(CAL_2M, FT8_TONES[i] * 6250, refc, da, 0);
        REQUIRE(o.refc == 117 + refc);
        o = s.update(t0 + 159999);
        REQUIRE(s.position() == i);
    }

    FskSequencer::Output o = s.update(12640000);
    REQUIRE(o.done);
    REQUIRE(o.refc == 117 + 3); // the last tone (2) is held
}

TEST_CASE("FSK per-symbol durations (RTTY, QRSS)", "[id5100][fsk]")
{
    FskSequencer s;
    // RTTY at 45.45 Bd in half-bit units: start bit, five data bits merged
    // as the host does, 1.5 stop bits
    REQUIRE(s.load(11001, 170000, 4, 0) == 0);
    REQUIRE(s.append(0, 2) == 0); // start, space
    REQUIRE(s.append(1, 4) == 0); // two mark bits
    REQUIRE(s.append(0, 6) == 0); // three space bits
    REQUIRE(s.append(1, 3) == 0); // 1.5 stop bits, mark
    REQUIRE(s.durationUs() == 15ull * 11001);

    const FskCal rtty = { 5000, 0, 0, 117 };
    REQUIRE(s.start(rtty, 0) == 0);
    REQUIRE(s.update(22001).refc == 117);
    REQUIRE(s.update(22002).refc == 117 + 34);
    REQUIRE(s.update(66005).refc == 117 + 34);
    REQUIRE(s.update(66006).refc == 117);
    REQUIRE(s.update(132012).refc == 117 + 34);
    REQUIRE(s.update(165014).done == false);
    REQUIRE(s.update(165015).done == true);
}

TEST_CASE("FSK transitions ramp REFC count by count", "[id5100][fsk]")
{
    FskSequencer s;
    REQUIRE(s.load(160000, 6250, 2, 20000) == 0);
    REQUIRE(s.append(0, 1) == 0);
    REQUIRE(s.append(7, 1) == 0); // 43.75 Hz: 9 counts up
    REQUIRE(s.start(CAL_2M, 0) == 0);

    REQUIRE(s.update(0).refc == 117);          // no ramp into the first symbol
    REQUIRE(s.update(160000).refc == 117);
    REQUIRE(s.update(170000).refc == 117 + 5); // halfway: 4.5 away
    REQUIRE(s.update(179999).refc == 117 + 9);
    REQUIRE(s.update(180000).refc == 117 + 9);

    // Monotonic steps of at most one count per ms
    FskSequencer t;
    REQUIRE(t.load(160000, 6250, 2, 20000) == 0);
    REQUIRE(t.append(7, 1) == 0);
    REQUIRE(t.append(0, 1) == 0);
    REQUIRE(t.start(CAL_2M, 0) == 0);
    int last = t.update(159000).refc;
    for (uint32_t ms = 160; ms < 185; ms++) {
        const int r = t.update(ms * 1000).refc;
        REQUIRE(r <= last);
        REQUIRE((last - r) <= 1);
        last = r;
    }
    REQUIRE(last == 117);
}

TEST_CASE("FSK DA0 pre-compensates its AC coupling", "[id5100][fsk]")
{
    // 1.25 Hz held for 2 s on DA0 at 0.5 Hz per count, tau 400 ms
    const FskCal fine = { 5000, 500, 400, 117 };
    FskSequencer s;
    REQUIRE(s.load(2000000, 6250, 1, 0) == 0);
    REQUIRE(s.append(1, 1) == 0);
    REQUIRE(s.start(fine, 0) == 0);

    REQUIRE(s.update(0).da == 3);
    // u = d (1 + t / tau): the ramp a first-order high-pass needs
    REQUIRE(s.update(400000).da == 6);
    REQUIRE(s.update(800000).da == 9);

    SECTION("without tau the level is held as is")
    {
        const FskCal flat = { 5000, 500, 0, 117 };
        REQUIRE(s.start(flat, 0) == 0);
        REQUIRE(s.update(0).da == 3);
        REQUIRE(s.update(800000).da == 3);
    }
}

TEST_CASE("FSK REFC rounding keeps the DA0 integral bounded", "[id5100][fsk]")
{
    // Every symbol needs 0.4 count: nearest rounding alone would ramp DA0
    // up without end; alternating the rounding keeps it near zero
    const FskCal fine = { 5000, 500, 400, 117 };
    FskSequencer s;
    REQUIRE(s.load(160000, 6250, 200, 0) == 0);
    for (int i = 0; i < 200; i++)
        REQUIRE(s.append(0, 1) == 0);
    REQUIRE(s.start(fine, 2000) == 0);

    int maxDa = 0;
    for (uint32_t t = 0; t < 200 * 160000; t += 1000) {
        const FskSequencer::Output o = s.update(t);
        if (std::abs(o.da) > maxDa)
            maxDa = std::abs(o.da);
        REQUIRE(((o.refc == 117) || (o.refc == 118)));
    }
    REQUIRE(maxDa < 12);
}

TEST_CASE("FSK start refuses what it cannot play", "[id5100][fsk]")
{
    FskSequencer s;

    SECTION("an incomplete table")
    {
        REQUIRE(s.load(160000, 6250, 79, 0) == 0);
        REQUIRE(s.append(0, 1) == 0);
        REQUIRE(s.start(CAL_2M, 0) == -ENODATA);
    }

    SECTION("no REFC calibration")
    {
        loadFt8(s);
        const FskCal none = { 0, 0, 0, 117 };
        REQUIRE(s.start(none, 0) == -EINVAL);
    }

    SECTION("an offset past REFC's range")
    {
        loadFt8(s);
        // 117 + 138 counts reach 255: 690 Hz minus the 43.75 Hz span fits
        REQUIRE(s.start(CAL_2M, 640000) == 0);
        REQUIRE(s.start(CAL_2M, 650000) == -ERANGE);
        REQUIRE(s.start(CAL_2M, -585000) == 0);
        REQUIRE(s.start(CAL_2M, -590000) == -ERANGE);
    }

    SECTION("longer than the 120 s ceiling")
    {
        REQUIRE(s.load(1000000, 5000, 121, 0) == 0);
        for (int i = 0; i < 121; i++)
            REQUIRE(s.append(0, 1) == 0);
        REQUIRE(s.start(CAL_2M, 0) == -E2BIG);
    }
}
