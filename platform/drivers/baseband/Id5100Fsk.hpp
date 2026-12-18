/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 direct-carrier FSK: the symbol table a host uploads, and its
 * mapping onto the two frequency levers the main CPU has with no DSP
 * firmware (alt-modulation-options.md 2.1):
 *
 * - REFC, the TCXO's DC-coupled VCON trim (SUB reg 0x1C band A, 0x1D band
 *   B), carries the tone: centre + round(offset / Hz per count);
 * - DA0, the 10-bit D/A into the modulator's summing node, optionally
 *   carries what REFC's step cannot. That path is AC-coupled (about 0.4 Hz,
 *   alt-modulation-options.md 2.1), so a held level is pre-compensated with
 *   its integral, and the REFC rounding is chosen to keep that integral
 *   near zero.
 *
 * Pure logic with no I/O, so the host unit tests run it: the main's FSK
 * engine (platform/targets/ID5100_main/fsk_tx.cpp) feeds it the time and
 * writes what it returns.
 */
#ifndef ID5100_FSK_HPP
#define ID5100_FSK_HPP

#include <array>
#include <cstddef>
#include <cstdint>

namespace id5100
{

/**
 * One band's FSK calibration, measured on the bench (id5100_fsk_cal.py).
 */
struct FskCal {
    int32_t mHzPerCount; ///< Carrier move per REFC count, mHz; signed
    int32_t daMilliHz;   ///< Carrier move per DA0 count, mHz; 0 = DA0 unused
    uint16_t tauMs;      ///< DA0 path high-pass time constant, 0 = none
    uint8_t centre;      ///< REFC that puts the carrier on frequency
};

/**
 * One symbol: a tone held for a number of time units.
 */
struct FskSymbol {
    uint8_t tone;  ///< Tone index, the offset is tone * spacing
    uint8_t units; ///< Duration in units of the table's unit time
};

/**
 * Check that a data carrier stays inside the amateur sub-bands these modes
 * may use: 144-148 MHz and 420-450 MHz.
 *
 * @param lowHz: the lowest frequency the carrier reaches.
 * @param highHz: the highest.
 * @return true when both lie in the same allowed band.
 */
bool fskBandAllowed(uint32_t lowHz, uint32_t highHz);

/**
 * Plays a symbol table as REFC and DA0 values over time.
 */
class FskSequencer
{
public:
    static constexpr size_t MAX_SYMBOLS = 512; ///< Table capacity
    static constexpr int16_t DA_MAX = 511;     ///< DA0 swing from mid-scale

    /**
     * What to write at a given time.
     */
    struct Output {
        int16_t da;   ///< DA0 offset from mid-scale
        uint8_t refc; ///< REFC value
        bool done;    ///< The table has been played out
    };

    /**
     * Constructor.
     */
    FskSequencer();

    /**
     * Destructor.
     */
    ~FskSequencer();

    /**
     * Start a new table; the symbols follow with append().
     *
     * @param unitUs: the time unit, us (a symbol lasts units * unitUs).
     * @param spacingMilliHz: tone spacing, mHz.
     * @param count: number of symbols the table will hold.
     * @param rampUs: time each transition is spread over, us; 0 steps.
     * @return 0, or -EINVAL for a count or time out of range.
     */
    int load(uint32_t unitUs, int32_t spacingMilliHz, size_t count,
             uint32_t rampUs);

    /**
     * Append one symbol.
     *
     * @param tone: tone index.
     * @param units: duration in time units, at least 1.
     * @return 0, -ENOSPC past the declared count, -EINVAL for 0 units.
     */
    int append(uint8_t tone, uint8_t units);

    /**
     * @return symbols loaded so far.
     */
    size_t size() const
    {
        return loaded;
    }

    /**
     * @return symbols the table was declared with.
     */
    size_t expected() const
    {
        return count;
    }

    /**
     * @return CRC-16/CCITT-FALSE of the loaded symbols, two bytes each
     * (tone, units), for the host to check its upload.
     */
    uint16_t checksum() const;

    /**
     * @return the whole table's duration, us.
     */
    uint64_t durationUs() const;

    /**
     * The carrier's offset range over the table.
     *
     * @param offsetMilliHz: the offset of tone 0 from the carrier, mHz.
     * @param lo: lowest offset reached, mHz.
     * @param hi: highest offset reached, mHz.
     */
    void offsetRange(int32_t offsetMilliHz, int32_t &lo, int32_t &hi) const;

    /**
     * Validate the table against a calibration and rewind it.
     *
     * @param cal: the transmitting band's calibration.
     * @param offsetMilliHz: the offset of tone 0 from the carrier, mHz.
     * @return 0, -ENODATA for a table not fully loaded, -EINVAL with no
     * REFC calibration, -ERANGE when a tone needs REFC outside 0-255.
     */
    int start(const FskCal &cal, int32_t offsetMilliHz);

    /**
     * The values for a time; call with a time that never goes back.
     *
     * @param tUs: time since the first symbol's start, us.
     * @return the REFC and DA0 values, and whether the table is done.
     */
    Output update(uint32_t tUs);

    /**
     * @return index of the symbol playing (size() once done).
     */
    size_t position() const
    {
        return index;
    }

    /**
     * REFC and DA0 for a carrier offset, with no DA0 history: the
     * calibration carrier's mapping, also used by start() and update().
     *
     * @param cal: the band's calibration.
     * @param offsetMilliHz: offset from the carrier, mHz.
     * @param refc: REFC count from the centre.
     * @param da: DA0 counts from mid-scale for what REFC leaves.
     * @param integralSign: sign of the DA0 integral to work against, 0 for
     * the nearest REFC count.
     */
    static void map(const FskCal &cal, int64_t offsetMilliHz, int32_t &refc,
                    int32_t &da, int integralSign);

private:
    void enter(size_t i);

    std::array<FskSymbol, MAX_SYMBOLS> table;
    FskCal cal;
    uint64_t symStartUs;    ///< Start of the playing symbol
    uint64_t symEndUs;      ///< Its end
    int64_t integral;       ///< DA0 integral, count * us
    uint32_t unitUs;        ///< Time unit
    uint32_t rampUs;        ///< Transition time
    uint32_t lastUs;        ///< Last update()'s time
    int32_t spacingMilliHz; ///< Tone spacing
    int32_t offsetMilliHz;  ///< Tone 0's offset
    int32_t refcFrom;       ///< REFC before the transition, from centre
    int32_t refcTo;         ///< REFC of the playing symbol
    int32_t daFrom;         ///< DA0 before the transition
    int32_t daTo;           ///< DA0 of the playing symbol
    size_t count;           ///< Declared symbols
    size_t loaded;          ///< Symbols appended
    size_t index;           ///< Playing symbol
};

} // namespace id5100

#endif // ID5100_FSK_HPP
