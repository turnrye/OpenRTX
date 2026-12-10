/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "base/UiFormat.hpp"
#include "core/utils.h"
#include "rtx/rtx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ortxui
{

/** CTCSS use label, indexed by (txToneEn << 1) | rxToneEn. */
static constexpr UiText TONE_ENABLE_LABELS[4] = {
    STR(None),
    STR(Decode),
    STR(Encode),
    STR(Both),
};

/**
 * Get an FM channel's CTCSS use as a number.
 *
 * @param fm: FM channel settings.
 * @return (txToneEn << 1) | rxToneEn.
 */
static uint8_t toneEnableIndex(const fmInfo_t &fm)
{
    return static_cast<uint8_t>((fm.txToneEn << 1) | fm.rxToneEn);
}

UiText toneEnableLabel(const fmInfo_t &fm)
{
    return TONE_ENABLE_LABELS[toneEnableIndex(fm)];
}

void stepToneEnable(fmInfo_t &fm, int8_t dir)
{
    const uint8_t i = static_cast<uint8_t>((toneEnableIndex(fm) + dir) & 3);
    fm.txToneEn = (i >> 1) & 1u;
    fm.rxToneEn = i & 1u;
}

void stepTone(fmInfo_t &fm, int8_t dir)
{
    const int n = CTCSS_FREQ_NUM;
    const uint8_t t = static_cast<uint8_t>((fm.txTone + dir + n) % n);
    fm.txTone = t;
    fm.rxTone = t;
}

void formatTone(uint8_t index, char *out, size_t n)
{
    const uint16_t t = ctcss_tone[index];
    sniprintf(out, n, "%u.%u", static_cast<unsigned>(t / 10),
              static_cast<unsigned>(t % 10));
}

void formatPower(uint32_t mw, char *out, size_t n)
{
    if (mw >= 1000u)
        sniprintf(out, n, "%lu.%luW", static_cast<unsigned long>(mw / 1000u),
                  static_cast<unsigned long>((mw % 1000u) / 100u));
    else
        sniprintf(out, n, "%lumW", static_cast<unsigned long>(mw));
}

uint32_t nextPower(uint32_t mw)
{
    for (size_t i = 0; (i + 1) < ARRAY_SIZE(POWER_STEPS_MW); i++) {
        if (POWER_STEPS_MW[i] == mw)
            return POWER_STEPS_MW[i + 1];
    }

    return POWER_STEPS_MW[0];
}

uint8_t nextMode(uint8_t mode)
{
    for (size_t i = 0; (i + 1) < ARRAY_SIZE(MODES); i++) {
        if (MODES[i] == mode)
            return MODES[i + 1];
    }

    return MODES[0];
}

uint32_t parseId(const char *text, uint8_t base, uint32_t max)
{
    uint32_t value = 0;

    for (const char *c = text; *c != '\0'; c++) {
        uint32_t d;
        if ((*c >= '0') && (*c <= '9'))
            d = static_cast<uint32_t>(*c - '0');
        else if ((base == 16) && (*c >= 'A') && (*c <= 'F'))
            d = static_cast<uint32_t>(*c - 'A' + 10);
        else
            continue; /* a blank cell */

        value = (value * base) + d;
        if (value > max)
            return max;
    }

    return value;
}

UiText bandwidthLabel(uint8_t bandwidth)
{
    return (bandwidth == BW_25) ? STR(fm) : STR(nfm);
}

UiText modeLabel(uint8_t mode)
{
    switch (mode) {
        case OPMODE_M17:
            return STR(m17);
        case OPMODE_DMR:
            return STR(dmr);
        case OPMODE_P25:
            return STR(p25);
        case OPMODE_DSTAR:
            return STR(dstar);
        case OPMODE_TETRA:
            return STR(tetra);
        default:
            return STR(fm);
    }
}

void formatLocator(int32_t lat, int32_t lon, char *out, size_t outSize)
{
    /*
     * Work in millionths of a degree, from the south-west corner of the grid,
     * clamped to it to keep the arithmetic in range.
     */
    int32_t a = std::min<int32_t>(std::max<int32_t>(lon + 180000000, 0),
                                  359999000);
    int32_t b = std::min<int32_t>(std::max<int32_t>(lat + 90000000, 0),
                                  179999000);

    char loc[7];
    loc[0] = static_cast<char>('A' + a / 20000000);
    loc[1] = static_cast<char>('A' + b / 10000000);
    a %= 20000000;
    b %= 10000000;
    loc[2] = static_cast<char>('0' + a / 2000000);
    loc[3] = static_cast<char>('0' + b / 1000000);
    a %= 2000000;
    b %= 1000000;
    loc[4] = static_cast<char>('A' + a * 12 / 1000000);
    loc[5] = static_cast<char>('A' + b * 24 / 1000000);
    loc[6] = '\0';

    sniprintf(out, outSize, "%s", loc);
}

} // namespace ortxui
