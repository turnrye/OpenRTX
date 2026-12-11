/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <string.h>

#include "core/crc.h"
#include "dmr_codec_image.h"

/* Header field offsets, as scripts/dmr_vocoder_tool.py packs them */
enum headerField {
    OFF_VERSION = 8,       ///< Header version
    OFF_ABI = 10,          ///< Calling convention
    OFF_CODEC_OFFSET = 12, ///< Codec offset in the image
    OFF_LOAD_ADDR = 16,    ///< Address the codec runs from
    OFF_LENGTH = 20,       ///< Codec length
    OFF_CODEC_CRC = 24,    ///< Codec CRC32
    OFF_PROFILE = 28,      ///< Donor profile name, PROFILE_LEN bytes
    OFF_ENTRY_COUNT = 44,  ///< Number of entry points
    OFF_ENTRIES = 48,      ///< Entry point offsets in the codec
    OFF_HEADER_CRC = 96,   ///< CRC32 of the header fields
};

/* Length of the donor profile name field */
#define PROFILE_LEN 16

/**
 * Read a little endian 16-bit field.
 *
 * @param p: the field.
 * @return its value.
 */
static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/**
 * Read a little endian 32-bit field.
 *
 * @param p: the field.
 * @return its value.
 */
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

int dmrCodecImage_check(const uint8_t *image, size_t size,
                        struct dmrCodecImage *found)
{
    const size_t magicLen = sizeof(DMR_CODEC_IMAGE_MAGIC) - 1;

    if ((size < DMR_CODEC_IMAGE_HEADER_LEN)
        || (memcmp(image, DMR_CODEC_IMAGE_MAGIC, magicLen) != 0))
        return -ENOENT;

    uint32_t headerCrc = crc_32(image, OFF_HEADER_CRC);
    if (headerCrc != get32(image + OFF_HEADER_CRC))
        return -EBADMSG;

    if ((get16(image + OFF_VERSION) != DMR_CODEC_IMAGE_VERSION)
        || (get16(image + OFF_ABI) != DMR_CODEC_ABI_TYT_V1)
        || (get16(image + OFF_ENTRY_COUNT) != DMR_CODEC_ENTRY_NUM))
        return -ENOTSUP;

    const uint32_t codecOffset = get32(image + OFF_CODEC_OFFSET);
    const uint32_t length = get32(image + OFF_LENGTH);
    if ((codecOffset < DMR_CODEC_IMAGE_HEADER_LEN) || (codecOffset > size)
        || (length > size - codecOffset))
        return -EBADMSG;

    // The codec is relocated for one address: it must run from there
    const uint8_t *codec = image + codecOffset;
    if (get32(image + OFF_LOAD_ADDR) != (uint32_t)(uintptr_t)codec)
        return -EBADMSG;

    if (crc_32(codec, length) != get32(image + OFF_CODEC_CRC))
        return -EBADMSG;

    for (size_t i = 0; i < DMR_CODEC_ENTRY_NUM; i++) {
        uint32_t entry = get32(image + OFF_ENTRIES + (4 * i));
        // Thumb code, inside the codec
        if (((entry & 1u) == 0) || ((entry & ~1u) >= length))
            return -EBADMSG;

        found->entries[i] = (uintptr_t)codec + entry;
    }

    found->length = length;
    memcpy(found->profile, image + OFF_PROFILE, PROFILE_LEN);
    found->profile[PROFILE_LEN] = '\0';

    return 0;
}
