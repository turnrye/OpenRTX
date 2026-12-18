/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/TextMessage.h"
#include <errno.h>
#include <string.h>

/* Replaces any character that is invalid or a control code. */
#define REPLACEMENT '?'
#define LINE_FEED 0x0A
#define CARRIAGE_RETURN 0x0D
#define FIRST_PRINTABLE 0x20
#define DELETE 0x7F
#define LAST_C1 0x9F
#define ASCII_END 0x80

/* Unicode limits. */
#define UNICODE_MAX 0x10FFFF
#define SURROGATE_HIGH 0xD800
#define SURROGATE_LOW 0xDC00
#define SURROGATE_END 0xDFFF
#define SURROGATE_BASE 0x10000
#define SURROGATE_BITS 10
#define SURROGATE_MASK 0x3FF
#define BMP_END 0x10000
#define BYTE_ORDER_MARK 0xFEFF
#define SWAPPED_MARK 0xFFFE

/* UTF-8 lead and continuation bytes. */
#define UTF8_CONT 0x80
#define UTF8_CONT_MASK 0x3F
#define UTF8_CONT_BITS 6
#define UTF8_2 0xC0
#define UTF8_3 0xE0
#define UTF8_4 0xF0
#define UTF8_5 0xF8
#define UTF8_MAX_BYTES 4

#define BYTE_BITS 8
#define SEVEN_BITS 7
#define BCD_DIGITS 10

/*
 * Motorola TMS payload, from the KY4YI specification and DSD-FME: a 16-bit
 * length of what follows it, a header octet whose low nibble is nonzero for
 * an acknowledgement, an address length and address, then extension octets
 * chained by their top bit, the first being the sequence number. The KY4YI
 * layout puts a CR LF in UTF-16LE after the chain, and then the text.
 */
#define TMS_LENGTH_SIZE 2
#define TMS_HEADER_TEXT 0xA0
#define TMS_ACK_MASK 0x0F
#define TMS_HEADER 2
#define TMS_ADDRESS_LENGTH 3
#define TMS_EXTENSION 4
#define TMS_MORE 0x80
#define TMS_SEQUENCE_MASK 0x7F
#define TMS_LAST_EXTENSION 0x04

/*
 * TMS acknowledgements, as RadioFoundry recorded them from MOTOTRBO radios
 * and BrandMeister (docs/spec/dmr-data.md, 5.1): header bit 0x40 asks for
 * one; the acknowledgement has header 0xBF, no address, and the sequence
 * number of the message, its low 5 bits in one octet and, past 31, bits 5
 * and 6 in bits 5 and 6 of a second octet, the first then marked
 * TMS_MORE: 00 03 BF 00 0A for 10, 00 04 BF 00 9E 60 for 126. A text
 * message carries the sequence number the same way in its extension octets.
 */
#define TMS_ACK_REQUESTED 0x40
#define TMS_HEADER_ACK 0xBF
#define TMS_SEQ_LOW_MASK 0x1F
#define TMS_SEQ_HIGH_SHIFT 5
#define TMS_SEQ_HIGH_MASK 0x03

/**
 * Text being written out as UTF-8.
 */
struct textOut {
    char *text;     ///< Destination.
    size_t size;    ///< Size of the destination.
    size_t used;    ///< Bytes written, terminator excluded.
    bool truncated; ///< A character did not fit.
    bool ended;     ///< A NUL ended the text.
};

/**
 * Octets being written out, with a check of the room left.
 */
struct octetsOut {
    uint8_t *out; ///< Destination.
    size_t size;  ///< Size of the destination.
    size_t used;  ///< Octets written.
    bool full;    ///< Something did not fit.
};

static void textInit(struct textOut *t, char *text, const size_t size)
{
    t->text = text;
    t->size = size;
    t->used = 0;
    t->truncated = false;
    t->ended = false;
    text[0] = '\0';
}

static size_t utf8Encode(uint32_t cp, uint8_t *out)
{
    if (cp < ASCII_END) {
        out[0] = cp;
        return 1;
    }

    if (cp < 0x800) {
        out[0] = UTF8_2 | (cp >> UTF8_CONT_BITS);
        out[1] = UTF8_CONT | (cp & UTF8_CONT_MASK);
        return 2;
    }

    if (cp < BMP_END) {
        out[0] = UTF8_3 | (cp >> (2 * UTF8_CONT_BITS));
        out[1] = UTF8_CONT | ((cp >> UTF8_CONT_BITS) & UTF8_CONT_MASK);
        out[2] = UTF8_CONT | (cp & UTF8_CONT_MASK);
        return 3;
    }

    out[0] = UTF8_4 | (cp >> (3 * UTF8_CONT_BITS));
    out[1] = UTF8_CONT | ((cp >> (2 * UTF8_CONT_BITS)) & UTF8_CONT_MASK);
    out[2] = UTF8_CONT | ((cp >> UTF8_CONT_BITS) & UTF8_CONT_MASK);
    out[3] = UTF8_CONT | (cp & UTF8_CONT_MASK);
    return 4;
}

static bool validCodePoint(const uint32_t cp)
{
    return (cp <= UNICODE_MAX)
        && ((cp < SURROGATE_HIGH) || (cp > SURROGATE_END));
}

/* Add a character to the text; a NUL ends it. */
static void textPut(struct textOut *t, uint32_t cp)
{
    uint8_t bytes[UTF8_MAX_BYTES];
    size_t n;

    if (t->ended || t->truncated)
        return;

    if (cp == 0) {
        t->ended = true;
        return;
    }

    if (cp == CARRIAGE_RETURN)
        return;

    if (!validCodePoint(cp) || ((cp < FIRST_PRINTABLE) && (cp != LINE_FEED))
        || ((cp >= DELETE) && (cp <= LAST_C1)))
        cp = REPLACEMENT;

    n = utf8Encode(cp, bytes);
    if ((t->used + n + 1) > t->size) {
        t->truncated = true;
        return;
    }

    memcpy(&t->text[t->used], bytes, n);
    t->used += n;
    t->text[t->used] = '\0';
}

static int textResult(const struct textOut *t)
{
    return t->truncated ? -ENOSPC : 0;
}

/* Read one character of UTF-8; an invalid sequence gives REPLACEMENT. */
static uint32_t utf8Next(const uint8_t *s, const size_t length, size_t *pos)
{
    uint8_t lead = s[*pos];
    size_t extra;
    uint32_t cp;
    uint32_t min;

    (*pos)++;
    if (lead < ASCII_END)
        return lead;

    if ((lead & UTF8_3) == UTF8_2) {
        extra = 1;
        cp = lead & 0x1F;
        min = ASCII_END;
    } else if ((lead & UTF8_4) == UTF8_3) {
        extra = 2;
        cp = lead & 0x0F;
        min = 0x800;
    } else if ((lead & UTF8_5) == UTF8_4) {
        extra = 3;
        cp = lead & 0x07;
        min = BMP_END;
    } else {
        return REPLACEMENT;
    }

    for (size_t i = 0; i < extra; i++) {
        if ((*pos >= length) || ((s[*pos] & 0xC0) != UTF8_CONT))
            return REPLACEMENT;

        cp = (cp << UTF8_CONT_BITS) | (s[*pos] & UTF8_CONT_MASK);
        (*pos)++;
    }

    return ((cp < min) || !validCodePoint(cp)) ? REPLACEMENT : cp;
}

static uint16_t unit16(const uint8_t *data, const bool bigEndian)
{
    return bigEndian ? ((data[0] << BYTE_BITS) | data[1]) :
                       ((data[1] << BYTE_BITS) | data[0]);
}

static void decodeUtf16(struct textOut *t, const uint8_t *data,
                        const size_t length, bool bigEndian, bool bom)
{
    size_t pos = 0;

    if (bom && (length >= 2)) {
        uint16_t first = unit16(data, true);

        if ((first == BYTE_ORDER_MARK) || (first == SWAPPED_MARK)) {
            bigEndian = first == BYTE_ORDER_MARK;
            pos = 2;
        }
    }

    for (; (pos + 1) < length; pos += 2) {
        uint32_t cp = unit16(&data[pos], bigEndian);

        if ((cp >= SURROGATE_HIGH) && (cp < SURROGATE_LOW)
            && ((pos + 3) < length)) {
            uint16_t low = unit16(&data[pos + 2], bigEndian);

            if ((low >= SURROGATE_LOW) && (low <= SURROGATE_END)) {
                cp = SURROGATE_BASE
                   + (((cp & SURROGATE_MASK) << SURROGATE_BITS)
                      | (low & SURROGATE_MASK));
                pos += 2;
            }
        }

        textPut(t, cp);
    }
}

static uint32_t unit32(const uint8_t *data, const bool bigEndian)
{
    uint32_t value = 0;

    for (size_t i = 0; i < 4; i++) {
        size_t k = bigEndian ? i : 3 - i;
        value = (value << BYTE_BITS) | data[k];
    }

    return value;
}

static void decodeUtf32(struct textOut *t, const uint8_t *data,
                        const size_t length, bool bigEndian, bool bom)
{
    size_t pos = 0;

    if (bom && (length >= 4)) {
        uint32_t first = unit32(data, true);

        if ((first == BYTE_ORDER_MARK) || (first == 0xFFFE0000)) {
            bigEndian = first == BYTE_ORDER_MARK;
            pos = 4;
        }
    }

    for (; (pos + 3) < length; pos += 4)
        textPut(t, unit32(&data[pos], bigEndian));
}

static void decodeUtf8(struct textOut *t, const uint8_t *data,
                       const size_t length)
{
    size_t pos = 0;

    while (pos < length)
        textPut(t, utf8Next(data, length, &pos));
}

/* ISO 8859: the lower half is ASCII; only part 1 maps the upper half. */
static void decodeLatin(struct textOut *t, const uint8_t *data,
                        const size_t length, const bool latin1)
{
    for (size_t i = 0; i < length; i++) {
        uint8_t c = data[i];
        textPut(t, ((c < ASCII_END) || latin1) ? c : REPLACEMENT);
    }
}

static void decode7bit(struct textOut *t, const uint8_t *data,
                       const size_t bits)
{
    for (size_t start = 0; (start + SEVEN_BITS) <= bits; start += SEVEN_BITS) {
        uint8_t c = 0;

        for (size_t b = start; b < start + SEVEN_BITS; b++) {
            uint8_t bit = (data[b / BYTE_BITS] >> (7 - (b % BYTE_BITS))) & 1;
            c = (c << 1) | bit;
        }

        textPut(t, c);
    }
}

/* Two decimal digits per octet, high nibble first; others end the text. */
static void decodeBcd(struct textOut *t, const uint8_t *data,
                      const size_t length)
{
    for (size_t i = 0; i < (2 * length); i++) {
        uint8_t digit = (i % 2) ? (data[i / 2] & 0x0F) : (data[i / 2] >> 4);

        if (digit >= BCD_DIGITS)
            return;

        textPut(t, '0' + digit);
    }
}

/* Skip a leading CR LF, as the radios that send one put it, in 2 units. */
static size_t skipNewline(const uint8_t *data, const size_t length,
                          const bool bigEndian)
{
    if ((length >= 4) && (unit16(data, bigEndian) == CARRIAGE_RETURN)
        && (unit16(&data[2], bigEndian) == LINE_FEED))
        return 4;

    return 0;
}

static int parseEtsi(const uint8_t *data, const size_t length, char *text,
                     const size_t size)
{
    struct textOut t;
    size_t skip = skipNewline(data, length, true);

    textInit(&t, text, size);
    decodeUtf16(&t, &data[skip], length - skip, true, false);

    return textResult(&t);
}

static int parseTms(const uint8_t *data, const size_t length, char *text,
                    const size_t size)
{
    struct textOut t;
    size_t end;
    size_t pos;

    if (length < TMS_EXTENSION)
        return -EPROTO;

    end = TMS_LENGTH_SIZE + ((data[0] << BYTE_BITS) | data[1]);
    if (end > length)
        end = length;

    if ((data[TMS_HEADER] & TMS_ACK_MASK) != 0)
        return -ENOMSG;

    pos = TMS_EXTENSION + data[TMS_ADDRESS_LENGTH];
    if ((pos < end) && ((data[pos] & TMS_MORE) != 0)) {
        while ((pos < end) && ((data[pos] & TMS_MORE) != 0))
            pos++;

        pos++; // The last extension octet
    }

    if (pos > end)
        return -EPROTO;

    pos += skipNewline(&data[pos], end - pos, false);
    textInit(&t, text, size);
    decodeUtf16(&t, &data[pos], end - pos, false, false);

    return textResult(&t);
}

int dmrText_parseUdp(const struct dmrUdpDatagram *datagram, char *text,
                     const size_t size)
{
    switch (datagram->dstPort) {
        case DMR_PORT_TEXT:
            return parseEtsi(datagram->payload, datagram->length, text, size);

        case DMR_PORT_TMS:
            return parseTms(datagram->payload, datagram->length, text, size);

        default:
            return -EPROTO;
    }
}

int dmrText_tmsAckRequest(const struct dmrUdpDatagram *datagram,
                          uint8_t *sequence)
{
    const uint8_t *data = datagram->payload;
    size_t length = datagram->length;
    size_t pos;

    if ((datagram->dstPort != DMR_PORT_TMS) || (length < TMS_EXTENSION)
        || ((data[TMS_HEADER] & TMS_ACK_MASK) != 0))
        return -EPROTO;

    if ((data[TMS_HEADER] & TMS_ACK_REQUESTED) == 0)
        return -ENOMSG;

    *sequence = 0;
    pos = TMS_EXTENSION + data[TMS_ADDRESS_LENGTH];
    if ((pos >= length) || ((data[pos] & TMS_MORE) == 0))
        return 0;

    *sequence = data[pos] & TMS_SEQ_LOW_MASK;
    if ((pos + 1) < length) {
        uint8_t high = (data[pos + 1] >> TMS_SEQ_HIGH_SHIFT)
                     & TMS_SEQ_HIGH_MASK;
        *sequence |= high << TMS_SEQ_HIGH_SHIFT;
    }

    return 0;
}

int dmrText_parseDefined(const struct dmrDataHeader *header,
                         const uint8_t *data, const size_t length, char *text,
                         const size_t size)
{
    struct textOut t;
    uint8_t format = header->ddFormat;

    textInit(&t, text, size);

    switch (format) {
        case DMR_DD_BCD:
            decodeBcd(&t, data, length);
            break;

        case DMR_DD_7BIT:
            decode7bit(&t, data,
                       (length * BYTE_BITS) - (header->bitPadding % BYTE_BITS));
            break;

        case DMR_DD_UTF8:
            decodeUtf8(&t, data, length);
            break;

        case DMR_DD_UTF16:
        case DMR_DD_UTF16BE:
        case DMR_DD_UTF16LE:
            decodeUtf16(&t, data, length, format != DMR_DD_UTF16LE,
                        format == DMR_DD_UTF16);
            break;

        case DMR_DD_UTF32:
        case DMR_DD_UTF32BE:
        case DMR_DD_UTF32LE:
            decodeUtf32(&t, data, length, format != DMR_DD_UTF32LE,
                        format == DMR_DD_UTF32);
            break;

        default:
            if ((format < DMR_DD_ISO8859_1) || (format > DMR_DD_ISO8859_16))
                return -ENOTSUP;

            decodeLatin(&t, data, length, format == DMR_DD_ISO8859_1);
            break;
    }

    return textResult(&t);
}

static void octetsInit(struct octetsOut *o, uint8_t *out, const size_t size)
{
    o->out = out;
    o->size = size;
    o->used = 0;
    o->full = false;
}

static void octetsPut(struct octetsOut *o, const uint8_t octet)
{
    if (o->used >= o->size) {
        o->full = true;
        return;
    }

    o->out[o->used++] = octet;
}

static void put16(struct octetsOut *o, const uint16_t unit,
                  const bool bigEndian)
{
    octetsPut(o, bigEndian ? (unit >> BYTE_BITS) : (unit & 0xFF));
    octetsPut(o, bigEndian ? (unit & 0xFF) : (unit >> BYTE_BITS));
}

/* Write a character as UTF-16; return the code units it took. */
static size_t putUtf16(struct octetsOut *o, const uint32_t cp,
                       const bool bigEndian)
{
    uint32_t v;

    if (cp < BMP_END) {
        put16(o, cp, bigEndian);
        return 1;
    }

    v = cp - SURROGATE_BASE;
    put16(o, SURROGATE_HIGH | (v >> SURROGATE_BITS), bigEndian);
    put16(o, SURROGATE_LOW | (v & SURROGATE_MASK), bigEndian);

    return 2;
}

static void putUtf32(struct octetsOut *o, const uint32_t cp,
                     const bool bigEndian)
{
    for (size_t i = 0; i < 4; i++) {
        size_t k = bigEndian ? 3 - i : i;
        octetsPut(o, (cp >> (k * BYTE_BITS)) & 0xFF);
    }
}

/* Write text as UTF-16; return the code units, or -EMSGSIZE. */
static int encodeUtf16(struct octetsOut *o, const char *text,
                       const bool bigEndian)
{
    const uint8_t *s = (const uint8_t *)text;
    size_t length = strlen(text);
    size_t units = 0;
    size_t pos = 0;

    while (pos < length)
        units += putUtf16(o, utf8Next(s, length, &pos), bigEndian);

    if (o->full || (units > DMR_TEXT_MAX_UNITS))
        return -EMSGSIZE;

    return units;
}

int dmrText_buildEtsi(const char *text, uint8_t *out, const size_t size)
{
    struct octetsOut o;
    int ret;

    octetsInit(&o, out, size);
    put16(&o, CARRIAGE_RETURN, true);
    put16(&o, LINE_FEED, true);

    ret = encodeUtf16(&o, text, true);
    if (ret < 0)
        return ret;

    return o.used;
}

int dmrText_buildTms(const char *text, const uint8_t sequence, uint8_t *out,
                     const size_t size)
{
    struct octetsOut o;
    uint16_t length;
    int ret;

    octetsInit(&o, out, size);
    put16(&o, 0, true); // Length, filled in below
    octetsPut(&o, TMS_HEADER_TEXT);
    octetsPut(&o, 0);   // No address
    octetsPut(&o, TMS_MORE | (sequence & TMS_SEQUENCE_MASK));
    octetsPut(&o, TMS_LAST_EXTENSION);
    put16(&o, CARRIAGE_RETURN, false);
    put16(&o, LINE_FEED, false);

    ret = encodeUtf16(&o, text, false);
    if (ret < 0)
        return ret;

    length = o.used - TMS_LENGTH_SIZE;
    out[0] = length >> BYTE_BITS;
    out[1] = length & 0xFF;

    return o.used;
}

int dmrText_buildTmsAck(const uint8_t sequence, uint8_t *out, const size_t size)
{
    struct octetsOut o;
    bool high = sequence > TMS_SEQ_LOW_MASK;
    uint8_t low = sequence & TMS_SEQ_LOW_MASK;

    octetsInit(&o, out, size);
    put16(&o, high ? 4 : 3, true);
    octetsPut(&o, TMS_HEADER_ACK);
    octetsPut(&o, 0); // No address
    octetsPut(&o, high ? (low | TMS_MORE) : low);
    if (high) {
        uint8_t bits = (sequence >> TMS_SEQ_HIGH_SHIFT) & TMS_SEQ_HIGH_MASK;
        octetsPut(&o, bits << TMS_SEQ_HIGH_SHIFT);
    }

    return o.full ? -EMSGSIZE : (int)o.used;
}

/* Pack 7-bit codes most significant bit first; non-ASCII becomes '?'. */
static void encode7bit(struct octetsOut *o, const char *text)
{
    const uint8_t *s = (const uint8_t *)text;
    size_t length = strlen(text);
    size_t pos = 0;
    uint32_t acc = 0;
    size_t bits = 0;

    while (pos < length) {
        uint32_t cp = utf8Next(s, length, &pos);

        acc = (acc << SEVEN_BITS) | ((cp < ASCII_END) ? cp : REPLACEMENT);
        bits += SEVEN_BITS;
        while (bits >= BYTE_BITS) {
            bits -= BYTE_BITS;
            octetsPut(o, (acc >> bits) & 0xFF);
        }
    }

    if (bits > 0)
        octetsPut(o, (acc << (BYTE_BITS - bits)) & 0xFF);
}

static void encodeOther(struct octetsOut *o, const uint8_t format,
                        const char *text)
{
    const uint8_t *s = (const uint8_t *)text;
    size_t length = strlen(text);
    size_t pos = 0;

    while (pos < length) {
        uint32_t cp = utf8Next(s, length, &pos);
        uint8_t bytes[UTF8_MAX_BYTES];
        size_t n;

        switch (format) {
            case DMR_DD_ISO8859_1:
                octetsPut(o, (cp <= 0xFF) ? cp : REPLACEMENT);
                break;

            case DMR_DD_UTF8:
                n = utf8Encode(cp, bytes);
                for (size_t i = 0; i < n; i++)
                    octetsPut(o, bytes[i]);
                break;

            case DMR_DD_UTF16:
            case DMR_DD_UTF16BE:
            case DMR_DD_UTF16LE:
                putUtf16(o, cp, format != DMR_DD_UTF16LE);
                break;

            default:
                putUtf32(o, cp, format != DMR_DD_UTF32LE);
                break;
        }
    }
}

int dmrText_buildDefined(const uint8_t format, const char *text, uint8_t *out,
                         const size_t size)
{
    struct octetsOut o;

    octetsInit(&o, out, size);

    switch (format) {
        case DMR_DD_7BIT:
            encode7bit(&o, text);
            break;

        case DMR_DD_ISO8859_1:
        case DMR_DD_UTF8:
        case DMR_DD_UTF16:
        case DMR_DD_UTF16BE:
        case DMR_DD_UTF16LE:
        case DMR_DD_UTF32:
        case DMR_DD_UTF32BE:
        case DMR_DD_UTF32LE:
            encodeOther(&o, format, text);
            break;

        default:
            return -ENOTSUP;
    }

    return o.full ? -EMSGSIZE : (int)o.used;
}
