/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_BITS_H
#define DMR_BITS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace DMR
{

/**
 * Read a bit of a bit string, bit 0 being the most significant bit of the
 * first octet, the order bursts and their fields are sent in.
 *
 * @param bits: the bit string.
 * @param pos: position of the bit.
 * @return the bit.
 */
bool getBit(const uint8_t *bits, const size_t pos);

/**
 * Write a bit of a bit string, in the order of getBit().
 *
 * @param bits: the bit string.
 * @param pos: position of the bit.
 * @param value: the bit.
 */
void setBit(uint8_t *bits, const size_t pos, const bool value);

} // namespace DMR

#endif // DMR_BITS_H
