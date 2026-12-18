/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2009-2017 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Demodulator.hpp"
#include "protocols/DMR/Bits.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include <algorithm>
#include <cstring>

using namespace DMR;

/*
 * Ported from MMDVM DMRDMORX.cpp and IO.cpp, with the opposite sign
 * convention: a positive sample is a positive symbol (+3), as on air and in
 * the M17 demodulator.
 *
 * The sample history is one TDMA frame long, so a burst found at a position
 * comes back at the same position in the following frames: once locked, the
 * receiver looks for the next sync within a sample of the last one and
 * hands over a burst each time the history pointer reaches its end.
 */

/* Sign errors allowed in the sync symbols, and bit errors in the sync bits */
static constexpr uint8_t MAX_SYNC_SIGN_ERRS = 2;
static constexpr uint8_t MAX_SYNC_BIT_ERRS = 3;

/* +1/+3 decision threshold, as a fraction of the +3 level: Q15(0.595) */
static constexpr int32_t THRESHOLD_FACTOR = 19505;

/* Symbols from the last sync symbol to the last burst symbol */
static constexpr size_t SYNC_TO_END_SYMBOLS = BURST_SYMBOLS - SYNC_SYMBOLS
                                            - (SYNC_START_BIT / 2);

/* Correlation peak position, in 1/256 sample, at most half a sample */
static constexpr int32_t HALF_SAMPLE = 128;

constexpr uint32_t Demodulator::SAMPLE_RATE;
constexpr size_t Demodulator::SAMPLES_PER_SYMBOL;
constexpr size_t Demodulator::SLOT_SAMPLES;
constexpr size_t Demodulator::FILTER_TAPS;
constexpr size_t Demodulator::FRAME_SAMPLES;
constexpr size_t Demodulator::EVENTS;
constexpr size_t Demodulator::LEVELS;

/*
 * Receive filter: root raised cosine, roll-off 0.2, spanning 8 symbols at 5
 * samples per symbol, MMDVM IO.cpp RRC_0_2_FILTER, Q15 with unity DC gain
 * (the taps sum to 32768).
 */
const std::array<int16_t, Demodulator::FILTER_TAPS> Demodulator::RX_FILTER = {
    181,  47,   -153,  -330,  -383,  -250,  50,   411,  665,  655,  308,
    -305, -968, -1373, -1222, -348,  1204,  3158, 5074, 6471, 6984, 6471,
    5074, 3158, 1204,  -348,  -1222, -1373, -968, -305, 308,  655,  665,
    411,  50,   -250,  -383,  -330,  -153,  47,   181,
};

/*
 * DC estimate: a first order low pass, butter(1, 2 * 1.6 / 24000) in
 * MATLAB, a time constant of 100 ms. MMDVM's, butter(1, 0.001), follows the
 * runs of equal symbols of a burst: a slower one leaves the burst alone, and
 * the decision centre taken from the syncs follows a carrier offset.
 */
const std::array<float, 2> Demodulator::DC_NUM = {
    0.0002093957f,
    0.0002093957f,
};
const std::array<float, 2> Demodulator::DC_DEN = {
    1.0f,
    -0.9995812087f,
};

Demodulator::Demodulator() :
    rxFilter(RX_FILTER), dcFilter(DC_NUM, DC_DEN), link(Link::DIRECT),
    inverted(false), fromSymbols(false)
{
    setLink(Link::DIRECT);
    reset();
}

Demodulator::~Demodulator()
{
}

void Demodulator::reset()
{
    unlock();

    rxFilter.reset();
    dcFilter.reset();
    buffer.fill(0);
    signs.fill(0);
    centre.fill(0);
    threshold.fill(0);
    syncPattern = dataSigns;
    sampleTotal = 0;
    dataPtr = 0;
    syncPtr = 0;
    endPtr = 0;
    timing = 0;
    bitPtr = 0;
    levelPtr = 0;
    eventHead = 0;
    eventCount = 0;
    fromSymbols = false;
}

void Demodulator::unlock()
{
    maxCorr = 0;
    control = Control::NONE;
    lastSlot = -1;
    slotMismatch = 0;
    lostCount = 0;
    isLocked = false;
    haveEnd = false;
}

void Demodulator::invertPhase(const bool invert)
{
    inverted = invert;
}

void Demodulator::setLink(const Link newLink)
{
    if (newLink != link)
        unlock();

    link = newLink;

    const SyncSet &own = (link == Link::REPEATER) ? BS_SYNCS : MS_SYNCS;
    dataSigns = own.dataSigns;
    voiceSigns = ~own.dataSigns & SYNC_SIGNS_MASK;
    dataSync = own.data;
    voiceSync = own.voice;
}

/**
 * Tell whether a position of the history is within a sample of another.
 */
static bool nearPosition(const size_t pos, const size_t centre,
                         const size_t length)
{
    const size_t min = (centre + length - 1) % length;
    const size_t max = (centre + 1) % length;

    if (min < max)
        return (pos >= min) && (pos <= max);

    return (pos >= min) || (pos <= max);
}

void Demodulator::process(const int16_t *samples, const size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const int16_t sample = filter(samples[i]);

        buffer[dataPtr] = sample;
        signs[bitPtr] = (signs[bitPtr] << 1) | ((sample > 0) ? 1 : 0);

        // Once locked, the next sync is expected a frame after the last one
        if (isLocked == false)
            correlateSync(true);
        else if (nearPosition(dataPtr, syncPtr, FRAME_SAMPLES))
            correlateSync(false);

        if (haveEnd && (dataPtr == endPtr))
            endOfBurst();

        dataPtr = (dataPtr + 1) % FRAME_SAMPLES;
        bitPtr = (bitPtr + 1) % SAMPLES_PER_SYMBOL;
        sampleTotal++;
    }
}

void Demodulator::symbols(const struct softSymbol *symbols, const size_t count,
                          const int16_t outer)
{
    // The outer level at a third of full scale, as the filter leaves it
    static constexpr int32_t OUTER_LEVEL = 10922;

    fromSymbols = true;
    for (size_t i = 0; i < count; i++) {
        const struct softSymbol &s = symbols[i];
        if (((s.flags & SYMBOL_BREAK) != 0) && isLocked)
            unlock();
        if ((s.flags & SYMBOL_EMPTY) != 0)
            continue;

        int32_t v = (outer != 0) ? (s.value * OUTER_LEVEL) / outer : s.value;
        v = std::max<int32_t>(INT16_MIN, std::min<int32_t>(INT16_MAX, v));
        std::array<int16_t, SAMPLES_PER_SYMBOL> held;
        held.fill(static_cast<int16_t>(v));
        process(held.data(), held.size());
    }
}

bool Demodulator::popEvent(Event &ev)
{
    if (eventCount == 0)
        return false;

    ev = events[eventHead];
    eventHead = (eventHead + 1) % EVENTS;
    eventCount--;

    return true;
}

int16_t Demodulator::filter(const int16_t raw)
{
    // Symbols come filtered: only the polarity applies
    if (fromSymbols)
        return (inverted && (raw != INT16_MIN)) ? -raw : raw;

    float in = static_cast<float>(raw);
    if (inverted)
        in = -in;

    // Halved for headroom: the filter output may exceed the input's range
    const float noDc = (in - dcFilter(in)) / 2.0f;
    const float clipped = std::max(-32768.0f, std::min(32767.0f, noDc));

    return rxFilter(static_cast<int16_t>(clipped));
}

/**
 * Position of the first sample of a sync whose last sample is at a position.
 */
static size_t syncStart(const size_t last, const size_t step,
                        const size_t length)
{
    return (last + length - ((SYNC_SYMBOLS - 1) * step)) % length;
}

void Demodulator::correlateSync(const bool first)
{
    const uint32_t sampleSigns = signs[bitPtr] & SYNC_SIGNS_MASK;
    const int errs = __builtin_popcount(sampleSigns ^ dataSigns);

    // The voice sync is the complement of the data sync
    const bool data = (errs <= MAX_SYNC_SIGN_ERRS);
    const bool voice = (errs >= (int)(SYNC_SYMBOLS - MAX_SYNC_SIGN_ERRS));
    if ((data == false) && (voice == false))
        return;

    const uint32_t pattern = data ? dataSigns : voiceSigns;
    const size_t start = syncStart(dataPtr, SAMPLES_PER_SYMBOL, FRAME_SAMPLES);

    int16_t c;
    int16_t t;
    const int32_t corr = syncLevels(start, pattern, c, t);
    if (corr <= maxCorr)
        return;

    if (syncBitsOk(start, data ? dataSync : voiceSync, c, t) == false)
        return;

    // A first sync sets the levels, the next ones are averaged
    if (first) {
        centre.fill(c);
        threshold.fill(t);
        levelPtr = 0;
    } else {
        centre[levelPtr] = c;
        threshold[levelPtr] = t;
        levelPtr = (levelPtr + 1) % LEVELS;
    }

    maxCorr = corr;
    control = data ? Control::DATA : Control::VOICE;
    syncPattern = pattern;
    syncPtr = dataPtr;

    // One sample after the last burst symbol, for the interpolation
    endPtr = (dataPtr + (SYNC_TO_END_SYMBOLS * SAMPLES_PER_SYMBOL) + 1)
           % FRAME_SAMPLES;
    haveEnd = true;
}

int32_t Demodulator::syncLevels(const size_t start, const uint32_t pattern,
                                int16_t &c, int16_t &t) const
{
    int32_t corr = 0;
    int16_t min = INT16_MAX;
    int16_t max = INT16_MIN;
    size_t ptr = start;

    for (size_t i = 0; i < SYNC_SYMBOLS; i++) {
        const int16_t val = buffer[ptr];

        max = std::max(max, val);
        min = std::min(min, val);

        // Sync symbols are all +3 or -3
        if (((pattern >> (SYNC_SYMBOLS - 1 - i)) & 1) != 0)
            corr += 3 * val;
        else
            corr -= 3 * val;

        ptr = (ptr + SAMPLES_PER_SYMBOL) % FRAME_SAMPLES;
    }

    c = static_cast<int16_t>((max + min) / 2);
    t = static_cast<int16_t>(((max - c) * THRESHOLD_FACTOR) >> 15);

    return corr;
}

bool Demodulator::syncBitsOk(const size_t start, const uint64_t expected,
                             const int16_t c, const int16_t t) const
{
    uint8_t bits[SYNC_BITS / 8] = {};
    samplesToBits(start, SYNC_SYMBOLS, bits, 0, c, t, 0);

    uint64_t sync = 0;
    for (size_t i = 0; i < sizeof(bits); i++)
        sync = (sync << 8) | bits[i];

    return __builtin_popcountll(sync ^ expected) <= MAX_SYNC_BIT_ERRS;
}

int32_t Demodulator::correlate(const size_t last, const uint32_t pattern) const
{
    size_t ptr = syncStart(last, SAMPLES_PER_SYMBOL, FRAME_SAMPLES);
    int32_t corr = 0;

    for (size_t i = 0; i < SYNC_SYMBOLS; i++) {
        if (((pattern >> (SYNC_SYMBOLS - 1 - i)) & 1) != 0)
            corr += buffer[ptr];
        else
            corr -= buffer[ptr];

        ptr = (ptr + SAMPLES_PER_SYMBOL) % FRAME_SAMPLES;
    }

    return corr;
}

int16_t Demodulator::estimateTiming() const
{
    const size_t before = (syncPtr + FRAME_SAMPLES - 1) % FRAME_SAMPLES;
    const size_t after = (syncPtr + 1) % FRAME_SAMPLES;
    const int32_t prev = correlate(before, syncPattern);
    const int32_t peak = correlate(syncPtr, syncPattern);
    const int32_t next = correlate(after, syncPattern);

    // Vertex of the parabola through the three points
    const int32_t den = prev - (2 * peak) + next;
    if (den >= 0)
        return 0;

    const int32_t offset = (HALF_SAMPLE * (prev - next)) / den;
    return static_cast<int16_t>(
        std::max(-HALF_SAMPLE, std::min(HALF_SAMPLE, offset)));
}

void Demodulator::samplesToBits(size_t start, const size_t count, uint8_t *bits,
                                const size_t offset, const int16_t centre,
                                const int16_t threshold,
                                const int16_t timing) const
{
    for (size_t i = 0; i < count; i++) {
        int32_t sample = buffer[start];

        // Quadratic interpolation through the sample and its neighbours
        if (timing != 0) {
            const size_t before = (start + FRAME_SAMPLES - 1) % FRAME_SAMPLES;
            const int32_t prev = buffer[before];
            const int32_t next = buffer[(start + 1) % FRAME_SAMPLES];
            const int32_t slope = (next - prev) * timing;
            const int32_t curve = (next - (2 * sample) + prev) * timing
                                * timing;

            sample += (slope / 512) + (curve / 131072);
        }

        sample -= centre;

        uint8_t dibit;
        if (sample > threshold)
            dibit = 0x01; // +3
        else if (sample > 0)
            dibit = 0x00; // +1
        else if (sample > -threshold)
            dibit = 0x02; // -1
        else
            dibit = 0x03; // -3

        setBit(bits, offset + (2 * i), (dibit & 2) != 0);
        setBit(bits, offset + (2 * i) + 1, (dibit & 1) != 0);

        start = (start + SAMPLES_PER_SYMBOL) % FRAME_SAMPLES;
    }
}

void Demodulator::endOfBurst()
{
    int32_t c = 0;
    int32_t t = 0;
    for (size_t i = 0; i < LEVELS; i++) {
        c += centre[i];
        t += threshold[i];
    }

    const int16_t avgCentre = static_cast<int16_t>(c / (int32_t)LEVELS);
    const int16_t avgThreshold = static_cast<int16_t>(t / (int32_t)LEVELS);

    // First symbol of the burst
    const size_t start = (endPtr + FRAME_SAMPLES - 1
                          - ((BURST_SYMBOLS - 1) * SAMPLES_PER_SYMBOL))
                       % FRAME_SAMPLES;

    // Bursts without a sync keep the timing of the last sync
    if (control != Control::NONE)
        timing = estimateTiming();

    Event ev;
    ev.type = Event::BURST;
    ev.sampleIndex = sampleTotal;
    ev.slot = -1;
    memset(ev.burst, 0, sizeof(ev.burst));

    // From a repeater, the CACH before the burst gives its timeslot
    const bool synced = isLocked || (control != Control::NONE);
    if ((link == Link::REPEATER) && synced) {
        uint8_t cach[CACH_BITS / 8] = {};
        const size_t cachStart =
            (start + FRAME_SAMPLES - (CACH_SYMBOLS * SAMPLES_PER_SYMBOL))
            % FRAME_SAMPLES;
        samplesToBits(cachStart, CACH_SYMBOLS, cach, 0, avgCentre, avgThreshold,
                      timing);
        ev.slot = burstSlot(cach);
    }

    const uint8_t maxLost = (link == Link::REPEATER) ? (2 * MAX_LOST) :
                                                       MAX_LOST;
    switch (control) {
        case Control::DATA:
        case Control::VOICE:
            ev.sync = (control == Control::DATA) ? SyncKind::DATA :
                                                   SyncKind::VOICE;
            isLocked = true;
            lostCount = 0;
            break;

        case Control::NONE:
            if (isLocked == false) {
                haveEnd = false;
                return;
            }

            lostCount++;
            if (lostCount >= maxLost) {
                Event lost = {};
                lost.type = Event::LOST;
                pushEvent(lost);
                unlock();
                return;
            }

            ev.sync = SyncKind::NONE;
            break;
    }

    samplesToBits(start, BURST_SYMBOLS, ev.burst, 0, avgCentre, avgThreshold,
                  timing);
    pushEvent(ev);

    // Next burst: a timeslot later from a repeater, at the same position of
    // the next frame in direct mode
    if (link == Link::REPEATER) {
        syncPtr = (syncPtr + SLOT_SAMPLES) % FRAME_SAMPLES;
        endPtr = (endPtr + SLOT_SAMPLES) % FRAME_SAMPLES;
    }

    maxCorr = 0;
    control = Control::NONE;
}

int8_t Demodulator::burstSlot(const uint8_t *cach)
{
    struct Tact tact;
    getTact(cach, tact);

    int8_t slot = static_cast<int8_t>(tact.slot);
    const int8_t expected = (lastSlot < 0) ? slot :
                                             static_cast<int8_t>(1 - lastSlot);

    // Timeslots alternate: a CACH against the alternation is taken as
    // corrupted, unless two come in a row
    if (slot == expected) {
        slotMismatch = 0;
    } else if (++slotMismatch < 2) {
        slot = expected;
    } else {
        slotMismatch = 0;
    }

    lastSlot = slot;
    return slot;
}

void Demodulator::pushEvent(const Event &ev)
{
    if (eventCount == EVENTS) {
        eventHead = (eventHead + 1) % EVENTS;
        eventCount--;
    }

    events[(eventHead + eventCount) % EVENTS] = ev;
    eventCount++;
}
