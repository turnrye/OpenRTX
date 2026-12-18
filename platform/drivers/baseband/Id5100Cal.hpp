/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100 main unit's per-unit calibration, the 588-byte block at EEPROM
 * 0x3FB80, read as the stock MAIN firmware reads it. Every offset, table and
 * rounding rule is from the icom-id5100 analysis, firmware-maps
 * calibration.md (sections in brackets below), itself from the stock image.
 * The block is only ever read.
 */
#ifndef ID5100_CAL_HPP
#define ID5100_CAL_HPP

#include <cstdint>
#include "Id5100Sub.hpp"

namespace id5100
{

/**
 * Calibration block read from the EEPROM (588 bytes at 0x3FB80).
 */
struct Calibration {
    static constexpr uint32_t EEPROM_ADDR = 0x3FB80;
    static constexpr uint16_t SIZE = 588;
    static constexpr uint32_t SIGNATURE_ADDR = 0x3FB70; ///< 16 bytes
    static constexpr uint16_t SIGNATURE_LEN = 16;

    uint8_t raw[SIZE];
    bool valid; ///< False if unreadable or not signed: defaults are used.

    /**
     * Check the signature stock checks before taking the block [1].
     *
     * @param sig: the 16 bytes at SIGNATURE_ADDR.
     * @return true if the block is the factory's.
     */
    static bool signatureOk(const uint8_t sig[SIGNATURE_LEN]);

    /** Reference oscillator trim of a band (SUB regs 0x1C/0x1D) [4.6]. */
    uint8_t refTrim(Band band) const;

    /**
     * Noise squelch threshold, SC-1445 reg 8 or 9 [5.1].
     *
     * @param band: receiver.
     * @param hz: its frequency.
     * @param narrow: FM-N.
     * @param knob: the SQL knob, 0-255.
     * @param temp: the TEMP reading (AN14, 8 bits).
     * @return the register value.
     */
    uint8_t squelch(Band band, uint32_t hz, bool narrow, uint8_t knob,
                    uint8_t temp) const;

    /** The three S-meter ADC points (8-bit) of a band at a frequency. */
    void smeter(Band band, uint32_t hz, uint8_t pts[3]) const;

    /**
     * Signal strength from the RSSI reading, through the S-meter points the
     * service manual adjusts at -113, -107 and -97 dBm [5.2]: from a reading
     * of 0 at -127 dBm to the first point, as stock's display units run, and
     * extrapolated above the last.
     *
     * @param band: receiver.
     * @param hz: its frequency.
     * @param x: the RSSI reading, 8 bits.
     * @return dBm, at least -127.
     */
    int rssiDbm(Band band, uint32_t hz, uint8_t x) const;

    /**
     * RX band-pass filter varactor settings of a band at a frequency
     * (R2A20169 ch 1-4 for band A, 10-7 for band B), interpolated from the
     * tracking table: per band, 3 ranges of 3 points {4 D/A bytes, u32 Hz}.
     */
    void bpf(Band band, uint32_t hz, uint8_t out[4]) const;

    /**
     * FM deviation (reg 6) or modulation balance (reg 7) for a TX frequency:
     * three points per band and width, and the temperature trim [4.1, 4.4].
     *
     * @param reg: 6 or 7.
     * @param hz: TX frequency.
     * @param narrow: FM-N.
     * @param temp: the TEMP reading.
     * @return the register value.
     */
    uint8_t modulation(uint8_t reg, uint32_t hz, bool narrow,
                       uint8_t temp) const;

    /**
     * DV deviation (reg 6, MDS) or balance (reg 7, MDB) for a TX frequency:
     * three points per band at cal 0x0B8 / 0x0D8, no narrow set, the FM
     * temperature trims (stock FUN_fff663cd / fff6660d, DV branches).
     *
     * @param reg: 6 or 7.
     * @param hz: TX frequency.
     * @param temp: the TEMP reading.
     * @return the register value.
     */
    uint8_t dvModulation(uint8_t reg, uint32_t hz, uint8_t temp) const;

    /**
     * TX power, APC (SC-1445 reg 0x0E VHF, 0x0F UHF), for a frequency and
     * level: two points per level and the band-edge lines, plus the
     * temperature step [4.2].
     *
     * @param hz: TX frequency.
     * @param level: 0 High, 1 Mid, 2 Low.
     * @param temp: the TEMP reading.
     * @return the register value.
     */
    uint8_t apc(uint32_t hz, unsigned level, uint8_t temp) const;

    /**
     * The PA current (IDET, AN10, 8 bits) above which stock folds the APC
     * back one count every 100 ms [4.2].
     */
    uint8_t idetLimit(uint32_t hz) const;

    /**
     * The CTCSS level for a TX frequency, the same for every tone
     * (tone-encode.md: EEPROM 0x3FC78, by band and FM/FM-N).
     */
    uint8_t toneLevel(uint32_t hz, bool narrow) const;

    /** The DTMF level for a TX frequency (EEPROM 0x3FC80, likewise). */
    uint8_t dtmfLevel(uint32_t hz, bool narrow) const;

private:
    uint32_t be32(uint16_t off) const;
    int tempCurve(uint8_t temp, uint16_t ys) const;
    uint8_t modTrim(uint8_t v, uint16_t trims, uint8_t temp) const;
};

/**
 * The squelch and S-meter frequency segment: 0 below 137 MHz, then 137-174,
 * 174-400, 400-450 and above 450 MHz [3.3].
 */
unsigned calSegment(uint32_t hz);

} // namespace id5100

#endif // ID5100_CAL_HPP
