/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RECORDS_ID5100_H
#define RECORDS_ID5100_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/cps.h"
#include "core/settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Settings and codeplug records as the head sends them to the main unit,
 * packed field by field. Channels and contacts are laid out as in OpenRTX's
 * binary codeplug on a little-endian target (packed, bit-fields from bit 0),
 * so a contact_t round-trips byte for byte and a channel record is the
 * channel_t up to its squelch, M17 destination and meta text;
 * LINK_PROTOCOL.md lists the offsets.
 *
 * The settings record is `version u8 (REC_SETTINGS_VERSION), settings
 * fields (REC_SETTINGS_LEN), VFO channel (LINK_CPS_CHANNEL_LEN)`. Its
 * squelch, M17 CAN, destination and meta text are the VFO channel's. The M17
 * reflector settings are not part of it, and a channel record carries no
 * squelch, destination or meta text.
 */

#define REC_SETTINGS_VERSION 1
#define REC_SETTINGS_LEN 84
#define REC_CHANNEL_LEN 94
#define REC_CONTACT_LEN 39
#define REC_BLOB_LEN (1 + REC_SETTINGS_LEN + REC_CHANNEL_LEN)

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

/**
 * Pack the settings record.
 *
 * @param s: settings.
 * @param vfo: VFO channel.
 * @param b: output, REC_BLOB_LEN bytes.
 */
void rec_packSettings(const struct settings *s, const channel_t *vfo,
                      uint8_t *b);

/**
 * Unpack the settings record. Fields the record lacks are left as they
 * are.
 *
 * @param b: record.
 * @param n: record length.
 * @param s: decoded settings.
 * @param vfo: decoded VFO channel.
 * @return false on another version or length.
 */
bool rec_unpackSettings(const uint8_t *b, size_t n, struct settings *s,
                        channel_t *vfo);

#ifdef __cplusplus
}
#endif

#endif /* RECORDS_ID5100_H */
