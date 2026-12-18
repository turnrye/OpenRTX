/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 direct-carrier FSK symbol table and lever mapping, see
 * Id5100Fsk.hpp.
 */
#include <cerrno>
#include "Id5100Fsk.hpp"
#include "core/crc.h"

namespace id5100
{

/// The amateur sub-bands the FSK modes may use, Hz (Part 97 2 m and 70 cm,
/// alt-modulation-options.md 4)
static constexpr uint32_t BANDS[][2] = {
    { 144000000, 148000000 },
    { 420000000, 450000000 },
};

/// The longest table, us: the engine's ceiling on a key-up is 120 s
static constexpr uint64_t MAX_DURATION_US = 120000000;

/// REFC is the SUB's 8-bit D/A (rx610-radio-control.md 3, reg 0x1C/0x1D)
static constexpr int32_t REFC_MAX = 255;

/** Divide, rounding half away from zero. */
static int64_t divRound(int64_t a, int64_t b)
{
    int64_t q = a / b;
    const int64_t r = a % b;
    const int64_t absR = (r < 0) ? -r : r;
    const int64_t absB = (b < 0) ? -b : b;
    if ((2 * absR) >= absB)
        q += ((a < 0) != (b < 0)) ? -1 : 1;

    return q;
}

static int32_t clampDa(int64_t v)
{
    if (v > FskSequencer::DA_MAX)
        return FskSequencer::DA_MAX;
    if (v < -FskSequencer::DA_MAX)
        return -FskSequencer::DA_MAX;

    return static_cast<int32_t>(v);
}

bool fskBandAllowed(uint32_t lowHz, uint32_t highHz)
{
    for (const auto &band : BANDS) {
        if ((lowHz >= band[0]) && (highHz <= band[1]) && (lowHz <= highHz))
            return true;
    }

    return false;
}

FskSequencer::FskSequencer() :
    table(), cal(), symStartUs(0), symEndUs(0), integral(0), unitUs(0),
    rampUs(0), lastUs(0), spacingMilliHz(0), offsetMilliHz(0), refcFrom(0),
    refcTo(0), daFrom(0), daTo(0), count(0), loaded(0), index(0)
{
}

FskSequencer::~FskSequencer()
{
}

int FskSequencer::load(uint32_t unit, int32_t spacing, size_t n, uint32_t ramp)
{
    if ((n == 0) || (n > MAX_SYMBOLS) || (unit == 0) || (ramp > unit))
        return -EINVAL;

    unitUs = unit;
    spacingMilliHz = spacing;
    rampUs = ramp;
    count = n;
    loaded = 0;
    index = 0;
    return 0;
}

int FskSequencer::append(uint8_t tone, uint8_t units)
{
    if (units == 0)
        return -EINVAL;
    if (loaded >= count)
        return -ENOSPC;

    table[loaded].tone = tone;
    table[loaded].units = units;
    loaded++;
    return 0;
}

uint16_t FskSequencer::checksum() const
{
    return crc_ccittFalse(table.data(), loaded * sizeof(FskSymbol));
}

uint64_t FskSequencer::durationUs() const
{
    uint64_t units = 0;
    for (size_t i = 0; i < loaded; i++)
        units += table[i].units;

    return units * unitUs;
}

void FskSequencer::offsetRange(int32_t offset, int32_t &lo, int32_t &hi) const
{
    uint8_t minTone = 255;
    uint8_t maxTone = 0;
    for (size_t i = 0; i < loaded; i++) {
        if (table[i].tone < minTone)
            minTone = table[i].tone;
        if (table[i].tone > maxTone)
            maxTone = table[i].tone;
    }

    if (loaded == 0)
        minTone = 0;

    const int32_t a = offset + (minTone * spacingMilliHz);
    const int32_t b = offset + (maxTone * spacingMilliHz);
    lo = (a < b) ? a : b;
    hi = (a < b) ? b : a;
}

void FskSequencer::map(const FskCal &cal, int64_t offset, int32_t &refc,
                       int32_t &da, int integralSign)
{
    const int64_t k = cal.mHzPerCount;
    int64_t c = divRound(offset, k);
    int64_t r = offset - (c * k);

    // REFC one count the other way leaves a remainder of the other sign:
    // take it when the nearest one's DA0 value would grow the integral
    if ((cal.daMilliHz != 0) && (r != 0) && (integralSign != 0)) {
        const int daSign = ((r > 0) == (cal.daMilliHz > 0)) ? 1 : -1;
        if (daSign == integralSign) {
            c += ((r > 0) == (k > 0)) ? 1 : -1;
            r = offset - (c * k);
        }
    }

    refc = static_cast<int32_t>(c);
    da = (cal.daMilliHz != 0) ? clampDa(divRound(r, cal.daMilliHz)) : 0;
}

int FskSequencer::start(const FskCal &c, int32_t offset)
{
    if ((loaded == 0) || (loaded != count))
        return -ENODATA;
    if (c.mHzPerCount == 0)
        return -EINVAL;
    if (durationUs() > MAX_DURATION_US)
        return -E2BIG;

    // The extreme tones, and with DA0 one REFC count either side of them
    // (map() may round the other way)
    int32_t lo, hi;
    offsetRange(offset, lo, hi);
    int32_t refcLo, refcHi, da;
    map(c, lo, refcLo, da, 0);
    map(c, hi, refcHi, da, 0);
    if (refcLo > refcHi) {
        const int32_t t = refcLo;
        refcLo = refcHi;
        refcHi = t;
    }

    const int32_t margin = (c.daMilliHz != 0) ? 1 : 0;
    if (((c.centre + refcLo - margin) < 0)
        || ((c.centre + refcHi + margin) > REFC_MAX))
        return -ERANGE;

    cal = c;
    offsetMilliHz = offset;
    integral = 0;
    lastUs = 0;
    symEndUs = 0;
    enter(0);
    refcFrom = refcTo;
    daFrom = daTo;
    return 0;
}

void FskSequencer::enter(size_t i)
{
    index = i;
    symStartUs = symEndUs;
    symEndUs = symStartUs + (static_cast<uint64_t>(table[i].units) * unitUs);
    refcFrom = refcTo;
    daFrom = daTo;

    const int sign = ((cal.tauMs == 0) || (integral == 0)) ? 0 :
                     (integral > 0)                        ? 1 :
                                                             -1;
    const int64_t off = offsetMilliHz
                      + (static_cast<int64_t>(table[i].tone) * spacingMilliHz);
    map(cal, off, refcTo, daTo, sign);
}

FskSequencer::Output FskSequencer::update(uint32_t tUs)
{
    Output out;

    while ((index < loaded) && (tUs >= symEndUs)) {
        if ((index + 1) < loaded)
            enter(index + 1);
        else
            index = loaded;
    }

    if (index >= loaded) {
        out.refc = static_cast<uint8_t>(cal.centre + refcTo);
        out.da = static_cast<int16_t>(daTo);
        out.done = true;
        return out;
    }

    // The transition: both levers walk from the last symbol's values
    int32_t refc = refcTo;
    int32_t d = daTo;
    const uint64_t dt = tUs - symStartUs;
    if ((index > 0) && (dt < rampUs)) {
        refc = refcFrom
             + static_cast<int32_t>(divRound(
                 static_cast<int64_t>(refcTo - refcFrom) * dt, rampUs));
        d = daFrom
          + static_cast<int32_t>(
                divRound(static_cast<int64_t>(daTo - daFrom) * dt, rampUs));
    }

    // The AC-coupled DA0 path holds a level only with its integral added:
    // u = d + (1 / tau) * integral of d
    int64_t u = d;
    if ((cal.tauMs != 0) && (cal.daMilliHz != 0)) {
        integral += static_cast<int64_t>(d) * (tUs - lastUs);
        u += integral / (static_cast<int64_t>(cal.tauMs) * 1000);
    }

    lastUs = tUs;
    out.refc = static_cast<uint8_t>(cal.centre + refc);
    out.da = static_cast<int16_t>(clampDa(u));
    out.done = false;
    return out;
}

} // namespace id5100
