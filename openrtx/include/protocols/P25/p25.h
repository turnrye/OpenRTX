/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_PROTOCOL_H
#define P25_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>

/**
 * Maximum payload data bytes for a P25 packet: the same inbox pool size as
 * M17 (the packet must fit the shared MSG_PKT_MAX_SIZE buffer).  Longer
 * texts are rejected with -EMSGSIZE before framing.
 */
#define P25_MAX_PACKET_DATA 825U

/**
 * Size of the src/dst address strings in front of a p25Packet payload.
 */
#define P25_PKT_HEADER offsetof(struct p25Packet, payload)

/**
 * P25 broadcast logical link ID (Table: special CIDs).
 */
#define P25_BROADCAST_LLID 0x00FFFFFFU

/**
 * The broadcast logical link ID as an inbox address: P25_BROADCAST_LLID in
 * decimal.
 */
#define P25_BROADCAST_ADDR "16777215"

/**
 * Enhanced addressing SAP identifier (TIA-102.BAAA-B 5.7), the SAP that
 * carries a second header block with the source address.
 */
#define P25_EA_SAP 0x1FU

/**
 * Packet data SAP identifier, the message SAP carried in the second
 * header of an enhanced addressing packet.
 */
#define P25_PACKET_DATA_SAP 0x04U

/**
 * P25 packet buffer with embedded src/dst addresses.
 *
 * P25 addresses are 24-bit radio IDs, stored here as decimal strings
 * ("16777215" is the widest, plus NUL).  The caller populates src, dst and
 * payload, then passes a pointer to this struct as pktDesc.buffer to
 * rtx_addPacketTx().  The size field of the descriptor must be
 * P25_PKT_HEADER + payload_len.
 *
 * On RX, the deframer writes directly into the payload region; the src/dst
 * fields are populated from the packet header and second header blocks by
 * the OpMode layer.
 */
struct p25Packet {
    char src[10];
    char dst[10];
    uint8_t payload[P25_MAX_PACKET_DATA];
} __attribute__((packed));

#endif /* P25_PROTOCOL_H */
