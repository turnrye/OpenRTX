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

#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Defines.h"
#include "protocols/P25/P25Utils.h"
#include "protocols/P25/Hamming.h"
#include "protocols/P25/Golay24128.h"
#include "protocols/P25/ReedSolomon.hpp"

#include <cstdio>
#include <cstring>

using namespace P25;

// Header word, TIA-102.BAAA-B 4.2 (page 12): MI, MFID, ALGID, KID and TGID,
// 120 bits in 20 hex bits, a (36,20,17) Reed-Solomon codeword whose 36 hex
// bits are each a shortened (18,6,8) Golay codeword: 648 bits in all, between
// the NID and the trailing nulls of the HDU.
static constexpr size_t HDR_DATA_HEX = 20;
static constexpr size_t HDR_CODE_HEX = 36;
static constexpr size_t HDR_GOLAY_BITS = 18;
static constexpr size_t HDR_BYTES = (HDR_CODE_HEX * HDR_GOLAY_BITS) / 8;
static constexpr unsigned int HDR_START = 114U;
static constexpr unsigned int HDR_STOP = 780U;

// Encryption sync word, TIA-102.BAAA-B 4.4 (page 16): MI, ALGID and KID, 96
// bits in 16 hex bits, a (24,16,9) Reed-Solomon codeword.
static constexpr size_t ESS_DATA_HEX = 16;
static constexpr size_t ESS_CODE_HEX = 24;

// Link control word, TIA-102.BAAA-B 4.5 (page 16): 72 bits in 12 hex bits, a
// (24,12,13) Reed-Solomon codeword.
static constexpr size_t LC_CODE_BYTES = 18;

// Placement of the six groups of four (10,6,3) Hamming words that carry the
// link control in an LDU1 and the encryption sync in an LDU2: first and last
// bit of each group in the unit, status symbols included, and the offset of
// its 24 bits in the Reed-Solomon codeword.
static const struct {
    unsigned int start;
    unsigned int stop;
    unsigned int rsOff;
} LDU_FIELDS[] = {
    { 410U, 452U, 0U },  { 600U, 640U, 3U },    { 788U, 830U, 6U },
    { 978U, 1020U, 9U }, { 1168U, 1208U, 12U }, { 1356U, 1398U, 15U },
};

const unsigned char BIT_MASK_TABLE[] = { 0x80U, 0x40U, 0x20U, 0x10U,
                                         0x08U, 0x04U, 0x02U, 0x01U };

#define WRITE_BIT(p, i, b)                                        \
    p[(i) >> 3] = (b) ? (p[(i) >> 3] | BIT_MASK_TABLE[(i) & 7]) : \
                        (p[(i) >> 3] & ~BIT_MASK_TABLE[(i) & 7])
#define READ_BIT(p, i) (p[(i) >> 3] & BIT_MASK_TABLE[(i) & 7])

CP25Data::CP25Data() :
    m_mi(NULL), m_mfId(0U), m_algId(P25_ALGO_UNENCRYPT), m_kId(0U),
    m_lcf(0x00U), m_emergency(false), m_essValid(false), m_lcValid(false),
    m_srcId(0U), m_dstId(0U), m_rs241213()
{
    m_mi = new unsigned char[P25_MI_LENGTH_BYTES];
}

CP25Data::~CP25Data()
{
    delete[] m_mi;
}

void CP25Data::encodeHeader(unsigned char *data)
{
    // A unit-to-unit call has no talkgroup: its header carries the null
    // TGID (TIA-102.BAAD-B 6.4.1.1, page 30).
    const unsigned int tgId = (m_lcf == P25_LCF_GROUP) ? m_dstId : 0U;

    uint8_t word[(HDR_DATA_HEX * 6) / 8];
    ::memcpy(word, m_mi, P25_MI_LENGTH_BYTES);
    word[9U] = m_mfId;
    word[10U] = m_algId;
    word[11U] = (m_kId >> 8) & 0xFFU;
    word[12U] = (m_kId >> 0) & 0xFFU;
    word[13U] = (tgId >> 8) & 0xFFU;
    word[14U] = (tgId >> 0) & 0xFFU;

    uint8_t hex[HDR_CODE_HEX];
    ReedSolomon::toHexBits(word, hex, HDR_DATA_HEX);
    ReedSolomon::encode(hex, HDR_CODE_HEX, HDR_DATA_HEX);

    uint8_t raw[HDR_BYTES];
    unsigned int n = 0U;
    for (size_t i = 0; i < HDR_CODE_HEX; i++) {
        // Golay(18,6,8): the (24,12,8) code with six leading zeros
        const unsigned int code = CGolay24128::encode24128(hex[i]);
        for (int b = HDR_GOLAY_BITS - 1; b >= 0; b--) {
            WRITE_BIT(raw, n, (code >> b) & 1U);
            n++;
        }
    }

    CP25Utils::encode(raw, data, HDR_START, HDR_STOP);
}

bool CP25Data::decodeHeader(const unsigned char *data)
{
    uint8_t raw[HDR_BYTES];
    CP25Utils::decode(data, raw, HDR_START, HDR_STOP);

    uint8_t hex[HDR_CODE_HEX];
    unsigned int n = 0U;
    for (size_t i = 0; i < HDR_CODE_HEX; i++) {
        unsigned int code = 0U;
        for (size_t b = 0; b < HDR_GOLAY_BITS; b++) {
            code = (code << 1) | (READ_BIT(raw, n) ? 1U : 0U);
            n++;
        }
        hex[i] = CGolay24128::decode24128(code) & 0x3FU;
    }

    if (ReedSolomon::decode(hex, HDR_CODE_HEX, HDR_DATA_HEX) == false)
        return false;

    uint8_t word[(HDR_DATA_HEX * 6) / 8];
    ReedSolomon::fromHexBits(hex, word, HDR_DATA_HEX);

    ::memcpy(m_mi, word, P25_MI_LENGTH_BYTES);
    m_mfId = word[9U];
    m_algId = word[10U];
    m_kId = (word[11U] << 8) | word[12U];
    m_essValid = true;

    // The talkgroup of a group call; the null TGID marks a unit-to-unit
    // call, whose destination only the link control tells.
    const unsigned int tgId = (word[13U] << 8) | word[14U];
    m_lcf = (tgId != 0U) ? P25_LCF_GROUP : P25_LCF_PRIVATE;
    m_dstId = tgId;

    return true;
}

void CP25Data::decodeLDUWords(const unsigned char *data, const uint8_t *soft,
                              unsigned char *rs)
{
    unsigned char raw[5U];
    uint8_t rawSoft[40U];

    for (const auto &f : LDU_FIELDS) {
        CP25Utils::decode(data, raw, f.start, f.stop);
        if (soft != NULL) {
            CP25Utils::softSlice(soft, rawSoft, f.start, f.stop);
            decodeLDUHamming(raw, rs + f.rsOff, rawSoft);
        } else {
            decodeLDUHamming(raw, rs + f.rsOff, NULL);
        }
    }
}

void CP25Data::encodeLDUWords(const unsigned char *rs, unsigned char *data)
{
    unsigned char raw[5U];

    for (const auto &f : LDU_FIELDS) {
        encodeLDUHamming(raw, rs + f.rsOff);
        CP25Utils::encode(raw, data, f.start, f.stop);
    }
}

bool CP25Data::decodeLDU1(const unsigned char *data, const uint8_t *soft)
{
    unsigned char rs[LC_CODE_BYTES];
    decodeLDUWords(data, soft, rs);

    bool ret = m_rs241213.decode(rs);
    if (!ret)
        return false;

    ::memcpy(m_lc, rs, LC_BYTES);
    m_lcValid = true;

    // Any 24-bit unit ID is valid: hotspots and reflectors use short ones
    // such as 9998, and the RS code above already rejects a damaged LC.
    unsigned int srcId = (rs[6U] << 16) + (rs[7U] << 8) + rs[8U];

    // Under another MFID the octets after it are the manufacturer's
    if ((rs[1U] != P25_MFID_STANDARD) && (rs[1U] != P25_MFID_STANDARD_ALT))
        return false;

    switch (rs[0U]) {
        case P25_LCF_GROUP:
            m_emergency = (rs[2U] & 0x80U) == 0x80U;
            m_dstId = (rs[4U] << 8) + rs[5U];
            m_srcId = srcId;
            break;
        case P25_LCF_PRIVATE:
            m_emergency = false;
            m_dstId = (rs[3U] << 16) + (rs[4U] << 8) + rs[5U];
            m_srcId = srcId;
            break;
        default:
            return false;
    }

    m_lcf = rs[0U];
    m_mfId = rs[1U];

    return true;
}

bool CP25Data::decodeLDU2(const unsigned char *data, const uint8_t *soft)
{
    unsigned char rs[(ESS_CODE_HEX * 6) / 8];
    decodeLDUWords(data, soft, rs);

    uint8_t hex[ESS_CODE_HEX];
    ReedSolomon::toHexBits(rs, hex, ESS_CODE_HEX);
    if (ReedSolomon::decode(hex, ESS_CODE_HEX, ESS_DATA_HEX) == false)
        return false;

    ReedSolomon::fromHexBits(hex, rs, ESS_DATA_HEX);
    ::memcpy(m_mi, rs, P25_MI_LENGTH_BYTES);
    m_algId = rs[9U];
    m_kId = (rs[10U] << 8) | rs[11U];
    m_essValid = true;

    return true;
}

void CP25Data::encodeLDU1(unsigned char *data)
{
    unsigned char rs[LC_CODE_BYTES];
    ::memset(rs, 0x00U, LC_CODE_BYTES);

    rs[0U] = m_lcf;
    rs[1U] = m_mfId;

    switch (m_lcf) {
        case P25_LCF_GROUP:
            rs[2U] = m_emergency ? 0x80U : 0x00U;
            rs[4U] = (m_dstId >> 8) & 0xFFU;
            rs[5U] = (m_dstId >> 0) & 0xFFU;
            rs[6U] = (m_srcId >> 16) & 0xFFU;
            rs[7U] = (m_srcId >> 8) & 0xFFU;
            rs[8U] = (m_srcId >> 0) & 0xFFU;
            break;
        case P25_LCF_PRIVATE:
            rs[3U] = (m_dstId >> 16) & 0xFFU;
            rs[4U] = (m_dstId >> 8) & 0xFFU;
            rs[5U] = (m_dstId >> 0) & 0xFFU;
            rs[6U] = (m_srcId >> 16) & 0xFFU;
            rs[7U] = (m_srcId >> 8) & 0xFFU;
            rs[8U] = (m_srcId >> 0) & 0xFFU;
            break;
        default:
            //	LogMessage("P25, unknown LCF value in LDU1 - $%02X", m_lcf);
            break;
    }

    m_rs241213.encode(rs);
    encodeLDUWords(rs, data);
}

void CP25Data::encodeLDU2(unsigned char *data)
{
    unsigned char rs[(ESS_CODE_HEX * 6) / 8];
    ::memcpy(rs, m_mi, P25_MI_LENGTH_BYTES);
    rs[9U] = m_algId;
    rs[10U] = (m_kId >> 8) & 0xFFU;
    rs[11U] = (m_kId >> 0) & 0xFFU;

    uint8_t hex[ESS_CODE_HEX];
    ReedSolomon::toHexBits(rs, hex, ESS_DATA_HEX);
    ReedSolomon::encode(hex, ESS_CODE_HEX, ESS_DATA_HEX);
    ReedSolomon::fromHexBits(hex, rs, ESS_CODE_HEX);

    encodeLDUWords(rs, data);
}

void CP25Data::setMI(const unsigned char *mi)
{
    ::memcpy(m_mi, mi, P25_MI_LENGTH_BYTES);
}

void CP25Data::getMI(unsigned char *mi) const
{
    ::memcpy(mi, m_mi, P25_MI_LENGTH_BYTES);
}

void CP25Data::setMFId(unsigned char id)
{
    m_mfId = id;
}

unsigned char CP25Data::getMFId() const
{
    return m_mfId;
}

void CP25Data::setAlgId(unsigned char id)
{
    m_algId = id;
}

unsigned char CP25Data::getAlgId() const
{
    return m_algId;
}

void CP25Data::setKId(unsigned int id)
{
    m_kId = id;
}

unsigned int CP25Data::getKId() const
{
    return m_kId;
}

bool CP25Data::isEncrypted() const
{
    return m_essValid && (m_algId != P25_ALGO_UNENCRYPT);
}

bool CP25Data::isClear() const
{
    return m_essValid && (m_algId == P25_ALGO_UNENCRYPT);
}

void CP25Data::setSrcId(unsigned int id)
{
    m_srcId = id;
}

unsigned int CP25Data::getSrcId() const
{
    return m_srcId;
}

void CP25Data::setEmergency(bool on)
{
    m_emergency = on;
}

bool CP25Data::getEmergency() const
{
    return m_emergency;
}

void CP25Data::setLCF(unsigned char lcf)
{
    m_lcf = lcf;
}

unsigned char CP25Data::getLCF() const
{
    return m_lcf;
}

void CP25Data::setDstId(unsigned int id)
{
    m_dstId = id;
}

unsigned int CP25Data::getDstId() const
{
    return m_dstId;
}

void CP25Data::setVoiceCall(unsigned int srcId, unsigned int dstId,
                            bool unitToUnit)
{
    reset();
    m_lcf = unitToUnit ? P25_LCF_PRIVATE : P25_LCF_GROUP;
    m_srcId = srcId;
    m_dstId = dstId;
}

void CP25Data::reset()
{
    ::memset(m_mi, 0x00U, P25_MI_LENGTH_BYTES);

    m_algId = P25_ALGO_UNENCRYPT;
    m_kId = 0x0000U;
    m_lcf = P25_LCF_GROUP;
    m_mfId = 0x00U;
    m_srcId = 0U;
    m_dstId = 0U;
    m_emergency = false;
    m_essValid = false;
    m_lcValid = false;
}

bool CP25Data::getLinkControl(unsigned char *lc) const
{
    if (m_lcValid)
        ::memcpy(lc, m_lc, LC_BYTES);

    return m_lcValid;
}

void CP25Data::decodeLDUHamming(const unsigned char *data, unsigned char *raw,
                                const uint8_t *soft)
{
    unsigned int n = 0U;
    unsigned int m = 0U;
    for (unsigned int i = 0U; i < 4U; i++) {
        bool hamming[10U];

        for (unsigned int j = 0U; j < 10U; j++) {
            hamming[j] = READ_BIT(data, n);
            n++;
        }

        if (soft != NULL) {
            // Two least-confident slots of this codeword become erasures
            // (the code's distance-3 budget); the erasure decoder keeps
            // the blind correction as its own fallback.
            bool erasure[10U] = {};
            for (int k = 0; k < 2; k++) {
                int best = -1;
                unsigned char bestC = 255U;
                for (unsigned int j = 0U; j < 10U; j++) {
                    if (erasure[j] || soft[n - 10U + j] > bestC)
                        continue;
                    bestC = soft[n - 10U + j];
                    best = (int)j;
                }
                if (best >= 0)
                    erasure[best] = true;
            }
            CHamming::decode1063(hamming, erasure);
        } else {
            CHamming::decode1063(hamming);
        }

        for (unsigned int j = 0U; j < 6U; j++) {
            WRITE_BIT(raw, m, hamming[j]);
            m++;
        }
    }
}

void CP25Data::encodeLDUHamming(unsigned char *data, const unsigned char *raw)
{
    unsigned int n = 0U;
    unsigned int m = 0U;
    for (unsigned int i = 0U; i < 4U; i++) {
        bool hamming[10U];

        for (unsigned int j = 0U; j < 6U; j++) {
            hamming[j] = READ_BIT(raw, m);
            m++;
        }

        CHamming::encode1063(hamming);

        for (unsigned int j = 0U; j < 10U; j++) {
            WRITE_BIT(data, n, hamming[j]);
            n++;
        }
    }
}
