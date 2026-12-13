/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RECORDS_ID5100_H
#define RECORDS_ID5100_H

#include <stdint.h>
#include "core/cps.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Codeplug records as the head sends them to the main unit, packed field by
 * field. Channels and contacts are laid out as in OpenRTX's binary codeplug
 * (v0.2) on a little-endian target (packed, bit-fields from bit 0), so a
 * channel_t and a contact_t round-trip byte for byte; LINK_PROTOCOL.md lists
 * the offsets. Settings and the VFO are not records: they go through
 * settings.c and vfo.c into the head's NVM area (store_ID5100_head.h).
 */

#define REC_CHANNEL_LEN 158
#define REC_CONTACT_LEN 39

/**
 * @param c: channel.
 * @param b: output, REC_CHANNEL_LEN bytes.
 */
void rec_packChannel(const channel_t *c, uint8_t *b);

/**
 * @param b: REC_CHANNEL_LEN bytes.
 * @param c: decoded channel.
 */
void rec_unpackChannel(const uint8_t *b, channel_t *c);

/**
 * @param c: contact.
 * @param b: output, REC_CONTACT_LEN bytes.
 */
void rec_packContact(const contact_t *c, uint8_t *b);

/**
 * @param b: REC_CONTACT_LEN bytes.
 * @param c: decoded contact.
 */
void rec_unpackContact(const uint8_t *b, contact_t *c);

#ifdef __cplusplus
}
#endif

#endif /* RECORDS_ID5100_H */
