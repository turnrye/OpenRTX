/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_TEXTMESSAGE_H
#define DMR_TEXTMESSAGE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/DMR/DataHeader.h"
#include "protocols/DMR/IpDatagram.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR text messages come in three forms:
 *
 * - ETSI text over UDP port 5016: UTF-16BE, ETSI TS 102 361-3 clause 5.7.1
 *   (page 35). The standard defines only the encoding and the port. Radios
 *   that call this format "DMR standard", AnyTone ones among them, start the
 *   text with a CR LF; that comes from the KY4YI "Specification for DMR
 *   SMS/Text Messages" rev 1.0, not from ETSI.
 * - Motorola TMS over UDP port 4007: a proprietary header, then UTF-16LE
 *   text. Nothing public from Motorola documents it; the layout here comes
 *   from the KY4YI specification and the DSD-FME decoder, so it rests on
 *   open-source behaviour.
 * - Defined short data: text in the character set the header's DD format
 *   names, ETSI TS 102 361-1 clause 9.3.38 (page 108) and TS 102 361-3
 *   clause 6.1 (page 35).
 *
 * Text comes out and goes in as UTF-8, always terminated. Characters that are
 * invalid or control codes other than a line feed become '?', and a carriage
 * return is dropped.
 */

/**
 * The forms of a text message, as a text is sent and as one was received.
 */
enum dmrTextFormat {
    DMR_TEXT_ETSI = 0,    ///< ETSI text over UDP port 5016.
    DMR_TEXT_TMS = 1,     ///< Motorola TMS over UDP port 4007.
    DMR_TEXT_DEFINED = 2, ///< Defined short data.
};

/** UTF-16 code units a TMS or ETSI text may hold here, 255 octets of text. */
#define DMR_TEXT_MAX_UNITS 127

/**
 * Read the text of a UDP datagram: an ETSI text message on port 5016, or a
 * Motorola TMS message on port 4007, whichever port the datagram is sent to.
 *
 * @param datagram: the datagram.
 * @param text: destination for the text, UTF-8.
 * @param size: size of the destination, at least 1.
 * @return 0 on success, -ENOMSG for a TMS acknowledgement, which carries no
 * text, -EPROTO for another port or a malformed TMS header, -ENOSPC when the
 * text was cut short to fit.
 */
int dmrText_parseUdp(const struct dmrUdpDatagram *datagram, char *text,
                     const size_t size);

/**
 * Build the UDP payload of an ETSI text message, port 5016: a CR LF, then the
 * text as UTF-16BE.
 *
 * @param text: the text, UTF-8, terminated.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if the text does not fit or
 * is longer than DMR_TEXT_MAX_UNITS.
 */
int dmrText_buildEtsi(const char *text, uint8_t *out, const size_t size);

/**
 * Build the UDP payload of a Motorola TMS text message, port 4007, as the
 * KY4YI specification lays it out.
 *
 * @param text: the text, UTF-8, terminated.
 * @param sequence: message sequence number, 7 bits.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if the text does not fit or
 * is longer than DMR_TEXT_MAX_UNITS.
 */
int dmrText_buildTms(const char *text, const uint8_t sequence, uint8_t *out,
                     const size_t size);

/**
 * Tell whether a Motorola TMS text message asks for a TMS acknowledgement,
 * and with which sequence number. The layout comes from RadioFoundry's
 * captures of MOTOTRBO radios and BrandMeister, open-source behaviour.
 * @param datagram: the datagram, sent to port 4007.
 * @param sequence: set to the message's sequence number, 7 bits, 0 if it
 * carries none.
 * @return 0 if it asks for one, -ENOMSG if it does not, -EPROTO for another
 * port, a TMS acknowledgement or a malformed message.
 */
int dmrText_tmsAckRequest(const struct dmrUdpDatagram *datagram,
                          uint8_t *sequence);

/**
 * Build the UDP payload of a TMS acknowledgement, port 4007, as MOTOTRBO
 * radios and BrandMeister send it.
 * @param sequence: sequence number of the message acknowledged, 7 bits.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if they do not fit.
 */
int dmrText_buildTmsAck(const uint8_t sequence, uint8_t *out,
                        const size_t size);

/**
 * Read the text of defined short data in the character set its header gives.
 * ISO 8859 parts 2 to 16 are decoded in their ASCII half only; their upper
 * halves become '?'. 7-bit text is read as 7-bit codes packed most
 * significant bit first.
 *
 * @param header: the DD_HEAD of the packet.
 * @param data: the user data, as dmrDataPacket_finish() gives it.
 * @param length: octets of user data.
 * @param text: destination for the text, UTF-8.
 * @param size: size of the destination, at least 1.
 * @return 0 on success, -ENOTSUP for binary data or a reserved format,
 * -ENOSPC when the text was cut short to fit.
 */
int dmrText_parseDefined(const struct dmrDataHeader *header,
                         const uint8_t *data, const size_t length, char *text,
                         const size_t size);

/**
 * Encode text as defined short data in a character set. Characters the set
 * cannot hold become '?'.
 * 7-bit text leaves up to 7 bits unused in its last octet; they are zero,
 * so a reader that takes them as one more code stops there as at a NUL.
 *
 * @param format: an enum dmrDefinedFormat: 7-bit, ISO 8859-1, UTF-8, or one
 * of the UTF-16 or UTF-32 forms; the plain UTF-16 and UTF-32 forms are
 * written big endian with no byte order mark.
 * @param text: the text, UTF-8, terminated.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -ENOTSUP for another format,
 * -EMSGSIZE if the text does not fit.
 */
int dmrText_buildDefined(const uint8_t format, const char *text, uint8_t *out,
                         const size_t size);

#ifdef __cplusplus
}
#endif

#endif /* DMR_TEXTMESSAGE_H */
