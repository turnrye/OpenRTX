/*
 *   Copyright (C) 2010,2016 by Jonathan Naylor G4KLX
 *   Copyright (C) 2002 by Robert H. Morelos-Zaragoza. All rights reserved.
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "protocols/P25/Golay24128.h"
#include "core/golay.h"

unsigned int CGolay24128::encode23127(unsigned int data)
{
    return golay24_encode(data) & 0xFFFFFEU;
}

unsigned int CGolay24128::encode24128(unsigned int data)
{
    return golay24_encode(data);
}

unsigned int CGolay24128::decode23127(unsigned int code)
{
    return golay23_decode(code);
}

unsigned int CGolay24128::decode23127(unsigned int code,
                                      unsigned int erasureMask, bool *ok)
{
    uint16_t data;
    const int ret = golay23_erasureDecode(code, erasureMask, &data);

    if (ok != nullptr)
        *ok = (ret == 0);

    return data;
}

unsigned int CGolay24128::decode24128(unsigned int code)
{
    return decode23127(code >> 1);
}

unsigned int CGolay24128::decode24128(unsigned char *bytes)
{
    unsigned int code = bytes[0U];
    code <<= 8;
    code |= bytes[1U];
    code <<= 8;
    code |= bytes[2U];

    return decode23127(code >> 1);
}
