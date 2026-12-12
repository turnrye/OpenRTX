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
 * so a channel_t or contact_t round-trips byte for byte; LINK_PROTOCOL.md
 * lists the offsets.
 *
 * The settings record is `version u8 (REC_SETTINGS_VERSION), settings_t
 * fields (REC_SETTINGS_LEN), VFO channel (LINK_CPS_CHANNEL_LEN)`. The M17
 * reflector fields of settings_t are not part of it.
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
void rec_packSettings(const settings_t *s, const channel_t *vfo, uint8_t *b);

/**
 * Unpack the settings record. Fields settings_t has but the record lacks
 * are left as they are.
 *
 * @param b: record.
 * @param n: record length.
 * @param s: decoded settings.
 * @param vfo: decoded VFO channel.
 * @return false on another version or length.
 */
bool rec_unpackSettings(const uint8_t *b, size_t n, settings_t *s,
                        channel_t *vfo);

#ifdef __cplusplus
}
#endif

#endif /* RECORDS_ID5100_H */
