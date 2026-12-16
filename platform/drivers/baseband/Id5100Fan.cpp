/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include "Id5100Fan.hpp"

namespace id5100
{

/* The fan's D/A codes by level, off to the top level [2], ROM 0xFFFBD016 */
static constexpr uint8_t CODES[] = { 0x00, 0x3B, 0x96, 0xFF, 0xFF };

/* How long a transmission runs before the fan starts, ms, by power level:
 * High 2 s, Mid 3 s, Low 5 s [2] */
static constexpr long long LONG_TX_MS[] = { 2000, 3000, 5000 };

/* Temperature thresholds in raw counts, each lower to leave a level than
 * to reach it [2] */
static constexpr uint8_t TEMP_HOT = 0xE5;          // 80 degC
static constexpr uint8_t TEMP_FAST = 0xD4;         // 65 degC
static constexpr uint8_t TEMP_FAST_LEAVE = 0xCD;   // 60 degC
static constexpr uint8_t TEMP_MID = 0xBA;          // 50 degC
static constexpr uint8_t TEMP_MID_LEAVE = 0xAE;    // 45 degC
static constexpr uint8_t TEMP_LOW = 0xAE;          // 45 degC
static constexpr uint8_t TEMP_LOW_LEAVE = 0xA1;    // 40 degC
static constexpr uint8_t TEMP_TX_MID = 0x37;       // after a long TX
static constexpr uint8_t TEMP_TX_MID_LEAVE = 0x2B; //

Fan::Fan()
    : keyedAt(0), runOnEnd(0), level(0), wasKeyed(false), longTx(false)
{
}

Fan::~Fan()
{
}

uint8_t Fan::update(long long now, bool keyed, uint8_t apcLevel, uint8_t temp)
{
    if (keyed && !wasKeyed)
        keyedAt = now;
    wasKeyed = keyed;

    const long long longTxMs = LONG_TX_MS[std::min<uint8_t>(apcLevel, 2)];
    if (keyed) {
        if ((now - keyedAt) >= longTxMs)
            longTx = true;
        runOnEnd = now + RUN_ON_MS;
    } else if (now >= runOnEnd) {
        longTx = false;
    }

    const uint8_t fast = (level >= 3) ? TEMP_FAST_LEAVE : TEMP_FAST;
    uint8_t mid;
    uint8_t low;
    if (longTx) {
        mid = (level >= 2) ? TEMP_TX_MID_LEAVE : TEMP_TX_MID;
        low = 0;
    } else {
        mid = (level >= 2) ? TEMP_MID_LEAVE : TEMP_MID;
        low = (level >= 1) ? TEMP_LOW_LEAVE : TEMP_LOW;
    }

    uint8_t n = 0;
    if (temp >= TEMP_HOT)
        n = LEVEL_HOT;
    else if (temp >= fast)
        n = 3;
    else if (temp >= mid)
        n = 2;
    else if (temp >= low)
        n = 1;

    /* For a minute after a transmission the fan never slows down */
    if (!keyed && (now < runOnEnd))
        n = std::max(n, level);
    level = n;

    /* Auto runs at least Low while a long transmission counts */
    const uint8_t floor = longTx ? 1 : 0;
    return CODES[std::max(n, floor)];
}

} // namespace id5100
