/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_HEADER_H
#define DSTAR_HEADER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DStar
{

/**
 * Bits of the first flag byte of the radio header (4.1.1c).
 */
enum Flag1 : uint8_t {
    FLAG1_DATA = 0x80,        ///< Data, not voice.
    FLAG1_REPEATER = 0x40,    ///< Through a repeater, not direct.
    FLAG1_INTERRUPTED = 0x20, ///< Transmission interrupted.
    FLAG1_CONTROL = 0x10,     ///< Control signal, not data.
    FLAG1_URGENT = 0x08,      ///< Emergency.
    FLAG1_CODE_MASK = 0x07,   ///< Repeater control code, bits 2 to 0.
};

/**
 * D-STAR radio header (4.1.1c to k): three flag bytes, the destination
 * repeater RPT2, the departure repeater RPT1, the companion UR and the own
 * callsign MY (8 characters each, space padded, RPT2 first on the air), the
 * own callsign suffix (4 characters) and a CRC-16/X-25 of the 39 bytes
 * before it, low byte first.
 *
 * Text setters turn lower case letters to upper case and cut the text to its
 * field; text getters give a NUL terminated string without the padding, into
 * a buffer of the field size plus one.
 */
class Header
{
public:
    /**
     * Constructor: flags zero, text fields blank, no valid CRC.
     */
    Header();

    /**
     * Destructor.
     */
    ~Header();

    /**
     * Set flags to zero and text fields to spaces.
     */
    void clear();

    /**
     * Get a flag byte.
     *
     * @param n: flag byte, 0 to 2.
     * @return its value.
     */
    uint8_t flag(const size_t n) const;

    /**
     * Set a flag byte.
     *
     * @param n: flag byte, 0 to 2.
     * @param value: its value.
     */
    void setFlag(const size_t n, const uint8_t value);

    /**
     * Set the own callsign, MY.
     *
     * @param call: NUL terminated callsign.
     */
    void setMy(const char *call);

    /**
     * Set the own callsign suffix.
     *
     * @param suffix: NUL terminated suffix.
     */
    void setSuffix(const char *suffix);

    /**
     * Set the companion callsign, UR.
     *
     * @param call: NUL terminated callsign.
     */
    void setUr(const char *call);

    /**
     * Set the departure repeater, RPT1.
     *
     * @param call: NUL terminated callsign.
     */
    void setRpt1(const char *call);

    /**
     * Set the destination repeater, RPT2.
     *
     * @param call: NUL terminated callsign.
     */
    void setRpt2(const char *call);

    /**
     * Get the own callsign, MY.
     *
     * @param out: buffer of CALLSIGN_SIZE + 1 bytes.
     */
    void my(char *out) const;

    /**
     * Get the own callsign suffix.
     *
     * @param out: buffer of SUFFIX_SIZE + 1 bytes.
     */
    void suffix(char *out) const;

    /**
     * Get the companion callsign, UR.
     *
     * @param out: buffer of CALLSIGN_SIZE + 1 bytes.
     */
    void ur(char *out) const;

    /**
     * Get the departure repeater, RPT1.
     *
     * @param out: buffer of CALLSIGN_SIZE + 1 bytes.
     */
    void rpt1(char *out) const;

    /**
     * Get the destination repeater, RPT2.
     *
     * @param out: buffer of CALLSIGN_SIZE + 1 bytes.
     */
    void rpt2(char *out) const;

    /**
     * Compute the CRC of the header and store it in its last two bytes.
     */
    void updateCrc();

    /**
     * Check the CRC in the last two bytes against the rest of the header.
     *
     * @return true if it matches.
     */
    bool crcValid() const;

    /**
     * Access a byte of the header, in the order of the air.
     *
     * @param i: byte index, 0 to HEADER_SIZE - 1.
     * @return the byte.
     */
    uint8_t &operator[](const size_t i)
    {
        return bytes[i];
    }

    /**
     * Read a byte of the header, in the order of the air.
     *
     * @param i: byte index, 0 to HEADER_SIZE - 1.
     * @return the byte.
     */
    const uint8_t &operator[](const size_t i) const
    {
        return bytes[i];
    }

    /**
     * Get the header bytes.
     *
     * @return the HEADER_SIZE bytes.
     */
    uint8_t *data()
    {
        return bytes.data();
    }

    /**
     * Get the header bytes.
     *
     * @return the HEADER_SIZE bytes.
     */
    const uint8_t *data() const
    {
        return bytes.data();
    }

private:
    /**
     * Write text into a field, upper case and space padded.
     *
     * @param offset: first byte of the field.
     * @param size: field size.
     * @param text: NUL terminated text.
     */
    void setField(const size_t offset, const size_t size, const char *text);

    /**
     * Read a field without its padding.
     *
     * @param offset: first byte of the field.
     * @param size: field size.
     * @param out: buffer of size + 1 bytes.
     */
    void field(const size_t offset, const size_t size, char *out) const;

    /**
     * Compute the CRC of the 39 bytes it covers.
     *
     * @return the CRC.
     */
    uint16_t crc() const;

    static constexpr size_t FLAGS = 3;          ///< Flag bytes.
    static constexpr size_t RPT2_OFFSET = 3;    ///< Destination repeater.
    static constexpr size_t RPT1_OFFSET = 11;   ///< Departure repeater.
    static constexpr size_t UR_OFFSET = 19;     ///< Companion callsign.
    static constexpr size_t MY_OFFSET = 27;     ///< Own callsign.
    static constexpr size_t SUFFIX_OFFSET = 35; ///< Own callsign suffix.

    std::array<uint8_t, HEADER_SIZE> bytes;     ///< The header, CRC included.
};

} /* DStar */

#endif /* DSTAR_HEADER_H */
