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
#include "core/fir.hpp"
#include "core/utils.h"
#include "protocols/modem/Gmsk.hpp"
#include <climits>

using namespace DStar;

constexpr uint32_t Demodulator::RX_SAMPLE_RATE;
constexpr size_t Demodulator::MAX_FRAMES;
constexpr size_t Demodulator::FIRST_SYNC_FRAMES;
constexpr size_t Demodulator::SYNC_SEARCH;
constexpr size_t Demodulator::SYNC_NOT_FOUND;

/// Bits correlated to pick the sampling phase.
static constexpr size_t PICK_BITS = 24;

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

/// The patterns the engine looks for, the first first: the frame sync before
/// a header, the data sync of a transmission going on.
static constexpr size_t PATTERN_HEADER = 0;
static constexpr struct Modem::syncPattern PATTERNS[] = {
    { FRAME_SYNC_PATTERN, FRAME_SYNC_MATCH, FRAME_SYNC_ERRORS },
    { DATA_SYNC_PATTERN, DATA_SYNC_BITS, DATA_SYNC_ACQUIRE_ERRORS },
};

static_assert(PICK_BITS <= DATA_SYNC_BITS, "A pattern is too short to pick");

/**
 * Receive filter: Gaussian, BT 0.5.
 */
static float rxFilter(const float *hist)
{
    return Fir<float, Modem::GMSK_RX_TAPS_24K.size()>::dot(
        hist, Modem::GMSK_RX_TAPS_24K.data());
}

const struct Modem::modemProfile Demodulator::PROFILE = {
    rxFilter,                       // rxFilter
    PATTERNS,                       // patterns
    nullptr,                        // sync
    RX_SAMPLE_RATE,                 // sampleRate
    SYMBOL_RATE,                    // symbolRate
    1200,                           // deviation
    12000,                          // ifBandwidth
    0.0f,                           // syncThreshold
    TIMING_GAIN,                    // trackGain
    0.0f,                           // phaseTurn
    Modem::GMSK_RX_TAPS_24K.size(), // rxTapsLen
    0,                              // frameSymbols
    FRAME_BITS,                     // maxFrameSymbols
    PICK_BITS,                      // syncSymbols
    2,                              // levels
    0,                              // softBytes
    0,                              // lockLoss
    1,                              // slots
    0,                              // equaliserTaps
    ARRAY_SIZE(PATTERNS),           // patternCount
    Modem::Input::DISCRIMINATOR,    // input
    Modem::Detector::SAMPLE_SLICE,  // detector
    Modem::Pulse::GAUSSIAN,         // pulse
    Modem::LineCode::NRZ,           // lineCode
    Modem::DcRemoval::BLOCK,        // dcRemoval
    Modem::Timing::CROSSING_LOOP,   // timing
    Modem::Acquire::PATTERN,        // acquire
    Modem::Equaliser::NONE,         // equaliser
    false,                          // bipolarSync
};

const struct Modem::demod_ops Demodulator::OPS = {
    nullptr,                  // slice
    nullptr,                  // syncCheck
    nullptr,                  // frameLength
    nullptr,                  // unlock
    Demodulator::resetStream, // reset
    Demodulator::acquired,    // acquired
    Demodulator::bit,         // stream
};

const struct Modem::modemProfile &Demodulator::profile()
{
    return PROFILE;
}

Demodulator::Demodulator() : engine(PROFILE, OPS, this)
{
    resetStream(this);
}

Demodulator::~Demodulator()
{
    terminate();
}

void Demodulator::setSymbolSource(const struct symbol_source_ops &ops,
                                  void *priv)
{
    engine.setSymbolSource(ops, priv);
}

void Demodulator::init()
{
    header = std::unique_ptr<softHeader_t>(new softHeader_t());
    engine.init();
}

void Demodulator::terminate()
{
    engine.terminate();
    header.reset();
}

void Demodulator::startBasebandSampling()
{
    engine.startBasebandSampling();
}

void Demodulator::stopBasebandSampling()
{
    engine.stopBasebandSampling();
}

bool Demodulator::update(const bool invertPhase)
{
    events = 0;
    engine.update(invertPhase);

    return events != 0;
}

bool Demodulator::sample(const int16_t sample, const bool invertPhase)
{
    events = 0;
    engine.sample(sample, invertPhase);

    return events != 0;
}

void Demodulator::resetStream(void *priv)
{
    Demodulator *demod = static_cast<Demodulator *>(priv);

    demod->frame.fill(0);
    demod->historyLow = 0;
    demod->historyHigh = 0;
    demod->bitCount = 0;
    demod->frameNumber = 0;
    demod->lostFrames = 0;
    demod->state = State::HEADER;
    demod->synced = false;
    demod->events = 0;
}

void Demodulator::acquired(void *priv, size_t pattern, uint32_t bits)
{
    Demodulator *demod = static_cast<Demodulator *>(priv);

    demod->bitCount = 0;
    demod->lostFrames = 0;
    demod->synced = false;
    demod->historyLow = bits;
    demod->historyHigh = 0;

    if (pattern == PATTERN_HEADER) {
        demod->state = State::HEADER;
        return;
    }

    // Joined a transmission going on: the frame of the data sync ended
    demod->state = State::DATA;
    demod->emitFrame(0);
    demod->frameNumber = 1;
}

uint8_t Demodulator::bit(void *priv, float value,
                         const struct Modem::modemLevels *levels)
{
    Demodulator *demod = static_cast<Demodulator *>(priv);
    const int16_t sample = static_cast<int16_t>(value);

    if (demod->state == State::DATA)
        return demod->dataBit(sample > 0);

    (*demod->header)[demod->bitCount] = softBit(sample, *levels);
    demod->bitCount += 1;
    if (demod->bitCount < HEADER_CODED_BITS)
        return 0;

    // The first frame carries the data sync
    demod->events |= EVENT_HEADER;
    demod->state = State::DATA;
    demod->bitCount = 0;
    demod->frameNumber = 0;
    return Modem::STREAM_LEVELS;
}

uint8_t Demodulator::dataBit(const bool one)
{
    historyHigh = (historyHigh << 1) | (historyLow >> 63);
    historyLow = (historyLow << 1) | (one ? 1u : 0u);
    bitCount += 1;

    if (bitErrors(historyLow, END_PATTERN, END_BITS) <= END_ERRORS) {
        events |= EVENT_END;
        return Modem::STREAM_UNLOCK;
    }

    // Until a data sync confirms the lock, a header may still start
    if ((synced == false)
        && (bitErrors(historyLow, FRAME_SYNC_PATTERN, FRAME_SYNC_MATCH)
            <= FRAME_SYNC_ERRORS)) {
        state = State::HEADER;
        bitCount = 0;
        return 0;
    }

    // A frame is cut a few bits late, to look for the data sync both sides
    if (bitCount < (FRAME_BITS + SYNC_SEARCH))
        return 0;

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

    const size_t limit = synced ? MAX_FRAMES : FIRST_SYNC_FRAMES;
    if (lostFrames > limit) {
        events |= EVENT_LOSS;
        return Modem::STREAM_LEVELS | Modem::STREAM_UNLOCK;
    }

    return Modem::STREAM_LEVELS;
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

    events |= EVENT_FRAME;
}

uint8_t Demodulator::softBit(const int16_t sample,
                             const struct Modem::modemLevels &levels)
{
    const int32_t span = (levels.outerPos - levels.outerNeg) / 2;
    if (span <= 0)
        return (sample > 0) ? UINT8_MAX : 0;

    int32_t soft = 128 + ((static_cast<int32_t>(sample) * 127) / span);
    if (soft > UINT8_MAX)
        soft = UINT8_MAX;
    if (soft < 0)
        soft = 0;

    return static_cast<uint8_t>(soft);
}
