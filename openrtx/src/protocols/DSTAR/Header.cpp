/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * After Lieven AI5US's D-STAR header (github.com/AI5US/OpenRTX, branch
 * dstar), itself after MMDVMHost's CDStarHeader (GPL-2.0-or-later).
 */

#include "protocols/DSTAR/Header.hpp"
#include "core/crc.h"
#include <cstring>

using namespace DStar;

Header::Header()
{
    clear();
}

Header::~Header()
{
}

void Header::clear()
{
    bytes.fill(' ');

    for (size_t i = 0; i < FLAGS; i++)
        bytes[i] = 0x00;

    bytes[HEADER_CRC_OFFSET] = 0x00;
    bytes[HEADER_CRC_OFFSET + 1] = 0x00;
}

uint8_t Header::flag(const size_t n) const
{
    return bytes[n];
}

void Header::setFlag(const size_t n, const uint8_t value)
{
    bytes[n] = value;
}

void Header::setMy(const char *call)
{
    setField(MY_OFFSET, CALLSIGN_SIZE, call);
}

void Header::setSuffix(const char *suffix)
{
    setField(SUFFIX_OFFSET, SUFFIX_SIZE, suffix);
}

void Header::setUr(const char *call)
{
    setField(UR_OFFSET, CALLSIGN_SIZE, call);
}

void Header::setRpt1(const char *call)
{
    setField(RPT1_OFFSET, CALLSIGN_SIZE, call);
}

void Header::setRpt2(const char *call)
{
    setField(RPT2_OFFSET, CALLSIGN_SIZE, call);
}

void Header::my(char *out) const
{
    field(MY_OFFSET, CALLSIGN_SIZE, out);
}

void Header::suffix(char *out) const
{
    field(SUFFIX_OFFSET, SUFFIX_SIZE, out);
}

void Header::ur(char *out) const
{
    field(UR_OFFSET, CALLSIGN_SIZE, out);
}

void Header::rpt1(char *out) const
{
    field(RPT1_OFFSET, CALLSIGN_SIZE, out);
}

void Header::rpt2(char *out) const
{
    field(RPT2_OFFSET, CALLSIGN_SIZE, out);
}

void Header::updateCrc()
{
    const uint16_t value = crc();

    bytes[HEADER_CRC_OFFSET] = static_cast<uint8_t>(value & 0xFF);
    bytes[HEADER_CRC_OFFSET + 1] = static_cast<uint8_t>(value >> 8);
}

bool Header::crcValid() const
{
    const uint16_t value = crc();

    return (bytes[HEADER_CRC_OFFSET] == (value & 0xFF))
        && (bytes[HEADER_CRC_OFFSET + 1] == (value >> 8));
}

void Header::setField(const size_t offset, const size_t size, const char *text)
{
    size_t i = 0;

    for (; (i < size) && (text[i] != '\0'); i++) {
        char c = text[i];
        if ((c >= 'a') && (c <= 'z'))
            c = static_cast<char>(c - 'a' + 'A');

        bytes[offset + i] = static_cast<uint8_t>(c);
    }

    for (; i < size; i++)
        bytes[offset + i] = ' ';
}

void Header::field(const size_t offset, const size_t size, char *out) const
{
    memcpy(out, &bytes[offset], size);

    size_t len = size;
    while ((len > 0) && (out[len - 1] == ' '))
        len--;

    out[len] = '\0';
}

uint16_t Header::crc() const
{
    return crc_x25(bytes.data(), HEADER_CRC_OFFSET);
}
