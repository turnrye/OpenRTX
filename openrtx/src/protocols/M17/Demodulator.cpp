/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/Demodulator.hpp"
#include "protocols/M17/DSP.hpp"
#include "protocols/M17/Utils.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>

using namespace M17;

/*
 * The LSF syncword, in symbols. The stream syncword is the same inverted:
 * one bipolar synchroniser detects both, as a positive or a negative
 * correlation peak. Not the packet syncword: packets need the LSF, and
 * voice mimics it.
 */
static constexpr int8_t LSF_SYNC_SYMBOLS[SYNCWORD_SYMBOLS] = {
    +3, +3, +3, +3, -3, -3, +3, -3,
};

/*
 * Bytes of soft information per symbol: two uint16_t soft bits.
 */
static constexpr uint8_t SOFT_BYTES = 2 * sizeof(uint16_t);

/*
 * Receive filter: the root raised cosine matched to the transmit pulse.
 */
static float rxFilter(const float *hist)
{
    return Fir<float, rrc_taps_24k.size()>::dot(hist, rrc_taps_24k.data());
}

const struct Modem::modemProfile Demodulator::PROFILE = {
    rxFilter,                      // rxFilter
    nullptr,                       // patterns
    LSF_SYNC_SYMBOLS,              // sync
    24000,                         // sampleRate
    SYMBOL_RATE,                   // symbolRate
    2400,                          // deviation
    12000,                         // ifBandwidth
    33.0f,                         // syncThreshold
    0.0f,                          // trackGain
    0.0f,                          // phaseTurn
    rrc_taps_24k.size(),           // rxTapsLen
    FRAME_SYMBOLS,                 // frameSymbols
    FRAME_SYMBOLS,                 // maxFrameSymbols
    SYNCWORD_SYMBOLS,              // syncSymbols
    4,                             // levels
    SOFT_BYTES,                    // softBytes
    5,                             // lockLoss
    1,                             // slots
    0,                             // equaliserTaps
    0,                             // patternCount
    Modem::Input::DISCRIMINATOR,   // input
    Modem::Detector::SAMPLE_SLICE, // detector
    Modem::Pulse::RRC,             // pulse
    Modem::LineCode::NRZ,          // lineCode
    Modem::DcRemoval::BLOCK,       // dcRemoval
    Modem::Timing::ZERO_CROSSING,  // timing
    Modem::Acquire::VERIFY,        // acquire
    Modem::Equaliser::NONE,        // equaliser
    true,                          // bipolarSync
};

const struct Modem::demod_ops Demodulator::OPS = {
    Demodulator::slice,     // slice
    Demodulator::syncCheck, // syncCheck
    nullptr,                // frameLength
    nullptr,                // unlock
    nullptr,                // reset
    nullptr,                // acquired
    nullptr,                // stream
};

const struct Modem::modemProfile &Demodulator::profile()
{
    return PROFILE;
}

Demodulator::Demodulator() : engine(PROFILE, OPS, this)
{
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
    engine.init();
}

void Demodulator::terminate()
{
    engine.terminate();
}

void Demodulator::startBasebandSampling()
{
    engine.startBasebandSampling();
}

void Demodulator::stopBasebandSampling()
{
    engine.stopBasebandSampling();
}

void Demodulator::reset()
{
    engine.reset();
}

const frame_t &Demodulator::getFrame()
{
    // When a frame is read is not new anymore
    engine.consume();
    return *reinterpret_cast<const frame_t *>(engine.frame());
}

const softFrame_t &Demodulator::getSoftFrame()
{
    // When a frame is read is not new anymore
    engine.consume();
    return *reinterpret_cast<const softFrame_t *>(engine.soft());
}

const uint8_t *Demodulator::getReliability() const
{
    return engine.reliability();
}

bool Demodulator::isLocked()
{
    return engine.isLocked();
}

bool Demodulator::sample(int16_t rawSample, bool invertPhase)
{
    return engine.sample(rawSample, invertPhase);
}

bool Demodulator::update(const bool invertPhase)
{
    return engine.update(invertPhase);
}

uint8_t Demodulator::slice(void *priv, float value,
                           const struct Modem::modemLevels *levels,
                           uint8_t *soft)
{
    (void)priv;

    int16_t sample = static_cast<int16_t>(value);
    int8_t symbol = hardSlice(sample, *levels);
    std::array<uint16_t, 2> bits = softSlice(sample, *levels);
    memcpy(soft, bits.data(), SOFT_BYTES);

    // +3 = 01, +1 = 00, -1 = 10, -3 = 11
    uint8_t sign = (symbol < 0) ? 2 : 0;
    uint8_t outer = ((symbol == +3) || (symbol == -3)) ? 1 : 0;
    return sign | outer;
}

uint8_t Demodulator::syncCheck(void *priv, const uint8_t *frame)
{
    (void)priv;

    uint8_t flags = 0;

    // The signs of the syncword train the levels; one bit error at most
    // keeps the lock.
    if (validSyncSigns(frame))
        flags |= Modem::SYNC_LEVELS;

    if (compareSyncwords(frame, LSF_SYNC_WORD, 1)
        || compareSyncwords(frame, STREAM_SYNC_WORD, 1)
        || compareSyncwords(frame, PACKET_SYNC_WORD, 1))
        flags |= Modem::SYNC_LOCK;

    if (compareSyncwords(frame, EOT_SYNC_WORD, 1))
        flags |= Modem::SYNC_END;

    return flags;
}

int8_t Demodulator::hardSlice(const int16_t sample,
                              const struct Modem::modemLevels &levels)
{
    if (sample > (2 * levels.outerPos) / 3)
        return +3;

    if (sample < (2 * levels.outerNeg) / 3)
        return -3;

    if (sample > 0)
        return +1;

    return -1;
}

std::array<uint16_t, 2>
Demodulator::softSlice(const int16_t sample,
                       const struct Modem::modemLevels &levels)
{
    // Each bit's confidence is measured from its own decision boundary: zero
    // for the sign bit, hardSlice()'s inner/outer threshold on the side of
    // the sample for the outer bit. Both decisions come from hardSlice(), so
    // slicing the soft bits at half scale gives the hard symbol back.
    int8_t symbol = hardSlice(sample, levels);
    int32_t outer;
    int32_t outerThr;

    if (symbol < 0) {
        outer = -levels.outerNeg;
        outerThr = (2 * levels.outerNeg) / 3;
    } else {
        outer = levels.outerPos;
        outerThr = (2 * levels.outerPos) / 3;
    }

    outer = std::max(outer, int32_t(1));

    // As in libm17, a bit is fully confident one symbol step, a third of the
    // outer level, from its boundary, which keeps FM clicks from outweighing
    // the other bits. Distances are tripled to keep the step exact.
    uint32_t signDist = 3 * std::abs(static_cast<int32_t>(sample));
    uint32_t outerDist = 3 * std::abs(sample - outerThr);
    bool outerSym = (symbol == +3) || (symbol == -3);

    return { softBit(symbol < 0, signDist, outer),
             softBit(outerSym, outerDist, outer) };
}

bool Demodulator::validSyncSigns(const uint8_t *frame)
{
    static constexpr uint8_t SIGNS = 0xAA;
    const uint8_t signs[2] = { static_cast<uint8_t>(frame[0] & SIGNS),
                               static_cast<uint8_t>(frame[1] & SIGNS) };

    for (const syncw_t &sync :
         { LSF_SYNC_WORD, STREAM_SYNC_WORD, PACKET_SYNC_WORD }) {
        syncw_t target = { static_cast<uint8_t>(sync[0] & SIGNS),
                           static_cast<uint8_t>(sync[1] & SIGNS) };
        if (compareSyncwords(signs, target, 1))
            return true;
    }

    return false;
}
