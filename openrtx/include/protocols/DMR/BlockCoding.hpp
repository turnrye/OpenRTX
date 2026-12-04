/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_BLOCK_CODING_H
#define DMR_BLOCK_CODING_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/*
 * The content of a data or control burst, coded as its data type asks, for
 * the software baseband: what a DMR chip such as the HR_C6000 does in
 * silicon between the octets the layers above deal in and the information
 * fields of the burst. The octets are those of the received burst structure
 * and of the data bursts handed to the baseband (protocols/DMR/Burst.h).
 */

namespace DMR
{

/**
 * Get the octets of content of a data type, as the layers above hand them
 * over to transmit: a link control without its parity, a CSBK and a data
 * header with room for their CRC, and the blocks.
 *
 * @param dataType: the data type, an enum dmrDataType.
 * @return the octets, 0 for a data type that is not coded here.
 */
size_t blockLength(const uint8_t dataType);

/**
 * Code the content of a data or control burst into its information fields,
 * filling in what a chip would: the parity of a link control, the CRC of a
 * CSBK or a data header, with the mask of the data type, ETSI TS 102 361-1
 * B.3.6, B.3.7, B.3.8 and table B.21, then the BPTC (196,96) or, for a rate
 * 3/4 block, the trellis code.
 *
 * @param dataType: the data type, an enum dmrDataType.
 * @param content: blockLength() octets, the last 2 of a CSBK or a data
 * header being overwritten with its CRC.
 * @param burst: the burst, BURST_BYTES octets, its other fields left alone.
 * @return 0 on success, -ENOTSUP for a data type not coded here.
 */
int encodeBlock(const uint8_t dataType, const uint8_t *content, uint8_t *burst);

/**
 * Decode the information fields of a data or control burst, as the HR_C6000
 * hands them to the layers above: a link control without its parity, a CSBK
 * without its CRC, a data header with its CRC, the blocks.
 *
 * @param dataType: the data type, an enum dmrDataType.
 * @param burst: the burst, BURST_BYTES octets.
 * @param content: the decoded octets, up to 18.
 * @param length: octets decoded, 0 for a data type not decoded here.
 * @return 0 if the content passed its checks, -EBADMSG if its error
 * correction or its checksum failed, -ENOTSUP for a data type not decoded
 * here.
 */
int decodeBlock(const uint8_t dataType, const uint8_t *burst, uint8_t *content,
                size_t *length);

/**
 * Build a whole data or control burst: its content coded as encodeBlock()
 * does, the slot type and the data sync of its source.
 *
 * @param dataType: the data type, an enum dmrDataType.
 * @param content: blockLength() octets.
 * @param colorCode: colour code, 0 to 15.
 * @param dataSync: data sync of the source, MS_DATA_SYNC from a radio.
 * @param burst: the burst, BURST_BYTES octets.
 * @return 0 on success, -ENOTSUP for a data type not coded here.
 */
int buildDataBurst(const uint8_t dataType, const uint8_t *content,
                   const uint8_t colorCode, const uint64_t dataSync,
                   uint8_t *burst);

} // namespace DMR

#endif // DMR_BLOCK_CODING_H
