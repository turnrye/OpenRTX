/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CPS_RECORDS_H
#define CPS_RECORDS_H

#include "core/cps.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Codeplug records as the radio stores them for its UIs, packed field by
 * field: channels and contacts laid out as in OpenRTX's binary codeplug
 * (v0.2) on a little-endian target (packed, bit-fields from bit 0), whatever
 * the processor packing them. A bank is its name, a 16-bit channel count and
 * the 16-bit channel indexes.
 */

#define CPS_RECORD_CHANNEL_LEN 158 ///< A channel record
#define CPS_RECORD_CONTACT_LEN 39  ///< A contact record
#define CPS_RECORD_BANK_HDR_LEN 34 ///< A bank's name and count
#define CPS_RECORD_BANK_MAX_CH 239 ///< Channels a bank record holds

/**
 * Pack a channel.
 *
 * @param c: channel.
 * @param b: filled with the record, CPS_RECORD_CHANNEL_LEN bytes.
 */
void cpsRecord_packChannel(const channel_t *c, uint8_t *b);

/**
 * Unpack a channel.
 *
 * @param b: record, CPS_RECORD_CHANNEL_LEN bytes.
 * @param c: filled with the channel.
 */
void cpsRecord_unpackChannel(const uint8_t *b, channel_t *c);

/**
 * Pack a contact.
 *
 * @param c: contact.
 * @param b: filled with the record, CPS_RECORD_CONTACT_LEN bytes.
 */
void cpsRecord_packContact(const contact_t *c, uint8_t *b);

/**
 * Unpack a contact.
 *
 * @param b: record, CPS_RECORD_CONTACT_LEN bytes.
 * @param c: filled with the contact.
 */
void cpsRecord_unpackContact(const uint8_t *b, contact_t *c);

/**
 * Write a 16-bit field of a record, little-endian.
 *
 * @param p: field.
 * @param v: value.
 */
void cpsRecord_put16(uint8_t *p, const uint16_t v);

/**
 * Read a 16-bit field of a record, little-endian.
 *
 * @param p: field.
 * @return its value.
 */
uint16_t cpsRecord_get16(const uint8_t *p);

#ifdef __cplusplus
}
#endif

#endif // CPS_RECORDS_H
