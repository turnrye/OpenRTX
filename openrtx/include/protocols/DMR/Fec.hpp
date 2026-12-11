/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2012 Ian Wraith
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_FEC_H
#define DMR_FEC_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/*
 * The error control codes of DMR layer 2 that a DMR chip such as the
 * HR_C6000 applies in silicon, for the software baseband: ETSI TS 102 361-1
 * Annex B. Ported from MMDVMHost (Hamming.cpp, Golay2087.cpp, QR1676.cpp,
 * RS129.cpp, BPTC19696.cpp, DMREmbeddedData.cpp), GPL-2.0-or-later.
 *
 * The short block codes are decoded by searching the nearest code word,
 * which needs no syndrome table. The decoders return how many bits they
 * corrected, or -EBADMSG for a word the code cannot correct.
 */

namespace DMR
{

/**
 * Encode the 8 bits of a slot type with its Golay (20,8,7) code, B.3.1.
 *
 * @param data: colour code in the high nibble, data type in the low one.
 * @return the 20-bit code word, data in the 8 most significant bits.
 */
uint32_t golay2087Encode(const uint8_t data);

/**
 * Decode a Golay (20,8,7) code word, correcting up to 3 errors.
 *
 * @param code: received code word, 20 bits.
 * @param data: decoded data bits.
 * @return bits corrected, or -EBADMSG past the reach of the code.
 */
int golay2087Decode(const uint32_t code, uint8_t *data);

/**
 * Encode the 7 bits of an EMB with its quadratic residue (16,7,6) code,
 * B.3.2.
 *
 * @param data: colour code, PI and LCSS, in the 7 least significant bits.
 * @return the 16-bit code word, data in the 7 most significant bits.
 */
uint16_t qr1676Encode(const uint8_t data);

/**
 * Decode a quadratic residue (16,7,6) code word, correcting up to 2 errors.
 *
 * @param code: received code word.
 * @param data: decoded 7 data bits.
 * @return bits corrected, or -EBADMSG past the reach of the code.
 */
int qr1676Decode(const uint16_t code, uint8_t *data);

/**
 * Compute the Reed-Solomon (12,9) parity of a full link control, B.3.6.
 *
 * @param lc: LC_BYTES octets.
 * @param parity: the 3 parity octets, in the order they are sent.
 */
void rs129Encode(const uint8_t *lc, uint8_t *parity);

/**
 * Check the Reed-Solomon (12,9) parity of a full link control.
 *
 * @param data: LC_BYTES octets and their 3 parity octets, masks removed.
 * @return true if the parity matches.
 */
bool rs129Check(const uint8_t *data);

/**
 * Compute the 5-bit checksum of an embedded link control, B.3.11.
 *
 * @param lc: LC_BYTES octets.
 * @return the octets summed, modulo 31.
 */
uint8_t crc5(const uint8_t *lc);

/**
 * Encode 96 bits with the BPTC (196,96) code, B.1.1, and place the coded
 * bits in the information fields of a burst, its bits 0 to 97 and 166 to
 * 263, leaving the other bits as they are.
 *
 * @param data: INFO_BYTES octets.
 * @param burst: the burst, BURST_BYTES octets.
 */
void bptc19696Encode(const uint8_t *data, uint8_t *burst);

/**
 * Decode the BPTC (196,96) code in the information fields of a burst,
 * correcting the rows and columns with their Hamming codes.
 *
 * @param burst: the burst, BURST_BYTES octets.
 * @param data: the decoded INFO_BYTES octets.
 * @return 0 if the matrix came out consistent, -EBADMSG if errors are left.
 */
int bptc19696Decode(const uint8_t *burst, uint8_t *data);

/**
 * Encode the 72 bits of a full link control for the embedded signalling of
 * a voice superframe, B.2.1: with its checksum, into a matrix of 8 rows of
 * 16 bits, rows of Hamming (16,11,4) and a column parity row, read out
 * column by column.
 *
 * @param lc: LC_BYTES octets.
 * @param coded: the 128 coded bits, 16 octets: the four fragments of bursts
 * B to E, EMBEDDED_BYTES octets each, in order.
 */
void embeddedLcEncode(const uint8_t *lc, uint8_t *coded);

/**
 * Decode the 128 bits of an embedded link control and check its checksum.
 *
 * @param coded: the four fragments, 16 octets.
 * @param lc: the decoded LC_BYTES octets.
 * @return 0 on success, -EBADMSG if the code or the checksum fails.
 */
int embeddedLcDecode(const uint8_t *coded, uint8_t *lc);

/**
 * Decode the Hamming (7,4,3) code of the TACT of a CACH, B.3.3.
 *
 * @param code: the 7 bits as sent, AT, TC, LCSS, then the parity, the first
 * in bit 6.
 * @return the 4 data bits, AT in bit 3, an error corrected.
 */
uint8_t hamming743Decode(const uint8_t code);

/**
 * Encode the 4 data bits of a TACT with its Hamming (7,4,3) code.
 *
 * @param data: AT in bit 3, TC in bit 2, LCSS in bits 1 and 0.
 * @return the 7 bits as sent, the first in bit 6.
 */
uint8_t hamming743Encode(const uint8_t data);

} // namespace DMR

#endif // DMR_FEC_H
