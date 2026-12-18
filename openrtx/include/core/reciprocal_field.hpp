/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RECIPROCAL_FIELD_H
#define RECIPROCAL_FIELD_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

/**
 * A Galois field seen through the inverse of its primitive element: the
 * field of the reciprocal primitive polynomial, whose root is 1 / alpha.
 * Elements keep the representation of the field it views, so a code over
 * either polynomial shares one set of tables: GaloisField<6, 0x43> viewed
 * this way is GF(2^6) built on x^6 + x^5 + 1. Interfaces as GaloisField.
 *
 * @tparam Field: the GaloisField viewed.
 */
template <class Field>
class ReciprocalField
{
public:
    static constexpr unsigned ORDER = Field::ORDER;
    static constexpr uint8_t LOG_ZERO = Field::LOG_ZERO;

    /**
     * Power of the primitive element, the inverse of the viewed one.
     *
     * @param i: the exponent, any value.
     * @return alpha^-i of the viewed field.
     */
    static uint8_t exp(const unsigned i)
    {
        // alpha^-i is alpha^((ORDER - 1) i): one reduction, in Field::exp()
        return Field::exp((ORDER - 1) * i);
    }

    /**
     * Power of the primitive element for a reduced exponent, without the
     * reduction of exp().
     *
     * @param i: the exponent, at most ORDER.
     * @return alpha^-i of the viewed field.
     */
    static uint8_t expReduced(const unsigned i)
    {
        return Field::expReduced(ORDER - i);
    }

    /**
     * Logarithm of an element to the base of the primitive element.
     *
     * @param a: the element.
     * @return i such that exp(i) is a, LOG_ZERO if a is zero.
     */
    static uint8_t log(const uint8_t a)
    {
        const uint8_t l = Field::log(a);
        if ((l == 0) || (l == LOG_ZERO))
            return l;

        return static_cast<uint8_t>(ORDER - l);
    }

    /**
     * Product of two elements.
     *
     * @param a: first element.
     * @param b: second element.
     * @return a * b.
     */
    static uint8_t mul(const uint8_t a, const uint8_t b)
    {
        return Field::mul(a, b);
    }

    /**
     * Inverse of a non-zero element.
     *
     * @param a: the element, not zero.
     * @return 1 / a.
     */
    static uint8_t inv(const uint8_t a)
    {
        return Field::inv(a);
    }
};

#endif // RECIPROCAL_FIELD_H
