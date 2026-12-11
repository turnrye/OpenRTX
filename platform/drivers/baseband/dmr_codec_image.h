/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CODEC_IMAGE_H
#define DMR_CODEC_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A DMR vocoder image, as scripts/dmr_vocoder_tool.py writes it into a
 * radio's vocoder partition: a header, then the codec at the address it was
 * relocated to. The image comes from a firmware the user owns; OpenRTX ships
 * none, only this format. All fields are little endian.
 */

#define DMR_CODEC_IMAGE_MAGIC "ORTXAMBE" ///< First 8 bytes of an image
#define DMR_CODEC_IMAGE_VERSION 1        ///< Header version
#define DMR_CODEC_IMAGE_HEADER_LEN 100   ///< Header length, with its CRC

/** Calling conventions of the codecs an image can carry. */
enum dmrCodecAbi {
    DMR_CODEC_ABI_TYT_V1 = 1, ///< The one dmr_codec.c drives
};

/** Entry points of DMR_CODEC_ABI_TYT_V1, in header order. */
enum dmrCodecEntry {
    DMR_CODEC_INIT_ENC = 0, ///< Initialise the encoder state
    DMR_CODEC_INIT_DEC,     ///< Initialise the decoder state
    DMR_CODEC_CFG_ENC,      ///< Encoder configuration
    DMR_CODEC_CFG_A,        ///< Encoder settings
    DMR_CODEC_CFG_B,        ///< Decoder settings
    DMR_CODEC_ENCODE,       ///< Encode half a frame
    DMR_CODEC_ENCODE_ECC,   ///< Add the FEC to an encoded frame
    DMR_CODEC_DECODE,       ///< Decode half a frame
    DMR_CODEC_ECC_INIT,     ///< Initialise an FEC state
    DMR_CODEC_FEC_DEC,      ///< Correct a received frame
    DMR_CODEC_FEC_STATS,    ///< Read the FEC statistics
    DMR_CODEC_DEC_SETSTATS, ///< Hand the statistics to the decoder
    DMR_CODEC_ENTRY_NUM,    ///< Number of entry points
};

/** A checked image: where its entry points are. */
struct dmrCodecImage {
    uintptr_t entries[DMR_CODEC_ENTRY_NUM]; ///< Thumb addresses
    uint32_t length;                        ///< Codec length, in bytes
    char profile[17];                       ///< Donor profile name
};

/**
 * Check a vocoder image where it lies in memory, and find its entry points.
 * The image must sit at the address the tool built it for, its header and
 * codec CRCs must match and its calling convention must be one we drive.
 *
 * @param image: start of the image, the vocoder partition.
 * @param size: size of the partition, in bytes.
 * @param found: the entry points, filled when the image is good.
 * @return 0 on success, -ENOENT when the partition holds no image,
 * -EBADMSG when the image is damaged or built for another address,
 * -ENOTSUP for a header version or calling convention we don't know.
 */
int dmrCodecImage_check(const uint8_t *image, size_t size,
                        struct dmrCodecImage *found);

#ifdef __cplusplus
}
#endif

#endif // DMR_CODEC_IMAGE_H
