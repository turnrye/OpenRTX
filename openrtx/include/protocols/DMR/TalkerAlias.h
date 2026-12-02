/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_TALKERALIAS_H
#define DMR_TALKERALIAS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/DMR/LinkControl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Number of link controls a talker alias spans: the header and three blocks,
 * ETSI TS 102 361-2 clause 5.4.3 (page 54).
 */
#define DMR_TA_PDUS 4

/**
 * Size of a text buffer that holds any talker alias, terminator included. The
 * longest text is 27 ISO 8-bit characters, each two bytes once in UTF-8.
 */
#define DMR_TA_TEXT_SIZE 55

/**
 * A talker alias being collected from the embedded signalling of a voice call.
 *
 * The header and the blocks arrive one per superframe at best, in any order,
 * and may repeat. They belong to the station talking, so the alias must be
 * reset when a new call begins.
 */
struct dmrTalkerAlias {
    uint8_t data[DMR_TA_PDUS][DMR_TA_DATA_LENGTH]; ///< Data, header first.
    uint8_t received; ///< Bit n set once link control n has arrived.
    uint8_t format;   ///< From the header: an enum dmrTalkerAliasFormat.
    uint8_t length;   ///< From the header: length in code units.
};

/**
 * Forget any alias collected so far, ready for a new call. Also initializes a
 * new alias.
 *
 * @param ta: talker alias.
 */
void dmrTalkerAlias_reset(struct dmrTalkerAlias *ta);

/**
 * Add a received talker alias header or block.
 *
 * A header that differs from the one held announces a different alias: the
 * blocks collected so far are dropped.
 *
 * @param ta: talker alias.
 * @param lc: the header or block, from dmr_parseTalkerAliasLc().
 * @return true if the alias changed, false for a repeat of what is held.
 */
bool dmrTalkerAlias_add(struct dmrTalkerAlias *ta,
                        const struct dmrTalkerAliasLc *lc);

/**
 * Get the alias collected so far as UTF-8 text.
 *
 * The text runs from the start of the alias up to the first code unit not yet
 * received, so a partial alias gives its known beginning. A NUL code unit ends
 * the alias. Characters that are invalid or control codes become '?'. The text
 * is always terminated, and never ends partway through a character.
 *
 * @param ta: talker alias.
 * @param text: destination for the text.
 * @param size: size of the destination, at least 1; DMR_TA_TEXT_SIZE always
 * fits.
 * @return 0 when the text is the whole alias, -EAGAIN when parts of the alias
 * are still missing, -ENODATA when no header has arrived yet, so nothing can
 * be decoded, and -ENOSPC when the text was cut short to fit.
 */
int dmrTalkerAlias_getText(const struct dmrTalkerAlias *ta, char *text,
                           const size_t size);

/**
 * Set the alias a station sends from UTF-8 text, encoded in the given format.
 *
 * A character the format cannot carry becomes '?', as does a byte of the text
 * that is not valid UTF-8. The alias is cut short at the last character that
 * fits whole in a header and three blocks: 31 code units in 7-bit, 27 in the
 * 8-bit formats, 13 in UTF-16.
 *
 * @param ta: talker alias.
 * @param text: the alias, UTF-8, NUL terminated.
 * @param format: the encoding to send it in.
 * @return 0 on success, -ENOSPC when the text was cut short to fit.
 */
int dmrTalkerAlias_setText(struct dmrTalkerAlias *ta, const char *text,
                           const enum dmrTalkerAliasFormat format);

/**
 * Pick the format that carries a text in the fewest bits: 7-bit ASCII when
 * every character is ASCII, ISO 8-bit when every one is in ISO/IEC 8859-1,
 * else the shorter of UTF-8 and UTF-16.
 *
 * @param text: the alias, UTF-8, NUL terminated.
 * @return the format.
 */
enum dmrTalkerAliasFormat dmrTalkerAlias_formatFor(const char *text);

/**
 * Get the number of link controls an alias set with dmrTalkerAlias_setText()
 * spans: the header and the blocks its length needs, ETSI TS 102 361-2 clause
 * 5.4.3 (page 54).
 *
 * @param ta: talker alias.
 * @return 1 to DMR_TA_PDUS.
 */
uint8_t dmrTalkerAlias_lcCount(const struct dmrTalkerAlias *ta);

/**
 * Build one of the link controls an alias is sent in.
 *
 * @param ta: talker alias, set with dmrTalkerAlias_setText().
 * @param block: 0 for the header, 1 to 3 for the blocks.
 * @param lc: destination buffer, DMR_LC_LENGTH bytes long.
 */
void dmrTalkerAlias_buildLc(const struct dmrTalkerAlias *ta,
                            const uint8_t block, uint8_t *lc);

#ifdef __cplusplus
}
#endif

#endif /* DMR_TALKERALIAS_H */
