/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FPU square root for the Renesas RX610, for Codec 2 in the ID-5100 main
 * unit's voice builds.
 *
 * The RXv1 FPU has FADD/FSUB/FMUL/FDIV but no FSQRT, so GCC calls newlib's
 * sqrtf(), which forwards to __ieee754_sqrtf(): a bit-by-bit integer loop
 * costing about 380 cycles per call.  Codec 2 mode 3200 calls sqrtf() about
 * 610 times per 20 ms decoded frame (lpc_post_filter() and aks_to_M2()), so
 * that loop alone is about 18 % of the decoder.
 *
 * Drop-in replacement: defining sqrtf() (and, since the RX toolchains use
 * 32-bit doubles, sqrt()) in an ordinary object file makes the linker
 * resolve every call here and never pull newlib's wf_sqrt.o (which defines
 * both) out of libm.a.  No codec2 or newlib source changes.  newlib
 * functions that call __ieee754_sqrtf() directly (acosf(), asinf()) are
 * unaffected.
 *
 * sqrtf() method, for a positive normal or subnormal x:
 *  1. Write x = xm * 4^k with xm in [1, 4) using integer operations on the
 *     bit pattern (subnormals are normalised with integer shifts first).
 *     Every FPU operand and intermediate is then a normal number near 1:
 *     no overflow or underflow, and FPSW.DN (Miosix runs with DN=1, which
 *     flushes subnormals to zero) does not matter.
 *  2. 1/sqrt(xm) from the integer "magic constant" estimate 0x5f375a86
 *     (relative error < 3.5e-2), then two Newton-Raphson steps
 *     y = y * (1.5 - (xm/2) * y^2): error 3.5e-2 -> 1.8e-3 -> 4.7e-6.
 *  3. s = xm * y, then one Heron correction from the residual,
 *     s = s + (y/2) * (xm - s*s).  s is now within 1 ulp of sqrt(xm).
 *  4. Exact integer rounding fix-up: with s = S*2^-23 and xm = X*2^-46,
 *     D = X - S^2 is small (|D| < 2^26), so it is exact in 32-bit modular
 *     arithmetic; D > S means sqrt(xm) is above the midpoint s + ulp/2,
 *     D <= -S means below s - ulp/2.  Step s by one ulp accordingly.
 *  5. Scale by 2^k by adding k to the exponent field (exact).
 * The result is the correctly rounded square root, bit-identical to
 * newlib's (verified for all 2^31 positive floats, subnormals included,
 * on a host with IEEE single precision, round to nearest, no FMA - the same
 * arithmetic as the RXv1 FPU).  Cost: 12 FPU ops and ~40 integer
 * instructions, about 110 cycles per call versus about 380.
 *
 * Special values match newlib: sqrtf(+-0) = +-0, sqrtf(+inf) = +inf,
 * sqrtf(NaN) = quiet NaN, sqrtf(x < 0) = NaN with errno = EDOM (also for
 * -inf).  matherr()/_LIB_VERSION are not consulted.
 *
 * Measured with QEMU's instruction counts and analysis/codec2-rx610's
 * cycle model: Codec 2 3200 decode -12.8 % (2.68 M to 2.34 M cycles per
 * 40 ms), encode -1.4 %, encoded bits and decoded samples unchanged.
 *
 * C99.  Built with OpenRTX's RX610 flags: rx-miosix-elf-gcc -Os -mcpu=rx610
 * -mbig-endian-data -fsingle-precision-constant.  float and uint32_t share
 * one byte order, so the bit manipulation is endian-neutral.
 */

#include <errno.h>
#include <math.h>
#include <stdint.h>

typedef union {
    float f;
    uint32_t u;
} fm_bits;

float sqrtf(float x)
{
    fm_bits v, r;
    uint32_t m;
    int32_t e, k;
    uint32_t t;
    float xm, hx, y, s;

    v.f = x;

    /* Fast filter: true for +0, +inf, NaN and anything with the sign bit
     * set (negatives, -0, -inf, -NaN). */
    if ((v.u - 1u) >= 0x7f7fffffu) {
        if ((v.u & 0x7fffffffu) == 0u)         /* +-0 -> +-0            */
            return x;
        if ((v.u & 0x7fffffffu) > 0x7f800000u) /* NaN -> quiet NaN      */
        {
            v.u |= 0x00400000u;
            return v.f;
        }
        if (v.u == 0x7f800000u) /* +inf -> +inf          */
            return x;
        errno = EDOM;           /* x < 0, -inf -> NaN    */
        v.u = 0x7fc00000u;
        return v.f;
    }

    /* x is positive and finite: x = 1.m * 2^(e - 127) */
    m = v.u & 0x007fffffu;
    e = (int32_t)(v.u >> 23);
    if (e == 0) {
        /* Subnormal: shift the mantissa up until the implicit bit is set,
         * lowering the (virtual) exponent accordingly. */
        e = 1;
        while ((m & 0x00800000u) == 0u) {
            m <<= 1;
            e--;
        }
        m &= 0x007fffffu;
    }

    /* e - 127 = 2k + p with p in {0, 1}; bias by 256 to stay non-negative */
    t = (uint32_t)(e - 127 + 256);
    k = (int32_t)(t >> 1) - 128;
    v.u = ((127u + (t & 1u)) << 23) | m; /* xm = x / 4^k in [1, 4) */
    xm = v.f;

    /* 1/sqrt(xm): magic-constant estimate, then two Newton steps */
    r.u = 0x5f375a86u - (v.u >> 1);
    y = r.f;
    hx = 0.5f * xm;
    y = y * (1.5f - hx * y * y);
    y = y * (1.5f - hx * y * y);

    /* sqrt(xm) = xm / sqrt(xm), refined once from the exact-ish residual */
    s = xm * y;
    s = s + (0.5f * y) * (xm - s * s);

    /* s is now within 1 ulp of sqrt(xm).  Round it correctly with an exact
     * integer test.  With s = S * 2^-23 and xm = X * 2^-46 (S, X integers),
     * D = X - S^2 satisfies |D| < 2^26, so it is exact when computed modulo
     * 2^32.  sqrt(xm) lies above the midpoint s + ulp/2 iff D > S, and
     * below s - ulp/2 iff D <= -S (it is never exactly on a midpoint). */
    r.f = s;
    if (r.u < 0x3f800000u) /* sqrt(xm) >= 1         */
        r.u = 0x3f800000u;
    {
        uint32_t S = r.u - 0x3f800000u + 0x00800000u;
        uint32_t X = (m | 0x00800000u) << (23u + (t & 1u));
        int32_t D = (int32_t)(X - S * S); /* GCC: modular conversion */

        if (D > (int32_t)S)
            r.u++;
        else if (D <= -(int32_t)S)
            r.u--;
    }

    /* Multiply by 2^k through the exponent field (exact) */
    r.u += (uint32_t)k << 23;
    return r.f;
}

#if __SIZEOF_DOUBLE__ == __SIZEOF_FLOAT__
/* RX GCC uses 32-bit doubles and newlib's wf_sqrt.o defines sqrt() next to
 * sqrtf(): provide sqrt() as well so that object is never linked (it would
 * clash with the sqrtf() above). */
double sqrt(double x)
{
    return sqrtf((float)x);
}
#endif
