/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/Demodulator.hpp"
#include "hwconfig.h"
#include "protocols/modem/GardnerTed.hpp"
#include "protocols/modem/Interpolation.hpp"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace Modem;

/*
 * Acquire::PATTERN, with the Timing::CROSSING_LOOP and demod_ops::stream()
 * that go with it, is built on a target that has a mode using it, which
 * defines CONFIG_MODEM_PATTERN: the others do not pay the flash for it.
 */
#ifdef CONFIG_MODEM_PATTERN
static constexpr bool PATTERNS = true;
#else
static constexpr bool PATTERNS = false;
#endif

/*
 * The contract of the sequence detector of Equaliser::MLSE likewise, on a
 * target that defines CONFIG_MODEM_MLSE.
 */
#ifdef CONFIG_MODEM_MLSE
static constexpr bool MLSE = true;
#else
static constexpr bool MLSE = false;
#endif

/*
 * A symbol source is told the pulse shape as Pulse, numbered alike.
 */
static_assert(static_cast<uint8_t>(Pulse::RRC) == SYMBOL_PULSE_RRC,
              "Pulse and symbolPulse differ");
static_assert(static_cast<uint8_t>(Pulse::RAISED_COSINE)
                  == SYMBOL_PULSE_RAISED_COSINE,
              "Pulse and symbolPulse differ");
static_assert(static_cast<uint8_t>(Pulse::GAUSSIAN) == SYMBOL_PULSE_GAUSSIAN,
              "Pulse and symbolPulse differ");

/*
 * Taking the symbols of a physical layer outside the MCU likewise, on a
 * target that defines CONFIG_MODEM_SYMBOLS.
 */
#ifdef CONFIG_MODEM_SYMBOLS
static constexpr bool SYMBOLS = true;
#else
static constexpr bool SYMBOLS = false;
#endif

static inline bool hasSequence(const struct modemProfile *profile)
{
    return MLSE && (profile->equaliser == Equaliser::MLSE);
}

/*
 * Timing::SYNC_PEAK gathers the syncword correlation at the instants from
 * PEAK_CENTRE samples before the base instant of the last syncword symbol
 * to PEAK_CENTRE after it.
 */
static constexpr int32_t PEAK_CENTRE = 2;

/**
 * Count the bits of a register that differ from a pattern.
 *
 * @param bits: register.
 * @param pattern: pattern.
 * @return the number of bit errors.
 */
static inline uint8_t patternErrors(const uint32_t bits,
                                    const struct syncPattern &pattern)
{
    const uint32_t mask = (pattern.length >= 32) ?
                              UINT32_MAX :
                              ((UINT32_C(1) << pattern.length) - 1);

    return static_cast<uint8_t>(
        __builtin_popcount((bits ^ pattern.bits) & mask));
}

/*
 * The helpers sample() calls for every sample are defined inline: called
 * once each, they would otherwise stay calls, the compiler only folding
 * static functions called once into their caller, and the calls cost as
 * much as the rest of the per-sample work but the filter.
 */

Demodulator::Demodulator(const struct modemProfile &profile,
                         const struct demod_ops &ops, void *priv) :
    profile(&profile), ops(ops), priv(priv), thresholdFilter(sfNum, sfDen),
    source(nullptr), sourcePriv(nullptr), streamFmt(), capacity(0),
    frameBytes(0), samplesPerSymbol(1), symbolChunk(0), symbolHead(0),
    symbolCount(0), syncGate(0), idleMs(0), lastRel(0), symbolFill(0),
    state(State::INIT), newFrame(false), sourceRunning(false)
{
}

Demodulator::~Demodulator()
{
    terminate();
}

inline bool Demodulator::fromSymbols() const
{
    return SYMBOLS && (source != nullptr);
}

inline bool Demodulator::trackLevels() const
{
    return (fromSymbols() == false) || streamFmt.trackLevels;
}

void Demodulator::setSymbolSource(const struct symbol_source_ops &ops,
                                  void *priv)
{
    source = &ops;
    sourcePriv = priv;
}

void Demodulator::init()
{
    const size_t bits = (profile->levels == 4) ? 2 : 1;
    const size_t syncBytes = ((profile->syncSymbols * bits) + 7) / 8;

    // A symbol source gives one value per symbol
    samplesPerSymbol = profile->sampleRate / profile->symbolRate;
    if (fromSymbols())
        samplesPerSymbol = 1;

    dcFast = profile->sampleRate / DC_FAST_RATIO;
    capacity = profile->maxFrameSymbols;
    frameBytes = ((capacity * bits) + 7) / 8;

    demodFrame = std::make_unique<uint8_t[]>(frameBytes);
    readyFrame = std::make_unique<uint8_t[]>(frameBytes);
    demodSoft = std::make_unique<uint8_t[]>(capacity * profile->softBytes);
    readySoft = std::make_unique<uint8_t[]>(capacity * profile->softBytes);
    corrBuf =
        std::make_unique<int16_t[]>(profile->syncSymbols * samplesPerSymbol);
    firHist = std::make_unique<float[]>(2 * profile->rxTapsLen);

    // The syncword bits of both polarities, for the acquisition check.
    for (size_t pol = 0; (profile->sync != nullptr) && (pol < 2); pol++) {
        syncBits[pol] = std::make_unique<uint8_t[]>(syncBytes);
        for (size_t i = 0; i < profile->syncSymbols; i++) {
            int8_t symbol = (pol == 0) ? profile->sync[i] : -profile->sync[i];
            putSymbol(syncBits[pol].get(), i, symbolBits(symbol));
        }
    }

    // The last syncSymbols bits of each pattern, as symbols to correlate.
    const size_t syms = profile->syncSymbols;
    const size_t patterns = PATTERNS ? profile->patternCount : 0;
    patternSymbols = std::make_unique<int8_t[]>(patterns * syms);
    for (size_t p = 0; p < patterns; p++) {
        for (size_t i = 0; i < syms; i++) {
            const uint32_t bit = profile->patterns[p].bits >> (syms - 1 - i);
            patternSymbols[(p * syms) + i] = ((bit & 1u) != 0) ? +1 : -1;
        }
    }

    correlator.init(corrBuf.get(), profile->syncSymbols, samplesPerSymbol);
    synchronizer.init(profile->sync, samplesPerSymbol);
    clockRec.init(samplesPerSymbol);

    if (fromSymbols() == false) {
        // Half a frame per block of samples.
        input.init((profile->maxFrameSymbols * samplesPerSymbol) / 2);
    } else {
        // Half a frame per read, and no baseband buffers
        symbolChunk = std::max<size_t>(profile->maxFrameSymbols / 2, 1);
        symbolBuf = std::make_unique<softSymbol[]>(symbolChunk);
        demodRel = std::make_unique<uint8_t[]>(capacity);
        readyRel = std::make_unique<uint8_t[]>(capacity);
        syncRel = std::make_unique<uint8_t[]>(profile->syncSymbols);
    }

    reset();
}

void Demodulator::terminate()
{
    if (fromSymbols() == false)
        input.terminate();
    else
        stopBasebandSampling();

    symbolBuf.reset();
    demodRel.reset();
    readyRel.reset();
    syncRel.reset();
    demodFrame.reset();
    readyFrame.reset();
    demodSoft.reset();
    readySoft.reset();
    corrBuf.reset();
    firHist.reset();
    syncBits[0].reset();
    syncBits[1].reset();
    patternSymbols.reset();
    capacity = 0;
}

void Demodulator::setSequenceDetector(const struct seqdet_ops &ops, void *ctx)
{
    sequence.init(ops, ctx, profile->symbolRate);
}

void Demodulator::signalOk()
{
    sequence.signalOk();
}

void Demodulator::startBasebandSampling()
{
    if (fromSymbols() == false) {
        input.start(profile->sampleRate);
        reset();
        return;
    }

    streamFmt = streamFormat(*profile);
    sourceRunning = (source->start(sourcePriv, &streamFmt) == 0);

    // Half the correlation of the syncword at the source's outer level
    int32_t peak = 0;
    int32_t top = 1;
    for (size_t i = 0; (profile->sync != nullptr) && (i < profile->syncSymbols);
         i++) {
        peak += std::abs(profile->sync[i]);
        top = std::max<int32_t>(top, std::abs(profile->sync[i]));
    }
    syncGate = (peak * streamFmt.outer) / (2 * top);

    reset();
}

void Demodulator::stopBasebandSampling()
{
    if (fromSymbols() == false) {
        input.stop();
        return;
    }

    if (sourceRunning)
        source->stop(sourcePriv);

    sourceRunning = false;
    symbolCount = 0;
}

struct symbolFormat
Demodulator::streamFormat(const struct modemProfile &profile)
{
    struct symbolFormat format = {};

    format.symbolRate = profile.symbolRate;
    format.deviation = profile.deviation;
    format.frameSymbols = profile.frameSymbols;
    format.levels = profile.levels;
    format.pulse = static_cast<uint8_t>(profile.pulse);

    return format;
}

void Demodulator::reset()
{
    readySymbols = 0;
    sampleCount = 0;
    symbolBase = 0;
    holdoff = profile->sampleRate / HOLDOFF_RATIO;
    dcCount = 0;
    dcEstimate = 0.0f;
    symbolFrac = 0.0f;
    lastSymbol = 0.0f;
    learntFold = 0.0f;
    setFold(0.0f);
    corrThreshold = 0.0f;
    frameIndex = 0;
    firPos = 0;
    samplingPoint = 0;
    missedSyncs = 0;
    pendingSync = 0;
    syncSign = 0;
    bestSample = 0;
    bestCorr = 0;
    crossingError = 0.0f;
    countdown = 0;
    sinceSymbol = 0;
    pattern = 0;
    triggerPhase = 0;
    bestPhase = 0;
    state = State::INIT;
    newFrame = false;
    lastSyncValid = false;
    resetClockRec = false;
    updateSampPoint = false;
    symbolHead = 0;
    symbolCount = 0;
    idleMs = 0;
    lastRel = 0;
    symbolFill = 0;

    // Symbols come timed: no wait for the estimators to settle
    if (fromSymbols())
        holdoff = 0;

    dsp_resetState(dcBlock);
    std::fill(firHist.get(), firHist.get() + (2 * profile->rxTapsLen), 0.0f);
    history.fill(0);
    historyHead = 0;
    peakCorr.fill(0);
    phaseBits.fill(0);
    correlator.reset();
    samplePhase = samplesPerSymbol - 1;
    synchronizer.reset();
    thresholdFilter.reset();
    devEstimator.init({ 0, 0 });
    clockRec.reset();

    if (hasSequence(profile))
        sequence.reset();

    if (ops.reset != nullptr)
        ops.reset(priv);
}

void Demodulator::setProfile(const struct modemProfile &profile)
{
    this->profile = &profile;
    learntFold = 0.0f;
    setFold(0.0f);

    if (isLocked())
        unlock();
}

struct modemLevels Demodulator::levels()
{
    auto dev = devEstimator.outerDeviation();
    struct modemLevels lv;
    lv.outerPos = dev.first;
    lv.outerNeg = dev.second;
    lv.zero = devEstimator.zeroOffset();
    return lv;
}

bool Demodulator::update(const bool invertPhase)
{
    // A physical layer outside the MCU finds the polarity itself, from the
    // syncwords, and hands the symbols the right way round: the phase
    // inversion is the local baseband chain's, and stays with it
    if (fromSymbols())
        return updateSymbols(false);

    // Read samples from the ADC: none with the audio path closed
    dataBlock_t baseband = input.read();
    if (baseband.data == NULL)
        return false;

    for (size_t i = 0; i < baseband.len; i++)
        sample(baseband.data[i], invertPhase);

    return newFrame;
}

bool Demodulator::sample(const int16_t rawSample, const bool invertPhase)
{
    int16_t sample = filter(rawSample, invertPhase);

    correlator.sample(sample);
    samplePhase = (samplePhase + 1 == samplesPerSymbol) ? 0 : samplePhase + 1;

    if (PATTERNS && (profile->acquire == Acquire::PATTERN)) {
        patternSample(sample);
        sampleCount += 1;
        return newFrame;
    }

    timingSample(sample);
    corrThreshold = thresholdFilter(std::abs(sample));

    switch (state) {
        case State::INIT:
            if (holdoff == 0)
                state = State::UNLOCKED;
            else
                holdoff -= 1;
            break;

        case State::UNLOCKED:
            unlockedState();
            break;

        case State::SYNCED:
            syncedState();
            break;

        case State::LOCKED: {
            float value;
            if (symbolInstant(sample, value))
                lockedState(value);
            break;
        }

        case State::SYNC_UPDATE:
            syncUpdateState();
            break;

        case State::PICK:
            break;
    }

    sampleCount += 1;

    return newFrame;
}

bool Demodulator::updateSymbols(const bool invertPhase)
{
    if (symbolCount == 0) {
        int ret = -ENODEV;
        if (sourceRunning)
            ret = source->read(sourcePriv, symbolBuf.get(), symbolChunk,
                               POLL_MS);

        // The lock ends when the source has been quiet for too long
        if (ret <= 0) {
            idleMs += POLL_MS;
            if ((streamFmt.idleMs != 0) && (idleMs >= streamFmt.idleMs)
                && isLocked())
                unlock();

            return newFrame;
        }

        idleMs = 0;
        symbolHead = 0;
        symbolCount = static_cast<size_t>(ret);
    }

    while (symbolCount > 0) {
        struct softSymbol &next = symbolBuf[symbolHead];

        // A break under a lock shows as an update without it, so that the
        // mode sees the lock go before the next one
        if (((next.flags & SYMBOL_BREAK) != 0) && isLocked()) {
            next.flags &= ~SYMBOL_BREAK;
            unlock();
            return newFrame;
        }

        const bool waiting = newFrame;
        symbolHead += 1;
        symbolCount -= 1;
        symbol(next, invertPhase);

        if ((waiting == false) && newFrame)
            break;
    }

    return newFrame;
}

bool Demodulator::symbol(const struct softSymbol &symbol,
                         const bool invertPhase)
{
    if (((symbol.flags & SYMBOL_BREAK) != 0) && isLocked())
        unlock();

    if ((symbol.flags & SYMBOL_EMPTY) != 0)
        return newFrame;

    int32_t inverted = invertPhase ? -symbol.value : symbol.value;
    inverted = std::min<int32_t>(inverted, INT16_MAX);
    const int16_t value = static_cast<int16_t>(inverted);

    correlator.sample(value);
    syncRel[correlator.index()] = symbol.reliability;
    lastRel = symbol.reliability;
    if (symbolFill < profile->syncSymbols)
        symbolFill += 1;

    switch (state) {
        case State::INIT:
        case State::UNLOCKED:
            state = State::UNLOCKED;
            searchSymbol(value);
            break;

        case State::LOCKED:
            if (PATTERNS && (profile->acquire == Acquire::PATTERN))
                streamSymbol(value);
            else
                lockedState(static_cast<float>(value));
            break;

        case State::SYNCED:
        case State::SYNC_UPDATE:
        case State::PICK:
            break;
    }

    // A fixed frame just delivered: its sync decision, at once
    if (state == State::SYNC_UPDATE)
        syncUpdateState();

    sampleCount += 1;

    return newFrame;
}

void Demodulator::searchSymbol(const int16_t value)
{
    if (PATTERNS && (profile->acquire == Acquire::PATTERN)) {
        uint32_t &bits = phaseBits[0];
        bits = (bits << 1) | ((value > 0) ? 1u : 0u);

        for (size_t i = 0; i < profile->patternCount; i++) {
            const struct syncPattern &candidate = profile->patterns[i];
            if (patternErrors(bits, candidate) > candidate.maxErrors)
                continue;

            pattern = static_cast<uint8_t>(i);
            devEstimator.init(acquireLevels(0));
            state = State::LOCKED;
            if (ops.acquired != nullptr)
                ops.acquired(priv, pattern, bits);
            return;
        }

        return;
    }

    if ((profile->sync == nullptr) || (symbolFill < profile->syncSymbols))
        return;

    const int32_t corr = correlator.convolve(profile->sync);
    const int8_t sign = (corr < 0) ? -1 : 1;
    if ((sign < 0) && (profile->bipolarSync == false))
        return;

    if (std::abs(corr) < syncGate)
        return;

    // VERIFY slices the syncword exactly, TRUST takes a few errors
    const size_t allowed = (profile->acquire == Acquire::TRUST) ?
                               (profile->syncSymbols / 8) :
                               0;
    if (syncSymbolErrors(sign) > allowed)
        return;

    acquireSymbols(sign);
}

size_t Demodulator::syncSymbolErrors(const int8_t sign) const
{
    const size_t n = profile->syncSymbols;
    const size_t oldest = (correlator.index() + 1) % n;
    const int32_t outer = streamFmt.outer;
    size_t errors = 0;

    for (size_t i = 0; i < n; i++) {
        const int32_t v = sign * correlator.data()[(oldest + i) % n];

        // An outer symbol past two thirds of the outer level
        int8_t hard = (v > 0) ? 1 : -1;
        if ((profile->levels == 4) && ((3 * std::abs(v)) > (2 * outer)))
            hard *= 3;

        int8_t expected = profile->sync[i];
        if (profile->levels != 4)
            expected = (expected < 0) ? -1 : 1;

        if (hard != expected)
            errors++;
    }

    return errors;
}

void Demodulator::acquireSymbols(const int8_t sign)
{
    const size_t n = profile->syncSymbols;
    const size_t oldest = (correlator.index() + 1) % n;

    if (profile->acquire == Acquire::TRUST) {
        acquireTrusted(0);
        for (size_t i = 0; i < n; i++)
            demodRel[i] = syncRel[(oldest + i) % n];
        return;
    }

    // Slice the syncword out of the correlator, oldest symbol first
    frameIndex = 0;
    memset(demodSoft.get(), 0x00, capacity * profile->softBytes);
    devEstimator.init(acquireLevels(0));
    for (size_t i = 0; i < n; i++) {
        lastRel = syncRel[(oldest + i) % n];
        storeSymbol(correlator.data()[(oldest + i) % n]);
    }

    syncSign = sign;
    verifySync();
}

std::pair<int32_t, int32_t>
Demodulator::acquireLevels(const uint8_t phase) const
{
    if (trackLevels() == false)
        return std::make_pair(static_cast<int32_t>(streamFmt.outer),
                              -static_cast<int32_t>(streamFmt.outer));

    return correlator.maxDeviation(phase);
}

inline void Demodulator::patternSample(const int16_t sample)
{
    switch (state) {
        case State::INIT:
            if (holdoff == 0)
                state = State::UNLOCKED;
            else
                holdoff -= 1;
            break;

        case State::UNLOCKED:
            searchPatterns(sample);
            break;

        case State::PICK:
            pickState();
            break;

        case State::LOCKED:
            if (crossingInstant(sample))
                streamSymbol(sample);
            break;

        case State::SYNCED:
        case State::SYNC_UPDATE:
            break;
    }
}

inline int16_t Demodulator::filter(const int16_t rawSample,
                                   const bool invertPhase)
{
    float elem;

    if (profile->dcRemoval == DcRemoval::BLOCK) {
        elem = static_cast<float>(dsp_dcBlockFilter(&dcBlock, rawSample));
    } else {
        // Immediate convergence on the ADC pedestal, then a slow tracker
        // which does not follow symbol runs.
        if (dcCount < dcFast) {
            dcCount += 1;
            dcEstimate += (rawSample - dcEstimate)
                        / static_cast<float>(dcCount);
        } else {
            dcEstimate += DC_SLOW_ALPHA * (rawSample - dcEstimate);
        }

        elem = static_cast<float>(rawSample) - dcEstimate;
    }

    if (invertPhase)
        elem = 0.0f - elem;

    const size_t taps = profile->rxTapsLen;
    const size_t pos = ((firPos == 0) ? taps : firPos) - 1;
    float *hist = &firHist[pos];
    firPos = pos;
    hist[0] = elem;
    hist[taps] = elem;
    elem = profile->rxFilter(hist);
    elem = detect(elem);

    // The filter output of int16_t samples fits an int32_t: truncate, then
    // saturate, which is a single instruction on Cortex-M.
    int32_t out = static_cast<int32_t>(elem);
    out = std::min<int32_t>(out, INT16_MAX);
    out = std::max<int32_t>(out, INT16_MIN);

    return static_cast<int16_t>(out);
}

inline void Demodulator::timingSample(const int16_t sample)
{
    if (profile->timing == Timing::SYNC_PEAK) {
        // A ring written twice, so that the last HISTORY_SAMPLES samples
        // are in a row from the oldest one, the newest last.
        history[historyHead] = sample;
        history[historyHead + HISTORY_SAMPLES] = sample;
        historyHead = (historyHead + 1) & (HISTORY_SAMPLES - 1);
        return;
    }

    // The clock recovery reset MUST come before sampling.
    if ((samplePhase == 0) && resetClockRec) {
        clockRec.reset();
        resetClockRec = false;
        updateSampPoint = false;
    }

    // Update the sampling point only when "far enough" from the last
    // sampling, to avoid sampling issues when it rolls over.
    int diff = samplingPoint - static_cast<int>(samplePhase);
    if (updateSampPoint
        && (static_cast<size_t>(std::abs(diff)) == samplesPerSymbol / 2)) {
        clockRec.update();
        samplingPoint = clockRec.samplingPoint();
        updateSampPoint = false;
    }

    clockRec.sample(sample, samplePhase);
}

inline bool Demodulator::symbolInstant(const int16_t sample, float &value)
{
    if (profile->timing == Timing::SYNC_PEAK) {
        // While the last syncword symbol comes in, keep the correlations
        // around its base instant for the timing refinement.
        if (frameIndex == (profile->syncSymbols - 1))
            keepPeak();

        if (sampleCount != (symbolBase + PEAK_READ_DELAY))
            return false;

        value = peakSymbol();
        return true;
    }

    if (samplePhase != samplingPoint)
        return false;

    value = sample;
    return true;
}

inline bool Demodulator::crossingInstant(const int16_t sample)
{
    sinceSymbol += 1;
    trackCrossing(sample);

    countdown -= 1;
    if (countdown > 0)
        return false;

    countdown = static_cast<uint8_t>(samplesPerSymbol);
    sinceSymbol = 0;
    return true;
}

void Demodulator::trackCrossing(const int16_t sample)
{
    // The filtered sample before this one is in the correlator
    const size_t last = correlator.index();
    const size_t prev = (last == 0) ? (correlator.size() - 1) : (last - 1);
    const int16_t lastSample = correlator.data()[prev];

    if ((lastSample > 0) == (sample > 0))
        return;

    // Where the crossing falls, in samples after the last symbol
    const float before = static_cast<float>(lastSample);
    const float after = static_cast<float>(sample);
    const float crossing = static_cast<float>(sinceSymbol - 1)
                         + (before / (before - after));
    const float error = crossing - (samplesPerSymbol / 2.0f);

    if ((error >= CROSSING_WINDOW) || (error <= -CROSSING_WINDOW))
        return;

    crossingError += profile->trackGain * (error - crossingError);

    // Late crossings: the symbols are later than the sampling
    if (crossingError > CROSSING_STEP) {
        countdown += 1;
        crossingError -= 1.0f;
    } else if ((crossingError < -CROSSING_STEP) && (countdown > 1)) {
        countdown -= 1;
        crossingError += 1.0f;
    }
}

void Demodulator::keepPeak()
{
    int32_t pos = static_cast<int32_t>(sampleCount - symbolBase) + PEAK_CENTRE;
    if ((pos >= 0) && (pos < static_cast<int32_t>(samplesPerSymbol)))
        peakCorr[pos] = correlator.convolve(profile->sync);
}

float Demodulator::peakSymbol()
{
    const int16_t *window = &history[historyHead];
    float value = cubicInterpolate(&window[CENTRE_WINDOW], symbolFrac);
    symbolBase += samplesPerSymbol;
    return value;
}

void Demodulator::storeSymbol(const float value)
{
    auto dev = devEstimator.outerDeviation();
    struct modemLevels levels;
    levels.outerPos = dev.first;
    levels.outerNeg = dev.second;
    levels.zero = devEstimator.zeroOffset();

    // Past the storage the frame is followed, not stored.
    uint8_t scratch[8];
    const bool stored = (frameIndex < capacity);
    uint8_t *soft = stored ? &demodSoft[frameIndex * profile->softBytes] :
                             scratch;

    uint8_t bits = ops.slice(priv, value, &levels, soft);
    if (stored)
        putSymbol(demodFrame.get(), frameIndex, bits);
    if (stored && (demodRel != nullptr))
        demodRel[frameIndex] = lastRel;

    frameIndex += 1;
}

void Demodulator::reserve(const size_t symbols)
{
    const size_t bits = (profile->levels == 4) ? 2 : 1;
    const size_t bytes = ((symbols * bits) + 7) / 8;
    const size_t softLen = capacity * profile->softBytes;

    auto grow = [](std::unique_ptr<uint8_t[]> &buf, size_t from, size_t to) {
        auto bigger = std::make_unique<uint8_t[]>(to);
        memcpy(bigger.get(), buf.get(), from);
        buf = std::move(bigger);
    };

    grow(demodFrame, frameBytes, bytes);
    grow(readyFrame, frameBytes, bytes);
    grow(demodSoft, softLen, symbols * profile->softBytes);
    grow(readySoft, softLen, symbols * profile->softBytes);
    if (demodRel != nullptr) {
        grow(demodRel, capacity, symbols);
        grow(readyRel, capacity, symbols);
    }

    capacity = symbols;
    frameBytes = bytes;
}

inline void Demodulator::unlockedState()
{
    int32_t threshold =
        static_cast<int32_t>(corrThreshold * profile->syncThreshold);
    int32_t negThreshold = profile->bipolarSync ? -threshold : INT32_MIN;

    int8_t sign = synchronizer.update(correlator, samplePhase, threshold,
                                      negThreshold);
    if (sign == 0)
        return;

    if (profile->acquire == Acquire::TRUST) {
        acquireTrusted(synchronizer.samplingIndex());
        return;
    }

    // Verified on the next sample, from the correlator memory.
    syncSign = sign;
    samplingPoint = synchronizer.samplingIndex();
    state = State::SYNCED;
}

void Demodulator::searchPatterns(const int16_t sample)
{
    uint32_t &bits = phaseBits[samplePhase];
    bits = (bits << 1) | ((sample > 0) ? 1u : 0u);

    for (size_t i = 0; i < profile->patternCount; i++) {
        const struct syncPattern &candidate = profile->patterns[i];
        if (patternErrors(bits, candidate) > candidate.maxErrors)
            continue;

        pattern = static_cast<uint8_t>(i);
        triggerPhase = static_cast<uint8_t>(samplePhase);
        countdown = static_cast<uint8_t>(samplesPerSymbol);
        bestCorr = INT32_MIN;
        state = State::PICK;
        pickState();
        return;
    }
}

void Demodulator::pickState()
{
    const int8_t *symbols = &patternSymbols[pattern * profile->syncSymbols];
    const int32_t corr = correlator.convolve(symbols);
    if (corr > bestCorr) {
        bestCorr = corr;
        bestSample = sampleCount;
        bestPhase = static_cast<uint8_t>(samplePhase);
    }

    countdown -= 1;
    if (countdown > 0)
        return;

    // The next symbol comes a symbol after the best phase
    devEstimator.init(acquireLevels(bestPhase));
    countdown =
        static_cast<uint8_t>(bestSample + samplesPerSymbol - sampleCount);
    sinceSymbol = static_cast<uint8_t>(sampleCount - bestSample);
    crossingError = 0.0f;
    state = State::LOCKED;

    if (ops.acquired != nullptr)
        ops.acquired(priv, pattern, phaseBits[triggerPhase]);
}

void Demodulator::syncedState()
{
    const size_t corrLen = correlator.size();

    frameIndex = 0;
    memset(demodSoft.get(), 0x00, capacity * profile->softBytes);

    // Train the levels on the syncword before slicing it.
    devEstimator.init(acquireLevels(samplingPoint));

    for (size_t i = 0; i < corrLen; i++) {
        size_t pos = (correlator.index() + i) % corrLen;
        if ((pos % samplesPerSymbol) == samplingPoint)
            storeSymbol(correlator.data()[pos]);
    }

    verifySync();
}

void Demodulator::verifySync()
{
    const size_t bits = (profile->levels == 4) ? 2 : 1;

    // The syncword sliced out of the correlator must be exact.
    const uint8_t *expected = syncBits[(syncSign > 0) ? 0 : 1].get();
    bool valid = true;
    for (size_t i = 0; i < (profile->syncSymbols * bits); i++) {
        uint8_t mask = 0x80 >> (i % 8);
        if ((demodFrame[i / 8] & mask) != (expected[i / 8] & mask))
            valid = false;
    }

    lastSyncValid = valid;
    synchronizer.reset();

    if (valid == false) {
        unlock();
        return;
    }

    // Forget the symbol timing gathered before this lock.
    resetClockRec = true;
    missedSyncs = 0;
    state = State::LOCKED;

    // The syncword locked on is the frame's first sync decision.
    if (profile->frameSymbols != 0)
        pendingSync = SYNC_LEVELS | SYNC_LOCK;
    else
        countSync(SYNC_LEVELS | SYNC_LOCK);
}

void Demodulator::acquireTrusted(const size_t phase)
{
    /*
     * The synchroniser reports the phase of the correlation peak, the base
     * instant of the last syncword symbol, which lies within the last few
     * samples: recover its sample count.
     */
    uint32_t peak =
        sampleCount
        - ((sampleCount + samplesPerSymbol - phase) % samplesPerSymbol);

    // Initial symbol levels from the syncword, all outer symbols.
    devEstimator.init(acquireLevels(static_cast<uint8_t>(phase)));
    foldFromLevels(false);

    // The syncword is known: store it, fully reliable, and go on from the
    // symbol after it.
    memset(demodSoft.get(), 0x00, capacity * profile->softBytes);
    for (size_t i = 0; i < profile->syncSymbols; i++)
        putSymbol(demodFrame.get(), i, symbolBits(profile->sync[i]));
    memset(demodSoft.get(), 0xFF, profile->syncSymbols * profile->softBytes);
    frameIndex = profile->syncSymbols;

    if (profile->timing == Timing::SYNC_PEAK) {
        setTiming(static_cast<float>(peak) + synchronizer.fractionalOffset()
                  + static_cast<float>(samplesPerSymbol));
    } else {
        samplingPoint = phase;
        resetClockRec = true;
    }

    lastSyncValid = true;
    missedSyncs = 0;
    synchronizer.reset();
    state = State::LOCKED;

    if (profile->frameSymbols != 0)
        pendingSync = SYNC_LEVELS | SYNC_LOCK;
    else
        countSync(SYNC_LEVELS | SYNC_LOCK);
}

void Demodulator::streamSymbol(const int16_t sample)
{
    devEstimator.sample(sample);

    const struct modemLevels lv = levels();
    const uint8_t flags = ops.stream(priv, sample, &lv);
    if (((flags & STREAM_LEVELS) != 0) && trackLevels())
        devEstimator.update();
    if ((flags & STREAM_UNLOCK) != 0)
        unlock();
}

void Demodulator::lockedState(const float value)
{
    storeSymbol(value);
    devEstimator.sample(static_cast<int16_t>(value));

    // A symbol source has timed the symbols already
    const bool timing = (fromSymbols() == false)
                     && (profile->timing == Timing::SYNC_PEAK);
    if (timing)
        trackTiming(value);

    if (frameIndex == profile->syncSymbols) {
        uint8_t flags = ops.syncCheck(priv, demodFrame.get());
        bool valid = ((flags & SYNC_LEVELS) != 0);

        // Train the levels only between two good syncwords, so dropout
        // noise is left out, and the timing only on a good one, so noise
        // cannot drag the sampling lattice.
        if (valid && lastSyncValid && trackLevels())
            devEstimator.update();
        else
            devEstimator.reinit();

        if (valid && timing)
            refineTiming();

        if (valid)
            foldFromLevels(true);
        else
            setFold(learntFold);

        lastSyncValid = valid;

        // A fixed frame is delivered whatever its syncword: the lock is
        // decided after it. A variable one cannot be delimited without.
        if (profile->frameSymbols != 0) {
            pendingSync = flags;
        } else if (countSync(flags) == false) {
            unlock();
            return;
        }
    }

    if (profile->frameSymbols != 0) {
        if (frameIndex == profile->frameSymbols) {
            std::swap(readyFrame, demodFrame);
            std::swap(readySoft, demodSoft);
            std::swap(readyRel, demodRel);
            readySymbols = frameIndex;
            newFrame = true;
            frameIndex = 0;
            updateSampPoint = (profile->timing == Timing::ZERO_CROSSING);
            state = State::SYNC_UPDATE;
            if (hasSequence(profile))
                countQuiet(readySymbols);
        }

        return;
    }

    struct frameStatus status = ops.frameLength(priv, demodFrame.get(),
                                                demodSoft.get(), frameIndex);
    if (status.abort) {
        unlock();
        return;
    }

    if (status.deliver && (status.symbols > capacity))
        reserve(status.symbols);

    if ((status.symbols == 0) || (frameIndex != status.symbols))
        return;

    if (status.deliver) {
        std::swap(readyFrame, demodFrame);
        std::swap(readySoft, demodSoft);
        std::swap(readyRel, demodRel);
        readySymbols = frameIndex;
        newFrame = true;
    }

    if (hasSequence(profile))
        countQuiet(frameIndex);

    frameIndex = 0;
}

void Demodulator::syncUpdateState()
{
    if (countSync(pendingSync))
        state = State::LOCKED;
    else
        unlock();
}

bool Demodulator::countSync(const uint8_t flags)
{
    // Noise forms one syncword now and then, rarely two in a row: a new
    // lock is lost on its first missed sync, a verified one on the
    // lockLoss-th in a row. The first decision is the acquisition's.
    if ((flags & SYNC_LOCK) != 0)
        missedSyncs = (missedSyncs > 0) ? profile->lockLoss : 1;
    else
        missedSyncs -= 1;

    return (missedSyncs != 0) && ((flags & SYNC_END) == 0);
}

void Demodulator::unlock()
{
    setFold(learntFold);
    frameIndex = 0;
    synchronizer.reset();
    phaseBits.fill(0);
    state = State::UNLOCKED;

    if (hasSequence(profile))
        sequence.unlock();

    if (ops.unlock != nullptr)
        ops.unlock(priv);
}

void Demodulator::countQuiet(const size_t symbols)
{
    if (sequence.elapse(static_cast<uint32_t>(symbols)))
        unlock();
}

inline float Demodulator::detect(const float value) const
{
    if (folding == false)
        return value;

    return value - foldPeriod * roundf(value * foldInverse);
}

void Demodulator::setFold(const float period)
{
    foldPeriod = period;
    folding = (period != 0.0f);
    foldInverse = 0.0f;
    if (period != 0.0f)
        foldInverse = 1.0f / period;
}

void Demodulator::foldFromLevels(const bool verified)
{
    if (profile->detector != Detector::DIFF_PHASE)
        return;

    auto outer = devEstimator.outerDeviation();
    const float level = 0.5f * static_cast<float>(outer.first - outer.second);
    if (level <= 0.0f)
        return;

    setFold(profile->phaseTurn * level);
    if (verified)
        learntFold = foldPeriod;
}

void Demodulator::trackTiming(const float value)
{
    const float previous = lastSymbol;
    lastSymbol = value;

    // refineTiming() owns the timing while the syncword is received
    if ((profile->trackGain == 0.0f)
        || (frameIndex <= (profile->syncSymbols + 1)))
        return;

    /*
     * The symbol centre lies symbolFrac after window[CENTRE_WINDOW + 1];
     * half a symbol earlier, two and a half samples at five samples per
     * symbol, is in the window two or three samples before.
     */
    const int16_t *window = &history[historyHead];
    float middle;
    if (symbolFrac >= 0.5f)
        middle = cubicInterpolate(&window[CENTRE_WINDOW - 2],
                                  symbolFrac - 0.5f);
    else
        middle = cubicInterpolate(&window[CENTRE_WINDOW - 3],
                                  symbolFrac + 0.5f);

    auto outer = devEstimator.outerDeviation();
    const float level = 0.5f * static_cast<float>(outer.first - outer.second);
    const float zero = static_cast<float>(devEstimator.zeroOffset());
    const float error = GardnerTed::error(value, middle, previous, zero, level);

    setTiming(static_cast<float>(symbolBase) + symbolFrac
              + (profile->trackGain * error));
}

void Demodulator::setTiming(const float centre)
{
    float base = floorf(centre);
    symbolBase = static_cast<uint32_t>(base);
    symbolFrac = centre - base;
}

void Demodulator::refineTiming()
{
    /*
     * peakCorr[PEAK_CENTRE] is the correlation at the base instant of the
     * last syncword symbol, its neighbours one sample either side. A whole
     * sample of drift moves the peak to a neighbour: follow it by at most
     * one sample per frame, then refine to a fraction with a parabola.
     */
    int32_t peakIdx = PEAK_CENTRE;
    for (int32_t i = PEAK_CENTRE - 1; i <= PEAK_CENTRE + 1; i++) {
        if (peakCorr[i] > peakCorr[peakIdx])
            peakIdx = i;
    }

    float offset = static_cast<float>(peakIdx - PEAK_CENTRE)
                 + parabolicPeakOffset(peakCorr[peakIdx - 1], peakCorr[peakIdx],
                                       peakCorr[peakIdx + 1]);

    // symbolBase already points at the next symbol's base instant: the
    // offset is the full fractional position relative to it.
    setTiming(static_cast<float>(symbolBase) + offset);
}

void Demodulator::putSymbol(uint8_t *frame, const size_t index,
                            const uint8_t bits)
{
    if (profile->levels != 4) {
        uint8_t mask = 0x80 >> (index % 8);
        frame[index / 8] = (frame[index / 8] & ~mask) | (bits ? mask : 0);
        return;
    }

    // Two bits per symbol, never across a byte boundary.
    size_t shift = 6 - (2 * (index % 4));
    uint8_t mask = 0x03 << shift;
    frame[index / 4] = (frame[index / 4] & ~mask) | ((bits & 0x03) << shift);
}

uint8_t Demodulator::symbolBits(const int8_t symbol) const
{
    // The sign is the first bit, the outer level the second: +3 = 01,
    // +1 = 00, -1 = 10, -3 = 11 (M17, TIA-102 and DMR alike).
    if (profile->levels != 4)
        return (symbol < 0) ? 1 : 0;

    uint8_t sign = (symbol < 0) ? 2 : 0;
    uint8_t outer = ((symbol == 3) || (symbol == -3)) ? 1 : 0;
    return sign | outer;
}

constexpr std::array<float, 3> Demodulator::sfNum;
constexpr std::array<float, 3> Demodulator::sfDen;
