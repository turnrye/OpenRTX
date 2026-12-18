/*
*   Copyright (C) 2016 by Jonathan Naylor G4KLX
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
*
*   This program is free software; you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation; either version 2 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program; if not, write to the Free Software
*   Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

#if !defined(P25Data_H)
#define P25Data_H

#include "RS241213.h"

#include <stddef.h>
#include <stdint.h>

class CP25Data
{
public:
    CP25Data();
    ~CP25Data();

    /**
     * Build the header word of an HDU from the call: MI, MFID, ALGID, KID and,
     * for a group call, the destination as the TGID; a unit-to-unit call
     * sends the null TGID.
     *
     * @param data: the HDU unit bits, the header word is written in place.
     */
    void encodeHeader(unsigned char *data);

    /**
     * Decode and correct the header word of an HDU: MI, MFID, ALGID and KID,
     * and the TGID as the destination, a group call for any TGID other than
     * the null one.
     *
     * @param data: the HDU unit bits.
     * @return true if the header word is valid or has been corrected.
     */
    bool decodeHeader(const unsigned char *data);

    /**
     * Extract and validate the link control from an LDU1.
     *
     * @param data: the LDU1 unit bits.
     * @param soft: optional per-bit reliabilities (one byte per bit,
     *              demodulator order) forwarded to the embed Hamming
     *              decoders. NULL keeps the historical behaviour.
     */
    bool decodeLDU1(const unsigned char *data, const uint8_t *soft = NULL);
    void encodeLDU1(unsigned char *data);

    /**
     * Extract and validate the encryption sync (MI, ALGID and KID) from an
     * LDU2.
     *
     * @param data: the LDU2 unit bits.
     * @param soft: optional per-bit reliabilities, as for decodeLDU1().
     * @return true if the encryption sync is valid or has been corrected.
     */
    bool decodeLDU2(const unsigned char *data, const uint8_t *soft = NULL);

    /**
     * Write the encryption sync (MI, ALGID and KID) into an LDU2.
     *
     * @param data: the LDU2 unit bits.
     */
    void encodeLDU2(unsigned char *data);

    /**
     * @return true if the encryption sync has been decoded, from an HDU or
     * an LDU2, and its ALGID is another than the one of clear voice.
     */
    bool isEncrypted() const;

    /**
     * Tell whether the voice of the call can be played: the encryption sync
     * has been decoded, from an HDU or an LDU2, and it is the one of clear
     * voice.
     *
     * @return true if the voice is known to be clear.
     */
    bool isClear() const;

    void setMI(const unsigned char *mi);
    void getMI(unsigned char *mi) const;

    void setMFId(unsigned char id);
    unsigned char getMFId() const;

    void setAlgId(unsigned char id);
    unsigned char getAlgId() const;

    void setKId(unsigned int id);
    unsigned int getKId() const;

    void setEmergency(bool on);
    bool getEmergency() const;

    void setSrcId(unsigned int Id);
    unsigned int getSrcId() const;

    void setLCF(unsigned char lcf);
    unsigned char getLCF() const;

    void setDstId(unsigned int id);
    unsigned int getDstId() const;

    /**
     * Copy the link control word of the last LDU1 whose Reed-Solomon code
     * decoded, whatever its LCF and MFID: a trunked voice channel carries
     * more than the call in it.
     *
     * @param lc: the word, LC_BYTES octets.
     * @return true if an LDU1 gave a word since the last reset.
     */
    bool getLinkControl(unsigned char *lc) const;

    /// Octets of a link control word.
    static constexpr size_t LC_BYTES = 9;

    /**
     * Start the link control of a clear voice call from scratch: a group
     * call (LCF $00) to a talkgroup, or a unit-to-unit call (LCF $03) to a
     * unit ID, whose header then carries the null TGID (TIA-102.BAAD-B
     * 6.1.1.1 and 6.4.1.1).
     *
     * @param srcId: our unit ID.
     * @param dstId: the talkgroup, or the unit ID called.
     * @param unitToUnit: make a unit-to-unit call, else a group call.
     */
    void setVoiceCall(unsigned int srcId, unsigned int dstId, bool unitToUnit);

    void reset();

private:
    unsigned char *m_mi;
    unsigned char m_mfId;
    unsigned char m_algId;
    unsigned int m_kId;
    unsigned char m_lcf;
    bool m_emergency;
    bool m_essValid;              ///< The MI, ALGID and KID were received
    bool m_lcValid;               ///< m_lc holds a word
    unsigned char m_lc[LC_BYTES]; ///< Last link control word of an LDU1
    unsigned int m_srcId;
    unsigned int m_dstId;
    CRS241213 m_rs241213;

    /**
     * Read the six groups of Hamming words that carry the link control or
     * the encryption sync of an LDU.
     *
     * @param data: the LDU unit bits.
     * @param soft: optional per-bit reliabilities.
     * @param rs: the 24 hex bits of the Reed-Solomon codeword, 18 bytes.
     */
    void decodeLDUWords(const unsigned char *data, const uint8_t *soft,
                        unsigned char *rs);

    /**
     * Write the six groups of Hamming words that carry the link control or
     * the encryption sync of an LDU.
     *
     * @param rs: the 24 hex bits of the Reed-Solomon codeword, 18 bytes.
     * @param data: the LDU unit bits.
     */
    void encodeLDUWords(const unsigned char *rs, unsigned char *data);

    void decodeLDUHamming(const unsigned char *raw, unsigned char *data,
                          const uint8_t *soft = NULL);
    void encodeLDUHamming(unsigned char *data, const unsigned char *raw);
};

#endif
