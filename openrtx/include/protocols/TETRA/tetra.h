/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_PROTOCOL_H
#define TETRA_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Longest text of a short data message, in bytes of UTF-8 and with its
 * terminator: an SDS type 4 carries 2047 bits at most.
 */
#define TETRA_TEXT_SIZE 256U

/**
 * Size of the fields ahead of the text in a struct tetraPacket.
 */
#define TETRA_PKT_HEADER offsetof(struct tetraPacket, text)

/**
 * The short subscriber identity every radio answers to, and the same as
 * text.
 */
#define TETRA_BROADCAST_SSI 0xFFFFFFU
#define TETRA_BROADCAST_ADDR "16777215"

/**
 * What a short data message carries.
 */
enum tetraSdsKind {
    TETRA_SDS_KIND_TEXT = 0, ///< Text, in the text field.
    TETRA_SDS_KIND_STATUS,   ///< A pre-coded status, in the status field.
};

/**
 * Short data message exchanged between the TETRA operating mode and the
 * messaging layer through a packet descriptor.
 */
struct tetraPacket {
    char src[10];               ///< Sender identity, decimal.
    char dst[10];               ///< Recipient identity, decimal.
    uint16_t status;            ///< Pre-coded status value.
    uint8_t kind;               ///< An enum tetraSdsKind.
    uint8_t group;              ///< The recipient is a group.
    char text[TETRA_TEXT_SIZE]; ///< Text, UTF-8, NUL terminated.
};

#ifdef __cplusplus
}
#endif

#endif /* TETRA_PROTOCOL_H */
