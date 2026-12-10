/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The structure (sync detectors with a bit error limit, a narrow window for
 * the data sync while locked, the lock counted in frames) follows MMDVM's
 * DStarRX.cpp (GPL-2.0-or-later, Jonathan Naylor G4KLX); the code is new.
 */

#include "protocols/DSTAR/Demodulator.hpp"
#include "core/utils.h"
#include "protocols/modem/Gmsk.hpp"
#include <climits>

using namespace DStar;

constexpr uint32_t Demodulator::RX_SAMPLE_RATE;
constexpr size_t Demodulator::MAX_FRAMES;
constexpr size_t Demodulator::FIRST_SYNC_FRAMES;
constexpr size_t Demodulator::SYNC_SEARCH;
constexpr size_t Demodulator::SYNC_NOT_FOUND;

/// Samples the filters settle for after a reset: 20 ms.
static constexpr uint32_t INIT_SAMPLES = Demodulator::RX_SAMPLE_RATE / 50;

/// Bits of bit sync matched before the frame sync.
static constexpr size_t FRAME_SYNC_LEAD = 17;

/// Bits matched to find the frame sync: bit sync then frame sync.
static constexpr size_t FRAME_SYNC_MATCH = FRAME_SYNC_LEAD + FRAME_SYNC_BITS;

/// Bits of the data sync.
static constexpr size_t DATA_SYNC_BITS = DATA_SIZE * 8;

/// Bits of the end pattern.
static constexpr size_t END_BITS = END_SYNC.size() * 8;

/// Bit errors allowed in each pattern, as MMDVM allows (unlocked, the data
/// sync with one error less: a false one costs a superframe of lock).
static constexpr uint8_t FRAME_SYNC_ERRORS = 2;
static constexpr uint8_t DATA_SYNC_ERRORS = 2;
static constexpr uint8_t DATA_SYNC_ACQUIRE_ERRORS = 1;
static constexpr uint8_t END_ERRORS = 1;

/// Gain of the mean zero crossing error.
static constexpr float TIMING_GAIN = 0.05f;

/// Mean zero crossing error that moves the sampling by a sample. Above half
/// a sample, so that a steady error of half a sample does not dither.
static constexpr float TIMING_STEP = 0.6f;

/// Zero crossings further than this from the middle between two bits are
/// noise, in samples.
static constexpr float CROSSING_WINDOW = 2.0f;

/// Bit sync, to take the bits before the frame sync from.
static constexpr std::array<uint8_t, 4> BIT_SYNC = {
    PREAMBLE_BYTE,
    PREAMBLE_BYTE,
    PREAMBLE_BYTE,
    PREAMBLE_BYTE,
};

/**
 * Get bits of a byte array as they come off the air into a shift register:
 * the last one in bit 0.
 *
 * @param bytes: bits, the first in the least significant bit of byte 0.
 * @param first: first bit.
 * @param count: number of bits, up to 64.
 * @return the register.
 */
template <size_t N>
static constexpr uint64_t airBits(const std::array<uint8_t, N> &bytes,
                                  const size_t first, const size_t count)
{
    uint64_t bits = 0;

    for (size_t i = first; i < (first + count); i++)
        bits = (bits << 1) | ((bytes[i / 8] >> (i % 8)) & 1u);

    return bits;
}

/// The patterns as they show in a bit register.
static constexpr uint64_t FRAME_SYNC_PATTERN =
    (airBits(BIT_SYNC, (BIT_SYNC.size() * 8) - FRAME_SYNC_LEAD, FRAME_SYNC_LEAD)
     << FRAME_SYNC_BITS)
    | airBits(FRAME_SYNC, 0, FRAME_SYNC_BITS);
static constexpr uint64_t DATA_SYNC_PATTERN = airBits(DATA_SYNC, 0,
                                                      DATA_SYNC_BITS);
static constexpr uint64_t END_PATTERN = airBits(END_SYNC, 0, END_BITS);

static_assert(FRAME_SYNC_PATTERN == 0x55557650, "Wrong frame sync");
static_assert(DATA_SYNC_PATTERN == 0xAAB468, "Wrong data sync");
static_assert(END_PATTERN == 0xAAAAAAAA135E, "Wrong end pattern");

/**
 * Count the bits of a register that differ from a pattern.
 *
 * @param bits: register.
 * @param pattern: pattern.
 * @param length: bits of the pattern.
 * @return the number of bit errors.
 */
static uint8_t bitErrors(const uint64_t bits, const uint64_t pattern,
                         const size_t length)
{
    const uint64_t mask = (length >= 64) ? UINT64_MAX :
                                           ((UINT64_C(1) << length) - 1);

    return static_cast<uint8_t>(__builtin_popcountll((bits ^ pattern) & mask));
}

/**
 * Turn the last bits of a pattern into symbols, the first one first.
 *
 * @param pattern: pattern.
 * @param out: its last out.size() bits as +1 and -1.
 */
template <size_t N>
static void symbolsOf(const uint64_t pattern, std::array<int8_t, N> &out)
{
    for (size_t i = 0; i < N; i++)
        out[i] = (((pattern >> (N - 1 - i)) & 1u) != 0) ? +1 : -1;
}

Demodulator::Demodulator() : filter(Modem::GMSK_RX_TAPS_24K)
{
    symbolsOf(FRAME_SYNC_PATTERN, frameSyncSymbols);
    symbolsOf(DATA_SYNC_PATTERN, dataSyncSymbols);
    pickSymbols = &frameSyncSymbols;
    correlator.init(corrStorage.data(), PICK_BITS, SAMPLES_PER_SYMBOL);
    reset();
}

Demodulator::~Demodulator()
{
    terminate();
}

void Demodulator::init()
{
    header = std::unique_ptr<softHeader_t>(new softHeader_t());
    input.init(BLOCK_SAMPLES);
    reset();
}

void Demodulator::terminate()
{
    input.terminate();
    header.reset();
}

void Demodulator::startBasebandSampling()
{
    input.start(RX_SAMPLE_RATE);
    reset();
}

void Demodulator::stopBasebandSampling()
{
    input.stop();
}

bool Demodulator::update(const bool invertPhase)
{
    newHeader = false;
    newFrame = false;
    newEnd = false;
    newLoss = false;

    // No data with the audio path closed
    dataBlock_t baseband = input.read();
    if (baseband.data == NULL)
        return false;

    for (size_t i = 0; i < baseband.len; i++)
        process(filterSample(baseband.data[i], invertPhase));

    return newHeader || newFrame || newEnd || newLoss;
}

bool Demodulator::sample(const int16_t sample, const bool invertPhase)
{
    newHeader = false;
    newFrame = false;
    newEnd = false;
    newLoss = false;

    process(filterSample(sample, invertPhase));

    return newHeader || newFrame || newEnd || newLoss;
}

void Demodulator::reset()
{
    dsp_resetState(dcBlock);
    filter.reset();
    correlator.reset();
    phaseBits.fill(0);
    frame.fill(0);
    historyLow = 0;
    historyHigh = 0;
    sampleCount = 0;
    bestSample = 0;
    bestCorr = 0;
    timingError = 0.0f;
    bitCount = 0;
    lastSample = 0;
    phase = 0;
    countdown = 0;
    sinceBit = 0;
    triggerPhase = 0;
    frameNumber = 0;
    lostFrames = 0;
    state = State::INIT;
    target = State::HEADER;
    synced = false;
    newHeader = false;
    newFrame = false;
    newEnd = false;
    newLoss = false;
}

int16_t Demodulator::filterSample(const int16_t sample, const bool invertPhase)
{
    const int16_t clean = dsp_dcBlockFilter(&dcBlock, sample);
    float filtered = filter(static_cast<float>(clean));

    if (invertPhase)
        filtered = 0.0f - filtered;

    if (filtered > INT16_MAX)
        filtered = INT16_MAX;
    if (filtered < INT16_MIN)
        filtered = INT16_MIN;

    return static_cast<int16_t>(filtered);
}

void Demodulator::process(const int16_t sample)
{
    correlator.sample(sample);

    switch (state) {
        case State::INIT:
            if (sampleCount >= INIT_SAMPLES)
                state = State::UNLOCKED;
            break;

        case State::UNLOCKED:
            unlockedState(sample);
            break;

        case State::PICK_PHASE:
            pickPhaseState();
            break;

        case State::HEADER:
        case State::DATA:
            lockedState(sample);
            break;
    }

    lastSample = sample;
    sampleCount += 1;
    phase = (phase + 1) % SAMPLES_PER_SYMBOL;
}

void Demodulator::unlock()
{
    state = State::UNLOCKED;
    phaseBits.fill(0);
}

void Demodulator::unlockedState(const int16_t sample)
{
    uint32_t &bits = phaseBits[phase];
    bits = (bits << 1) | ((sample > 0) ? 1u : 0u);

    if (bitErrors(bits, FRAME_SYNC_PATTERN, FRAME_SYNC_MATCH)
        <= FRAME_SYNC_ERRORS) {
        target = State::HEADER;
        pickSymbols = &frameSyncSymbols;
    } else if (bitErrors(bits, DATA_SYNC_PATTERN, DATA_SYNC_BITS)
               <= DATA_SYNC_ACQUIRE_ERRORS) {
        target = State::DATA;
        pickSymbols = &dataSyncSymbols;
    } else {
        return;
    }

    triggerPhase = phase;
    countdown = SAMPLES_PER_SYMBOL;
    bestCorr = INT32_MIN;
    state = State::PICK_PHASE;
    pickPhaseState();
}

void Demodulator::pickPhaseState()
{
    const int32_t corr = correlator.convolve(pickSymbols->data());
    if (corr > bestCorr) {
        bestCorr = corr;
        bestSample = sampleCount;
    }

    countdown -= 1;
    if (countdown > 0)
        return;

    // The next bit comes a bit after the best phase
    devEstimator.init(correlator.maxDeviation(bestSample % SAMPLES_PER_SYMBOL));
    countdown =
        static_cast<uint8_t>(bestSample + SAMPLES_PER_SYMBOL - sampleCount);
    sinceBit = static_cast<uint8_t>(sampleCount - bestSample);
    timingError = 0.0f;
    bitCount = 0;
    lostFrames = 0;
    synced = false;
    historyLow = phaseBits[triggerPhase];
    historyHigh = 0;

    if (target == State::HEADER) {
        state = State::HEADER;
        return;
    }

    // Joined a transmission going on: the frame of the data sync ended
    state = State::DATA;
    emitFrame(0);
    frameNumber = 1;
}

void Demodulator::lockedState(const int16_t sample)
{
    sinceBit += 1;
    trackTiming(sample);

    countdown -= 1;
    if (countdown > 0)
        return;

    countdown = SAMPLES_PER_SYMBOL;
    sinceBit = 0;
    bit(sample);
}

void Demodulator::trackTiming(const int16_t sample)
{
    if ((lastSample > 0) == (sample > 0))
        return;

    // Where the crossing falls, in samples after the last bit
    const float before = static_cast<float>(lastSample);
    const float after = static_cast<float>(sample);
    const float crossing = static_cast<float>(sinceBit - 1)
                         + (before / (before - after));
    const float error = crossing - (SAMPLES_PER_SYMBOL / 2.0f);

    if ((error >= CROSSING_WINDOW) || (error <= -CROSSING_WINDOW))
        return;

    timingError += TIMING_GAIN * (error - timingError);

    // Late crossings: the bits are later than the sampling
    if (timingError > TIMING_STEP) {
        countdown += 1;
        timingError -= 1.0f;
    } else if ((timingError < -TIMING_STEP) && (countdown > 1)) {
        countdown -= 1;
        timingError += 1.0f;
    }
}

void Demodulator::bit(const int16_t sample)
{
    devEstimator.sample(sample);

    if (state == State::DATA) {
        dataBit(sample > 0);
        return;
    }

    (*header)[bitCount] = softBit(sample);
    bitCount += 1;
    if (bitCount < HEADER_CODED_BITS)
        return;

    // The first frame carries the data sync
    newHeader = true;
    state = State::DATA;
    bitCount = 0;
    frameNumber = 0;
    devEstimator.update();
}

void Demodulator::dataBit(const bool one)
{
    historyHigh = (historyHigh << 1) | (historyLow >> 63);
    historyLow = (historyLow << 1) | (one ? 1u : 0u);
    bitCount += 1;

    if (bitErrors(historyLow, END_PATTERN, END_BITS) <= END_ERRORS) {
        newEnd = true;
        unlock();
        return;
    }

    // Until a data sync confirms the lock, a header may still start
    if ((synced == false)
        && (bitErrors(historyLow, FRAME_SYNC_PATTERN, FRAME_SYNC_MATCH)
            <= FRAME_SYNC_ERRORS)) {
        state = State::HEADER;
        bitCount = 0;
        return;
    }

    // A frame is cut a few bits late, to look for the data sync both sides
    if (bitCount < (FRAME_BITS + SYNC_SEARCH))
        return;

    size_t age = SYNC_SEARCH;
    lostFrames += 1;
    if (frameNumber == 0) {
        const size_t found = findDataSync();
        if (found != SYNC_NOT_FOUND) {
            age = found;
            lostFrames = 0;
            synced = true;
        }
    }

    emitFrame(age);
    bitCount = static_cast<uint16_t>(age);
    frameNumber = (frameNumber + 1) % SUPERFRAME_FRAMES;
    devEstimator.update();

    const size_t limit = synced ? MAX_FRAMES : FIRST_SYNC_FRAMES;
    if (lostFrames > limit) {
        newLoss = true;
        unlock();
    }
}

size_t Demodulator::findDataSync() const
{
    // Nearest the expected place first, so that it wins a tie
    static constexpr size_t ORDER[] = { 2, 1, 3, 0, 4 };
    static_assert(ARRAY_SIZE(ORDER) == ((2 * SYNC_SEARCH) + 1),
                  "Search order does not cover the window");

    size_t best = SYNC_NOT_FOUND;
    uint8_t bestErrors = DATA_SYNC_ERRORS + 1;

    for (const size_t age : ORDER) {
        const uint8_t errors = bitErrors(historyLow >> age, DATA_SYNC_PATTERN,
                                         DATA_SYNC_BITS);
        if (errors < bestErrors) {
            best = age;
            bestErrors = errors;
        }
    }

    return best;
}

void Demodulator::emitFrame(const size_t age)
{
    frame.fill(0x00);

    for (size_t i = 0; i < FRAME_BITS; i++) {
        const size_t bitAge = age + FRAME_BITS - 1 - i;
        const uint64_t word = (bitAge < 64) ? (historyLow >> bitAge) :
                                              (historyHigh >> (bitAge - 64));
        if ((word & 1u) != 0)
            frame[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
    }

    newFrame = true;
}

uint8_t Demodulator::softBit(const int16_t sample)
{
    const auto outer = devEstimator.outerDeviation();
    const int32_t span = (outer.first - outer.second) / 2;
    if (span <= 0)
        return (sample > 0) ? UINT8_MAX : 0;

    int32_t soft = 128 + ((static_cast<int32_t>(sample) * 127) / span);
    if (soft > UINT8_MAX)
        soft = UINT8_MAX;
    if (soft < 0)
        soft = 0;

    return static_cast<uint8_t>(soft);
}
