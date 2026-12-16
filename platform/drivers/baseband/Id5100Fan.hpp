/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100 main unit's cooling fan, run as the stock MAIN firmware runs
 * it with its "Fan Control" setting on Auto (FUN_fff257bb; icom-id5100
 * analysis, firmware-maps fan-control.md, sections in brackets below).
 */
#ifndef ID5100_FAN_HPP
#define ID5100_FAN_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

namespace id5100
{

/**
 * The fan's speed from the PA temperature and the transmissions: a level
 * from the temperature with hysteresis, Mid once a transmission lasts a
 * few seconds, and no slowing down for 60 s after one [2].
 */
class Fan
{
public:
    /**
     * Constructor.
     */
    Fan();

    /**
     * Destructor.
     */
    ~Fan();

    /**
     * Run one pass of the rule.
     *
     * @param now: the tick, ms.
     * @param keyed: whether the radio transmits.
     * @param apcLevel: the transmit power level, 0 High, 1 Mid, 2 Low.
     * @param temp: the temperature reading, A/D channel 14 in 8 bits.
     * @return the fan's D/A code (R2A20169 channel 12).
     */
    uint8_t update(long long now, bool keyed, uint8_t apcLevel, uint8_t temp);

    /**
     * Get whether the temperature reached the top level, where stock drops
     * the transmit power to Low [3].
     *
     * @return true while it is there.
     */
    bool overTemp() const
    {
        return level == LEVEL_HOT;
    }

private:
    static constexpr uint8_t LEVEL_HOT = 4;       ///< 80 degC and above
    static constexpr long long RUN_ON_MS = 60000; ///< Hold after unkey

    long long keyedAt;  ///< When the transmission started, ms
    long long runOnEnd; ///< End of the hold after the last one, ms
    uint8_t level;      ///< Temperature level, 0 off to 4
    bool wasKeyed;      ///< Keyed on the last pass
    bool longTx;        ///< A transmission lasted its power's time
};

} // namespace id5100

#endif // ID5100_FAN_HPP
