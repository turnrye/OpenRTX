/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/TalkerAlias.h"
#include <errno.h>
#include <string.h>

/*
 * The alias is one bit stream through the header and the blocks: the limits in
 * ETSI TS 102 361-2 clause 5.4.3 (page 54) are the whole code units that fit in
 * 49 header bits plus 56 bits per block. Each link control is stored in 56
 * bits, with the header's data right aligned, so stream bit n is bit n + 7 of
 * the stored data taken as one array.
 */
#define TA_HEADER_PAD_BITS 7
#define TA_STORED_BITS (DMR_TA_PDUS * DMR_TA_DATA_LENGTH * 8)
#define TA_STREAM_BITS (TA_STORED_BITS - TA_HEADER_PAD_BITS)
#define TA_PDU_BITS (DMR_TA_DATA_LENGTH * 8)

/* Replaces any character that is invalid or a control code. */
#define TA_REPLACEMENT '?'

/* Unicode limits, for UTF-8 and UTF-16 decoding. */
#define UNICODE_MAX 0x10FFFF
#define SURROGATE_HIGH 0xD800
#define SURROGATE_LOW 0xDC00
#define SURROGATE_END 0xDFFF
#define SURROGATE_BASE 0x10000
#define SURROGATE_BITS 10

/**
 * Size of a code unit in bits, for each format, ETSI TS 102 361-2 clause 3.1
 * and table 7.25 (page 84).
 */
static const uint8_t unitBits[] = {
    [DMR_TA_FORMAT_7BIT] = 7,
    [DMR_TA_FORMAT_ISO8] = 8,
    [DMR_TA_FORMAT_UTF8] = 8,
    [DMR_TA_FORMAT_UTF16] = 16,
};

/**
 * Bits skipped at the start of the stream, for each format: the 8-bit and
 * 16-bit formats leave the first header data bit reserved, ETSI TS 102 361-2
 * table 7.4 note (page 74).
 */
static const uint8_t skipBits[] = {
    [DMR_TA_FORMAT_7BIT] = 0,
    [DMR_TA_FORMAT_ISO8] = 1,
    [DMR_TA_FORMAT_UTF8] = 1,
    [DMR_TA_FORMAT_UTF16] = 1,
};

/**
 * A code unit decoded to a character.
 */
struct decoded {
    uint32_t codePoint; ///< Character, Unicode.
    size_t units;       ///< Code units used; 0 when more must arrive.
};

/**
 * Text being written out as UTF-8.
 */
struct textOut {
    char *text;  ///< Destination.
    size_t size; ///< Size of the destination.
    size_t used; ///< Bytes written, terminator excluded.
};

void dmrTalkerAlias_reset(struct dmrTalkerAlias *ta)
{
    memset(ta, 0, sizeof(*ta));
}

bool dmrTalkerAlias_add(struct dmrTalkerAlias *ta,
                        const struct dmrTalkerAliasLc *lc)
{
    const uint8_t bit = 1 << lc->block;
    const bool header = (lc->block == 0);
    const bool held = (ta->received & bit) != 0;
    const uint8_t *data = ta->data[lc->block];
    bool same = held && (memcmp(data, lc->data, DMR_TA_DATA_LENGTH) == 0);

    if (header)
        same = same && (ta->format == lc->format) && (ta->length == lc->length);

    if (same)
        return false;

    if (header) {
        // A different header: the blocks held belong to another alias
        if (held)
            ta->received = 0;

        ta->format = lc->format;
        ta->length = lc->length;
    }

    memcpy(ta->data[lc->block], lc->data, DMR_TA_DATA_LENGTH);
    ta->received |= bit;

    return true;
}

/**
 * Get the link control a bit of the alias stream arrives in.
 */
static uint8_t pduOf(const size_t bit)
{
    return (bit + TA_HEADER_PAD_BITS) / TA_PDU_BITS;
}

/**
 * Read bits from the alias stream, most significant first.
 */
static uint32_t readBits(const struct dmrTalkerAlias *ta, const size_t start,
                         const uint8_t count)
{
    const uint8_t *data = &ta->data[0][0];
    uint32_t value = 0;

    for (size_t bit = start; bit < start + count; bit++) {
        const size_t pos = bit + TA_HEADER_PAD_BITS;
        const uint8_t byte = data[pos / 8];

        value = (value << 1) | ((byte >> (7 - (pos % 8))) & 1);
    }

    return value;
}

/**
 * Number of code units in the alias: the length from the header, cut down to
 * what a header and three blocks can carry.
 */
static size_t unitCount(const struct dmrTalkerAlias *ta)
{
    const size_t fits = (TA_STREAM_BITS - skipBits[ta->format])
                      / unitBits[ta->format];

    return (ta->length < fits) ? ta->length : fits;
}

/**
 * Number of code units, from the start, whose link controls have all arrived.
 */
static size_t unitsReceived(const struct dmrTalkerAlias *ta, const size_t count)
{
    const uint8_t size = unitBits[ta->format];
    size_t unit;

    for (unit = 0; unit < count; unit++) {
        const size_t first = skipBits[ta->format] + (unit * size);
        const size_t last = first + size - 1;
        const uint8_t needed = (1 << pduOf(first)) | (1 << pduOf(last));

        if ((ta->received & needed) != needed)
            break;
    }

    return unit;
}

/**
 * Get a code unit of the alias.
 */
static uint32_t unitAt(const struct dmrTalkerAlias *ta, const size_t unit)
{
    const uint8_t size = unitBits[ta->format];

    return readBits(ta, skipBits[ta->format] + (unit * size), size);
}

/**
 * Decode the UTF-8 sequence starting at a code unit.
 *
 * @param ta: talker alias.
 * @param unit: first code unit of the sequence.
 * @param avail: code units available.
 * @param complete: whether the alias ends at the last available code unit,
 * rather than more being on the way.
 * @param out: the character decoded.
 */
static void decodeUtf8(const struct dmrTalkerAlias *ta, const size_t unit,
                       const size_t avail, const bool complete,
                       struct decoded *out)
{
    const uint32_t lead = unitAt(ta, unit);
    uint32_t codePoint;
    uint32_t min;
    size_t len;

    out->codePoint = TA_REPLACEMENT;
    out->units = 1;

    if (lead < 0x80) {
        out->codePoint = lead;
        return;
    } else if ((lead & 0xE0) == 0xC0) {
        codePoint = lead & 0x1F;
        min = 0x80;
        len = 2;
    } else if ((lead & 0xF0) == 0xE0) {
        codePoint = lead & 0x0F;
        min = 0x800;
        len = 3;
    } else if ((lead & 0xF8) == 0xF0) {
        codePoint = lead & 0x07;
        min = SURROGATE_BASE;
        len = 4;
    } else {
        return;
    }

    for (size_t i = 1; i < len; i++) {
        if ((unit + i) >= avail) {
            // Cut off: by the end of the alias, or by a missing block
            out->units = complete ? i : 0;
            return;
        }

        const uint32_t next = unitAt(ta, unit + i);
        if ((next & 0xC0) != 0x80) {
            out->units = i;
            return;
        }

        codePoint = (codePoint << 6) | (next & 0x3F);
    }

    out->units = len;
    if ((codePoint >= min) && (codePoint <= UNICODE_MAX)
        && ((codePoint < SURROGATE_HIGH) || (codePoint > SURROGATE_END)))
        out->codePoint = codePoint;
}

/**
 * Decode the UTF-16 character starting at a code unit. Parameters as for
 * decodeUtf8().
 */
static void decodeUtf16(const struct dmrTalkerAlias *ta, const size_t unit,
                        const size_t avail, const bool complete,
                        struct decoded *out)
{
    const uint32_t first = unitAt(ta, unit);

    out->codePoint = first;
    out->units = 1;

    if ((first < SURROGATE_HIGH) || (first > SURROGATE_END))
        return;

    out->codePoint = TA_REPLACEMENT;
    if (first >= SURROGATE_LOW)
        return;

    if ((unit + 1) >= avail) {
        out->units = complete ? 1 : 0;
        return;
    }

    const uint32_t second = unitAt(ta, unit + 1);
    if ((second < SURROGATE_LOW) || (second > SURROGATE_END))
        return;

    out->units = 2;
    out->codePoint = SURROGATE_BASE
                   + ((first - SURROGATE_HIGH) << SURROGATE_BITS)
                   + (second - SURROGATE_LOW);
}

/**
 * Decode the character starting at a code unit. Parameters as for
 * decodeUtf8().
 */
static void decode(const struct dmrTalkerAlias *ta, const size_t unit,
                   const size_t avail, const bool complete, struct decoded *out)
{
    switch (ta->format) {
        case DMR_TA_FORMAT_UTF8:
            decodeUtf8(ta, unit, avail, complete, out);
            break;

        case DMR_TA_FORMAT_UTF16:
            decodeUtf16(ta, unit, avail, complete, out);
            break;

        default:
            // 7-bit ASCII, and ISO 8-bit read as ISO/IEC 8859-1, whose
            // characters have the same numbers in Unicode
            out->codePoint = unitAt(ta, unit);
            out->units = 1;
            break;
    }
}

/**
 * Append a character to the text as UTF-8, if it fits whole.
 *
 * @return false if there is no room for it.
 */
static bool append(struct textOut *out, uint32_t codePoint)
{
    uint8_t bytes[4];
    size_t len;

    // C0 and C1 control codes, and delete
    if ((codePoint < 0x20) || ((codePoint >= 0x7F) && (codePoint < 0xA0)))
        codePoint = TA_REPLACEMENT;

    if (codePoint < 0x80) {
        bytes[0] = codePoint;
        len = 1;
    } else if (codePoint < 0x800) {
        bytes[0] = 0xC0 | (codePoint >> 6);
        bytes[1] = 0x80 | (codePoint & 0x3F);
        len = 2;
    } else if (codePoint < SURROGATE_BASE) {
        bytes[0] = 0xE0 | (codePoint >> 12);
        bytes[1] = 0x80 | ((codePoint >> 6) & 0x3F);
        bytes[2] = 0x80 | (codePoint & 0x3F);
        len = 3;
    } else {
        bytes[0] = 0xF0 | (codePoint >> 18);
        bytes[1] = 0x80 | ((codePoint >> 12) & 0x3F);
        bytes[2] = 0x80 | ((codePoint >> 6) & 0x3F);
        bytes[3] = 0x80 | (codePoint & 0x3F);
        len = 4;
    }

    if ((out->used + len) >= out->size)
        return false;

    memcpy(&out->text[out->used], bytes, len);
    out->used += len;

    return true;
}

int dmrTalkerAlias_getText(const struct dmrTalkerAlias *ta, char *text,
                           const size_t size)
{
    struct textOut out = { .text = text, .size = size, .used = 0 };
    int ret = -EAGAIN;

    if ((ta->received & 1) == 0) {
        text[0] = '\0';
        return -ENODATA;
    }

    const size_t count = unitCount(ta);
    const size_t avail = unitsReceived(ta, count);
    const bool complete = (avail == count);
    size_t unit = 0;

    while (unit < avail) {
        struct decoded dec;

        decode(ta, unit, avail, complete, &dec);
        if (dec.units == 0)
            break;

        // Padding after a short alias
        if (dec.codePoint == 0) {
            ret = 0;
            break;
        }

        if (!append(&out, dec.codePoint)) {
            ret = -ENOSPC;
            break;
        }

        unit += dec.units;
    }

    if ((unit == avail) && complete)
        ret = 0;

    text[out.used] = '\0';

    return ret;
}
