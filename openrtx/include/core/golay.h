/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef GOLAY_H
#define GOLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Value of golay24_errors() for a word past the reach of the code.
 */
#define GOLAY24_UNCORRECTABLE 0xFFFFFFFFU

/**
 * Value of golay24_decode() and golay24_softDecode() for a word past the
 * reach of the code.
 */
#define GOLAY24_FAILED 0xFFFFU

/**
 * Bits of a Golay (23,12) code word, data then checksum: bits 22 to 0.
 */
#define GOLAY23_MASK 0x007FFFFFU

/**
 * Erasures golay23_erasureDecode() resolves: six, as the code distance is
 * seven.
 */
#define GOLAY23_MAX_ERASURES 6

/**
 * Compute the extended Golay (24,12) code word of a 12-bit value, generator
 * polynomial 0xC75, most significant bit first:
 *
 * +--------+----------+--------+
 * |  data  | checksum | parity |
 * +--------+----------+--------+
 * | 12 bit |   11 bit | 1 bit  |
 * +--------+----------+--------+
 *
 * The first 23 bits are the Golay (23,12) code word of the value. The codes
 * of M17 (LICH), P25 (IMBE, HDU) and the DMR slot type (Golay (20,8), the
 * value's upper four bits zero) are all this one.
 *
 * @param data: 12-bit value, the upper four bits are discarded.
 * @return the 24-bit code word.
 */
uint32_t golay24_encode(const uint16_t data);

/**
 * Find the errors in a Golay (24,12) code word, up to three.
 *
 * @param code: received code word, 24 bits.
 * @return the bits in error, or GOLAY24_UNCORRECTABLE.
 */
uint32_t golay24_errors(const uint32_t code);

/**
 * Decode a Golay (24,12) code word, correcting up to three errors.
 *
 * @param code: received code word, 24 bits.
 * @return the 12-bit value, or GOLAY24_FAILED.
 */
uint16_t golay24_decode(const uint32_t code);

/**
 * Decode a Golay (24,12) code word from soft bits: a Chase decoder that
 * flips every combination of the four least reliable bits and keeps the
 * candidate closest to the received word, if it is clearly the closest.
 *
 * @param soft: the 24 soft bits, first bit first, 0x0000 a confident 0 and
 * 0xFFFF a confident 1.
 * @return the 12-bit value, or GOLAY24_FAILED.
 */
uint16_t golay24_softDecode(const uint16_t *soft);

/**
 * Decode a Golay (23,12) code word, correcting up to three errors: the code
 * is perfect, every word decodes.
 *
 * @param code: received code word, bits 22 to 0.
 * @return the 12-bit value.
 */
uint16_t golay23_decode(const uint32_t code);

/**
 * Decode a Golay (23,12) code word whose unreliable bits are known.
 *
 * Combinations of the erased bits, then of the erased bits and of as many
 * other bits as the code has left to correct, are tried as the errors. Two
 * code words differ in seven bits at least, so a match is the code word
 * sent.
 *
 * @param code: received code word, bits 22 to 0.
 * @param erasures: the unreliable bits, numbered as in the code word.
 * @param data: the 12-bit value.
 * @return 0 if it is the code word that matches, -EBADMSG if none does, or
 * the bits are more than GOLAY23_MAX_ERASURES: data is then decoded
 * from the errors alone, as golay23_decode() does.
 */
int golay23_erasureDecode(const uint32_t code, const uint32_t erasures,
                          uint16_t *data);

#ifdef __cplusplus
}
#endif

#endif // GOLAY_H
