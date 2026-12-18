/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Burst.h"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/Trellis.hpp"
#include "core/crc.h"
#include <cerrno>
#include <cstring>

using namespace DMR;

/*
 * CRC masks of the data types, ETSI TS 102 361-1 table B.21 (V2.5.1, page
 * 141): three octets for the Reed-Solomon parity of a link control, two for
 * the CRC-CCITT of a CSBK or a data header.
 */
static constexpr uint8_t VOICE_HEADER_MASK = 0x96;
static constexpr uint8_t TERMINATOR_MASK = 0x99;
static constexpr uint16_t CSBK_CRC_MASK = 0xA5A5;
static constexpr uint16_t DATA_HEADER_CRC_MASK = 0xCCCC;

/* The CRC-CCITT is sent inverted, B.3.7 (page 135) */
static constexpr uint16_t CRC_INVERT = 0xFFFF;

static constexpr size_t RS_PARITY = 3;
static constexpr size_t CRC_BYTES = 2;
static constexpr size_t CRC_BODY = INFO_BYTES - CRC_BYTES;

/* Octets a CSBK is handed up with: its CRC stays here, as on the HR_C6000 */
static constexpr size_t CSBK_RX_BYTES = CRC_BODY;

size_t DMR::blockLength(const uint8_t dataType)
{
    switch (dataType) {
        case DMR_DATA_VOICE_HEADER:
        case DMR_DATA_TERMINATOR:
            return LC_BYTES;
        case DMR_DATA_CSBK:
        case DMR_DATA_HEADER:
        case DMR_DATA_RATE_HALF:
            return INFO_BYTES;
        case DMR_DATA_RATE_3_4:
            return Trellis::DATA_BYTES;
        default:
            return 0;
    }
}

/**
 * Mask of the Reed-Solomon parity of a link control, by data type.
 */
static uint8_t lcMask(const uint8_t dataType)
{
    return (dataType == DMR_DATA_VOICE_HEADER) ? VOICE_HEADER_MASK :
                                                 TERMINATOR_MASK;
}

/**
 * Mask of the CRC of a CSBK or a data header, by data type.
 */
static uint16_t crcMask(const uint8_t dataType)
{
    return (dataType == DMR_DATA_CSBK) ? CSBK_CRC_MASK : DATA_HEADER_CRC_MASK;
}

static uint16_t blockCrc(const uint8_t *block, const uint8_t dataType)
{
    return crc_ccitt(block, CRC_BODY) ^ CRC_INVERT ^ crcMask(dataType);
}

int DMR::encodeBlock(const uint8_t dataType, const uint8_t *content,
                     uint8_t *burst)
{
    uint8_t info[INFO_BYTES];

    switch (dataType) {
        case DMR_DATA_VOICE_HEADER:
        case DMR_DATA_TERMINATOR:
            memcpy(info, content, LC_BYTES);
            rs129Encode(info, &info[LC_BYTES]);
            for (size_t i = 0; i < RS_PARITY; i++)
                info[LC_BYTES + i] ^= lcMask(dataType);
            break;

        case DMR_DATA_CSBK:
        case DMR_DATA_HEADER: {
            memcpy(info, content, CRC_BODY);
            const uint16_t crc = blockCrc(info, dataType);
            info[CRC_BODY] = static_cast<uint8_t>(crc >> 8);
            info[CRC_BODY + 1] = static_cast<uint8_t>(crc);
            break;
        }

        case DMR_DATA_RATE_HALF:
            memcpy(info, content, INFO_BYTES);
            break;

        case DMR_DATA_RATE_3_4:
            Trellis::encode(content, burst);
            return 0;

        default:
            return -ENOTSUP;
    }

    bptc19696Encode(info, burst);
    return 0;
}

/**
 * Check the parity of a link control and remove it.
 */
static int checkLc(uint8_t *info, const uint8_t dataType)
{
    for (size_t i = 0; i < RS_PARITY; i++)
        info[LC_BYTES + i] ^= lcMask(dataType);

    return rs129Check(info) ? 0 : -EBADMSG;
}

/**
 * Check the CRC of a CSBK or a data header.
 */
static int checkCrc(const uint8_t *info, const uint8_t dataType)
{
    const uint16_t crc = blockCrc(info, dataType);
    const uint16_t sent = static_cast<uint16_t>((info[CRC_BODY] << 8)
                                                | info[CRC_BODY + 1]);

    return (crc == sent) ? 0 : -EBADMSG;
}

int DMR::decodeBlock(const uint8_t dataType, const uint8_t *burst,
                     uint8_t *content, size_t *length)
{
    *length = 0;

    if (blockLength(dataType) == 0)
        return -ENOTSUP;

    if (dataType == DMR_DATA_RATE_3_4) {
        Trellis::decode(burst, content);
        *length = Trellis::DATA_BYTES;
        return 0;
    }

    uint8_t info[INFO_BYTES];
    int ret = bptc19696Decode(burst, info);

    switch (dataType) {
        case DMR_DATA_VOICE_HEADER:
        case DMR_DATA_TERMINATOR:
            if (ret == 0)
                ret = checkLc(info, dataType);
            *length = LC_BYTES;
            break;

        case DMR_DATA_CSBK:
            if (ret == 0)
                ret = checkCrc(info, dataType);
            *length = CSBK_RX_BYTES;
            break;

        case DMR_DATA_HEADER:
            if (ret == 0)
                ret = checkCrc(info, dataType);
            *length = INFO_BYTES;
            break;

        default:
            *length = INFO_BYTES;
            break;
    }

    memcpy(content, info, *length);
    return ret;
}

int DMR::buildDataBurst(const uint8_t dataType, const uint8_t *content,
                        const uint8_t colorCode, const uint64_t dataSync,
                        uint8_t *burst)
{
    memset(burst, 0x00, BURST_BYTES);

    const int ret = encodeBlock(dataType, content, burst);
    if (ret < 0)
        return ret;

    setSlotType(burst, colorCode, dataType);
    setSync(burst, dataSync);
    return 0;
}
