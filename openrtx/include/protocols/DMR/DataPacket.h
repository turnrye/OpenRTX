/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_DATAPACKET_H
#define DMR_DATAPACKET_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/DMR/DataHeader.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Coding rates of the data blocks, ETSI TS 102 361-1 clause 6.2, table 6.1
 * (page 46). Every block of a packet has the same rate.
 */
enum dmrDataRate {
    DMR_RATE_1_2 = 0, ///< Rate 1/2, BPTC(196,96): data type 7.
    DMR_RATE_3_4 = 1, ///< Rate 3/4, trellis: data type 8.
    DMR_RATE_1 = 2,   ///< Rate 1, uncoded: data type 10.
};

/** Octets of a rate 1/2 block, as the baseband hands it over. */
#define DMR_BLOCK_1_2_LENGTH 12

/** Octets of a rate 3/4 block. */
#define DMR_BLOCK_3_4_LENGTH 18

/** Octets of a rate 1 block, the longest. */
#define DMR_BLOCK_1_LENGTH 24

/** Octets of the message CRC at the end of the last block. */
#define DMR_MESSAGE_CRC_LENGTH 4

/**
 * Most octets of user data a packet may carry here, pad and message CRC
 * included: 64 unconfirmed rate 1/2 blocks. A text message of a few hundred
 * characters fits, as does any short data message of the rate 1/2 the
 * standard applications use; a longer packet is refused rather than cut.
 * The standard allows up to 127 blocks.
 */
#define DMR_DATA_MAX_OCTETS 768

/** Most blocks a packet may count, the 7-bit blocks to follow. */
#define DMR_DATA_MAX_BLOCKS 127

/** Octets of the retry flags in a selective response, C_RDATA. */
#define DMR_RETRY_FLAGS_LENGTH 8

/**
 * A data packet being received: its header, then its blocks.
 *
 * The packet has a fixed size, so it can live in a static buffer or one
 * allocation that lasts for the whole operating mode. Blocks are stored at
 * the place their position gives them: the serial number of a confirmed
 * block, or the count of blocks received so far for an unconfirmed one.
 */
struct dmrDataPacket {
    struct dmrDataHeader header;       ///< First header of the packet.
    struct dmrDataHeader proprietary;  ///< Proprietary header, if one came.
    uint8_t data[DMR_DATA_MAX_OCTETS]; ///< User data, by position.
    uint8_t received[(DMR_DATA_MAX_BLOCKS + 7) / 8]; ///< Bit n: block n.
    uint8_t blocks;    ///< Data blocks expected, headers excluded.
    uint8_t count;     ///< Data blocks received, duplicates excluded.
    uint8_t arrivals;  ///< Data blocks that arrived, for unconfirmed ones.
    uint8_t rate;      ///< An enum dmrDataRate, from the first block.
    uint8_t blockSize; ///< User data octets per block, at that rate.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t active         : 1, ///< A header has started the packet.
            hasRate        : 1, ///< The first block has set the rate.
            hasProprietary : 1, ///< A proprietary header came.
            _reserved      : 5;
    // clang-format on
};

/**
 * Start receiving a new packet from its first header, forgetting any earlier
 * one.
 *
 * @param packet: packet.
 * @param header: the first header, as dmrDataHeader_parse() read it.
 * @return 0 on success, -ENOTSUP for a header that starts no packet with
 * blocks (a proprietary header, status/precoded data), -EINVAL
 * for a header with no blocks to follow; the packet is left inactive on
 * failure.
 */
int dmrDataPacket_start(struct dmrDataPacket *packet,
                        const struct dmrDataHeader *header);

/**
 * Add a further header that arrived after the first one, such as the
 * proprietary header. It counts as one of the blocks to follow.
 *
 * @param packet: packet.
 * @param header: the header, as dmrDataHeader_parse() read it.
 * @return 0 on success, -EPROTO if no packet is active or data blocks have
 * already arrived, -ENOTSUP for a header other than a proprietary one.
 */
int dmrDataPacket_addHeader(struct dmrDataPacket *packet,
                            const struct dmrDataHeader *header);

/**
 * Add a data block.
 *
 * A confirmed block is checked with its CRC-9 and stored by its serial
 * number; one that fails is dropped, so that a selective response asks for it
 * again. An unconfirmed block has no check of its own and is stored in
 * arrival order: report a block lost by the baseband with
 * dmrDataPacket_skipBlock(), or the message CRC will reject the packet.
 *
 * @param packet: packet.
 * @param rate: coding rate, from the data type of the burst.
 * @param octets: the block, 12, 18 or 24 octets by rate.
 * @return 0 when the block is stored, -EPROTO if no packet is active,
 * -EINVAL for a rate other than that of the earlier blocks or one that
 * makes the packet too long, -EBADMSG for a confirmed block whose CRC-9
 * fails, -ERANGE for a serial number or a block beyond those announced,
 * -EALREADY for a block already received.
 */
int dmrDataPacket_addBlock(struct dmrDataPacket *packet,
                           const enum dmrDataRate rate, const uint8_t *octets);

/**
 * Account for an unconfirmed block the baseband lost, so that later blocks
 * keep their place. It is left missing.
 *
 * @param packet: packet.
 * @return 0 on success, -EPROTO if no packet is active, -ERANGE if every
 * announced block has arrived.
 */
int dmrDataPacket_skipBlock(struct dmrDataPacket *packet);

/**
 * Tell whether every announced block has arrived.
 *
 * @param packet: packet.
 * @return true when the packet can be finished.
 */
bool dmrDataPacket_complete(const struct dmrDataPacket *packet);

/**
 * Check a complete packet with its message CRC and give its user data, pad
 * and CRC removed.
 *
 * @param packet: packet.
 * @param payload: set to the user data, inside the packet.
 * @param length: set to the number of octets of user data.
 * @return 0 on success, -EPROTO if no packet is active, -EAGAIN if blocks
 * are missing, -EBADMSG if the message CRC fails, -EMSGSIZE if the pad
 * count is larger than the data.
 */
int dmrDataPacket_finish(const struct dmrDataPacket *packet,
                         const uint8_t **payload, size_t *length);

/**
 * Build the response that answers a confirmed packet, ETSI TS 102 361-3
 * clause 5.4.2.2 (page 27): an acknowledgement when every block and the
 * message CRC check, a selective one listing the missing blocks, or a
 * negative one when the message CRC fails.
 * The message CRC is the caller's to check, as the packet tells which one
 * applies: dmrDataPacket_finish() for a standard packet, dmrMnis_finish() for
 * one behind a Motorola MNIS header.
 *
 * @param packet: packet.
 * @param ownId: the answering station.
 * @param crcOk: the message CRC of a complete packet passed; ignored while
 * blocks are missing.
 * @param header: destination for the response header.
 * @param flags: destination for the retry flags of a selective response,
 * DMR_RETRY_FLAGS_LENGTH octets; the caller builds the C_RDATA block from
 * them with dmrData_buildBlocks().
 * @return 0 for a response with a header only, 1 for a selective one that
 * needs the retry flags block, -EPROTO if no confirmed packet is active,
 * -E2BIG if blocks are missing and it has more than one flags block can
 * list.
 */
int dmrDataPacket_buildResponse(const struct dmrDataPacket *packet,
                                const uint32_t ownId, const bool crcOk,
                                struct dmrDataHeader *header, uint8_t *flags);

/**
 * Octets of user data one block carries.
 *
 * @param rate: coding rate.
 * @param confirmed: true for confirmed blocks, which give two octets to the
 * serial number and the CRC-9.
 * @return the octets.
 */
size_t dmrData_blockData(const enum dmrDataRate rate, const bool confirmed);

/**
 * Split user data into the blocks of a packet, ETSI TS 102 361-1 clause 8.2.2
 * (page 79): pad it with zeros, append the message CRC, and for confirmed
 * blocks number them and add a CRC-9 each. The block count and the pad go
 * into the header: blocks to follow and pad octets for packet data, appended
 * blocks and bit padding for short data. The header must have its format,
 * and its A flag for short data, set first, as they choose the block layout.
 *
 * @param header: the header of the packet, updated.
 * @param rate: coding rate.
 * @param payload: user data.
 * @param length: octets of user data.
 * @param blocks: destination for the blocks, one after another.
 * @param size: size of the destination.
 * @return the number of blocks on success, -EMSGSIZE if they would not fit
 * in the destination, the packet limit or the header fields.
 */
int dmrData_buildBlocks(struct dmrDataHeader *header,
                        const enum dmrDataRate rate, const uint8_t *payload,
                        const size_t length, uint8_t *blocks,
                        const size_t size);

/**
 * Compute the message CRC, ETSI TS 102 361-1 clause B.3.9 (page 139).
 *
 * The octets go in as 16-bit words, the second octet of each pair first,
 * through the generator 0x04C11DB7 from a zero register with no final
 * inversion. The result goes out least significant octet first, as figure
 * B.8C draws it; the clause text, which puts x31 first, contradicts the
 * figure, and real radios follow the figure.
 *
 * @param data: user data and pad, an even number of octets.
 * @param length: octets.
 * @param crc: destination for the four CRC octets, in transmission order.
 */
void dmrData_messageCrc(const uint8_t *data, const size_t length, uint8_t *crc);

#ifdef __cplusplus
}
#endif

#endif /* DMR_DATAPACKET_H */
