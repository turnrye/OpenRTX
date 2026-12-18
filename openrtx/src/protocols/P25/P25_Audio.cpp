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

#include "protocols/P25/P25Audio.h"
#include "protocols/P25/P25Utils.h"
#include "protocols/P25/Golay24128.h"
#include "protocols/P25/Hamming.h"

#include <cstdio>

const unsigned char BIT_MASK_TABLE[] = { 0x80U, 0x40U, 0x20U, 0x10U,
                                         0x08U, 0x04U, 0x02U, 0x01U };

#define WRITE_BIT(p, i, b)                                        \
    p[(i) >> 3] = (b) ? (p[(i) >> 3] | BIT_MASK_TABLE[(i) & 7]) : \
                        (p[(i) >> 3] & ~BIT_MASK_TABLE[(i) & 7])
#define READ_BIT(p, i) (p[(i) >> 3] & BIT_MASK_TABLE[(i) & 7])

CP25Audio::CP25Audio() : m_fec()
{
}

CP25Audio::~CP25Audio()
{
}

unsigned int CP25Audio::process(unsigned char *data, const uint8_t *soft,
                                uint8_t (*errors)[CAMBEFEC::IMBE_CODEWORDS])
{
    unsigned int errs = 0U;

    unsigned char imbe[18U];
    unsigned char imbeSoft[144U];

    /* The nine IMBE fields of an LDU audio block. */
    static const struct {
        unsigned int start;
        unsigned int stop;
    } fields[IMBE_FRAMES] = { { 114U, 262U },   { 262U, 410U },
                              { 452U, 600U },   { 640U, 788U },
                              { 830U, 978U },   { 1020U, 1168U },
                              { 1208U, 1356U }, { 1398U, 1546U },
                              { 1578U, 1726U } };

    for (size_t n = 0; n < IMBE_FRAMES; n++) {
        const auto &f = fields[n];
        CP25Utils::decode(data, imbe, f.start, f.stop);
        if (soft != NULL)
            CP25Utils::softSlice(soft, imbeSoft, f.start, f.stop);
        errs += m_fec.regenerateIMBE(imbe, soft != NULL ? imbeSoft : NULL,
                                     errors != NULL ? errors[n] : NULL);
        CP25Utils::encode(imbe, data, f.start, f.stop);
    }

    return errs;
}

void CP25Audio::decode(const unsigned char *data, unsigned char *imbe,
                       unsigned int n)
{
    unsigned char temp[18U];

    switch (n) {
        case 0U:
            CP25Utils::decode(data, temp, 114U, 262U);
            break;
        case 1U:
            CP25Utils::decode(data, temp, 262U, 410U);
            break;
        case 2U:
            CP25Utils::decode(data, temp, 452U, 600U);
            break;
        case 3U:
            CP25Utils::decode(data, temp, 640U, 788U);
            break;
        case 4U:
            CP25Utils::decode(data, temp, 830U, 978U);
            break;
        case 5U:
            CP25Utils::decode(data, temp, 1020U, 1168U);
            break;
        case 6U:
            CP25Utils::decode(data, temp, 1208U, 1356U);
            break;
        case 7U:
            CP25Utils::decode(data, temp, 1398U, 1546U);
            break;
        case 8U:
            CP25Utils::decode(data, temp, 1578U, 1726U);
            break;
        default:
            return;
    }

    bool bit[144U];

    // De-interleave
    for (unsigned int i = 0U; i < 144U; i++) {
        unsigned int n = IMBE_INTERLEAVE[i];
        bit[i] = READ_BIT(temp, n);
    }

    // now ..

    // 12 voice bits     0
    // 11 golay bits     12
    //
    // 12 voice bits     23
    // 11 golay bits     35
    //
    // 12 voice bits     46
    // 11 golay bits     58
    //
    // 12 voice bits     69
    // 11 golay bits     81
    //
    // 11 voice bits     92
    //  4 hamming bits   103
    //
    // 11 voice bits     107
    //  4 hamming bits   118
    //
    // 11 voice bits     122
    //  4 hamming bits   133
    //
    //  7 voice bits     137

    // c0
    unsigned int c0data = 0U;
    for (unsigned int i = 0U; i < 12U; i++)
        c0data = (c0data << 1) | (bit[i] ? 0x01U : 0x00U);

    bool prn[114U];

    // Create the whitening vector and save it for future use
    unsigned int p = 16U * c0data;
    for (unsigned int i = 0U; i < 114U; i++) {
        p = (173U * p + 13849U) % 65536U;
        prn[i] = p >= 32768U;
    }

    // De-whiten some bits
    for (unsigned int i = 0U; i < 114U; i++)
        bit[i + 23U] ^= prn[i];

    unsigned int offset = 0U;
    for (unsigned int i = 0U; i < 12U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 0U]);
    for (unsigned int i = 0U; i < 12U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 23U]);
    for (unsigned int i = 0U; i < 12U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 46U]);
    for (unsigned int i = 0U; i < 12U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 69U]);
    for (unsigned int i = 0U; i < 11U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 92U]);
    for (unsigned int i = 0U; i < 11U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 107U]);
    for (unsigned int i = 0U; i < 11U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 122U]);
    for (unsigned int i = 0U; i < 7U; i++, offset++)
        WRITE_BIT(imbe, offset, bit[i + 137U]);
}

void CP25Audio::encode(unsigned char *data, const unsigned char *imbe,
                       unsigned int n)
{
    bool bTemp[144U];
    bool *bit = bTemp;

    // c0
    unsigned int c0 = 0U;
    for (unsigned int i = 0U; i < 12U; i++) {
        bool b = READ_BIT(imbe, i);
        c0 = (c0 << 1) | (b ? 0x01U : 0x00U);
    }
    unsigned int g2 = CGolay24128::encode23127(c0);
    for (int i = 23; i >= 0; i--) {
        bit[i] = (g2 & 0x01U) == 0x01U;
        g2 >>= 1;
    }
    bit += 23U;

    // c1
    unsigned int c1 = 0U;
    for (unsigned int i = 12U; i < 24U; i++) {
        bool b = READ_BIT(imbe, i);
        c1 = (c1 << 1) | (b ? 0x01U : 0x00U);
    }
    g2 = CGolay24128::encode23127(c1);
    for (int i = 23; i >= 0; i--) {
        bit[i] = (g2 & 0x01U) == 0x01U;
        g2 >>= 1;
    }
    bit += 23U;

    // c2
    unsigned int c2 = 0;
    for (unsigned int i = 24U; i < 36U; i++) {
        bool b = READ_BIT(imbe, i);
        c2 = (c2 << 1) | (b ? 0x01U : 0x00U);
    }
    g2 = CGolay24128::encode23127(c2);
    for (int i = 23; i >= 0; i--) {
        bit[i] = (g2 & 0x01U) == 0x01U;
        g2 >>= 1;
    }
    bit += 23U;

    // c3
    unsigned int c3 = 0U;
    for (unsigned int i = 36U; i < 48U; i++) {
        bool b = READ_BIT(imbe, i);
        c3 = (c3 << 1) | (b ? 0x01U : 0x00U);
    }
    g2 = CGolay24128::encode23127(c3);
    for (int i = 23; i >= 0; i--) {
        bit[i] = (g2 & 0x01U) == 0x01U;
        g2 >>= 1;
    }
    bit += 23U;

    // c4
    for (unsigned int i = 0U; i < 11U; i++)
        bit[i] = READ_BIT(imbe, i + 48U);
    CHamming::encode15113_1(bit);
    bit += 15U;

    // c5
    for (unsigned int i = 0U; i < 11U; i++)
        bit[i] = READ_BIT(imbe, i + 59U);
    CHamming::encode15113_1(bit);
    bit += 15U;

    // c6
    for (unsigned int i = 0U; i < 11U; i++)
        bit[i] = READ_BIT(imbe, i + 70U);
    CHamming::encode15113_1(bit);
    bit += 15U;

    // c7
    for (unsigned int i = 0U; i < 7U; i++)
        bit[i] = READ_BIT(imbe, i + 81U);

    bool prn[114U];

    // Create the whitening vector and save it for future use
    unsigned int p = 16U * c0;
    for (unsigned int i = 0U; i < 114U; i++) {
        p = (173U * p + 13849U) % 65536U;
        prn[i] = p >= 32768U;
    }

    // Whiten some bits
    for (unsigned int i = 0U; i < 114U; i++)
        bTemp[i + 23U] ^= prn[i];

    unsigned char temp[18U];

    // Interleave
    for (unsigned int i = 0U; i < 144U; i++) {
        unsigned int n = IMBE_INTERLEAVE[i];
        WRITE_BIT(temp, n, bTemp[i]);
    }

    switch (n) {
        case 0U:
            CP25Utils::encode(temp, data, 114U, 262U);
            break;
        case 1U:
            CP25Utils::encode(temp, data, 262U, 410U);
            break;
        case 2U:
            CP25Utils::encode(temp, data, 452U, 600U);
            break;
        case 3U:
            CP25Utils::encode(temp, data, 640U, 788U);
            break;
        case 4U:
            CP25Utils::encode(temp, data, 830U, 978U);
            break;
        case 5U:
            CP25Utils::encode(temp, data, 1020U, 1168U);
            break;
        case 6U:
            CP25Utils::encode(temp, data, 1208U, 1356U);
            break;
        case 7U:
            CP25Utils::encode(temp, data, 1398U, 1546U);
            break;
        case 8U:
            CP25Utils::encode(temp, data, 1578U, 1726U);
            break;
        default:
            return;
    }
}
