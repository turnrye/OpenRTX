/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX: byte order follows -mbig-endian-data.
 */

#ifndef ENDIANNESS_IMPL_H
#define ENDIANNESS_IMPL_H

#if defined(__RX_BIG_ENDIAN__) || (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define MIOSIX_BIG_ENDIAN
#else
#define MIOSIX_LITTLE_ENDIAN
#endif

#ifdef __cplusplus
#define __MIOSIX_INLINE inline
#else //__cplusplus
#define __MIOSIX_INLINE static inline
#endif //__cplusplus

__MIOSIX_INLINE unsigned short swapBytes16(unsigned short x)
{
    return __builtin_bswap16(x);
}

__MIOSIX_INLINE unsigned int swapBytes32(unsigned int x)
{
    return __builtin_bswap32(x);
}

__MIOSIX_INLINE unsigned long long swapBytes64(unsigned long long x)
{
    return __builtin_bswap64(x);
}

#undef __MIOSIX_INLINE

#endif //ENDIANNESS_IMPL_H
