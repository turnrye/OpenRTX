/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/DSP.hpp"
#include "protocols/P25/modem/Utils.hpp"
#include "protocols/modem/Interpolation.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "protocols/P25/PduHeader.hpp"
#include "core/audio_stream.h"
#include "hwconfig.h"
#include <math.h>
#include <cstring>
#include <algorithm>
#include <stdio.h>

using namespace P25;

/*
 * Packet data units stream into a growable byte buffer with the same MSB-
 * first dibit slot layout as the fixed frame.
 */

static inline void pduEnsure(std::vector<uint8_t> &v, size_t slots)
{
    const size_t bytes = (2 * slots + 7) / 8;
    if (v.size() < bytes) {
        size_t n = v.empty() ? 256 : v.size() * 2;
        while (n < bytes)
            n *= 2;
        v.resize(n, 0);
    }
}

static inline void pduWriteSlot(std::vector<uint8_t> &v, size_t slot,
                                uint8_t value)
{
    for (unsigned k = 0; k < 2; k++) {
        const size_t bit = 2 * slot + k;
        const uint8_t mask = 0x80U >> (bit & 7U);
        if (((value >> (1 - k)) & 1U) != 0U)
            v[bit >> 3] |= mask;
        else
            v[bit >> 3] &= static_cast<uint8_t>(~mask);
    }
}

static inline uint8_t rawSlotBit(const uint8_t *bits, size_t bit)
{
    return static_cast<uint8_t>((bits[bit >> 3] >> (7 - (bit & 7))) & 1U);
}

// Dibit value of a raw unit slot: the TIA dibit map matches the symbol
// encoding of Utils.hpp bit for bit (00 = +3 ... 11 = -3).
static inline uint8_t rawSlotValue(const uint8_t *bits, size_t slot)
{
    return static_cast<uint8_t>((rawSlotBit(bits, 2 * slot) << 1)
                                | rawSlotBit(bits, 2 * slot + 1));
}

/*
 * Dibit value per the house frame convention (Utils.hpp setSymbol, which
 * every voice path and the NID walk agree with): +3 -> 01, +1 -> 00,
 * -1 -> 10, -3 -> 11. Beware: the level tests need the sign separately -
 * symbol -1 never equals 1.
 */
static inline uint8_t symbolToValue(const int8_t symbol)
{
    if (symbol > 0)
        return static_cast<uint8_t>((symbol == 3) ? 1 : 0);
    return static_cast<uint8_t>((symbol == -1) ? 2 : 3);
}

Demodulator::Demodulator() :
    modulation(Modulation::C4FM), foldPeriod(0.0f), foldInverse(0.0f),
    learntFoldPeriod(0.0f)
{
}

Demodulator::~Demodulator()
{
    terminate();
}

void Demodulator::init()
{
    correlator.init(corrStorage.data(), SYNCWORD_SYMBOLS, SAMPLES_PER_SYMBOL);
    fsSync.init(FS_SYNC_WORD.data(), SAMPLES_PER_SYMBOL);
    input.init(SAMPLE_BUF_SIZE);
    demodFrame = std::make_unique<frame_t>();
    readyFrame = std::make_unique<frame_t>();
    demodSoft = std::make_unique<soft_t>();
    readySoft = std::make_unique<soft_t>();

    reset();
}

void Demodulator::terminate()
{
    // Stop the baseband sampling and deallocate memory.
    input.terminate();
    demodFrame.reset();
    readyFrame.reset();
    demodSoft.reset();
    readySoft.reset();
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

const frame_t &Demodulator::getFrame()
{
    // When a frame is read is not new anymore
    newFrame = false;
    return *readyFrame;
}

const soft_t &Demodulator::getFrameSoft()
{
    return *readySoft;
}

bool Demodulator::isLocked()
{
    return (demodState == DemodState::LOCKED);
}

int32_t Demodulator::frequencyOffset()
{
    auto dev = devEstimator.outerDeviation();
    const float span = static_cast<float>(dev.first - dev.second) / 2.0f;
    if (span <= 0.0f)
        return 0;

    // The DC is removed ahead of the receive filter: carry it through the
    // filter gain, the sum of its taps.
    float gain = 0.0f;
    for (const float tap : rx_filter_24k)
        gain += tap;

    const float dc = inverted ? -dcEstimate : dcEstimate;
    const float zero = (dc * gain) + devEstimator.zeroOffset();
    return static_cast<int32_t>(lrintf((zero / span) * OUTER_DEVIATION_HZ));
}

bool Demodulator::sample(int16_t rawSample, bool invertPhase)
{
    // Discriminator DC removal, see DC_FAST_SAMPLES.
    if (dcCount < DC_FAST_SAMPLES) {
        dcCount += 1;
        dcEstimate += (rawSample - dcEstimate) / static_cast<float>(dcCount);
    } else {
        dcEstimate += DC_SLOW_ALPHA * (rawSample - dcEstimate);
    }

    float elem = static_cast<float>(rawSample) - dcEstimate;
    inverted = invertPhase;
    if (invertPhase)
        elem = 0.0f - elem;

    // Receive filter: TIA-102 integrate and dump.
    elem = rxf_24k(elem);
    elem = foldPhase(elem);
    if (elem > 32767.0f)
        elem = 32767.0f;
    if (elem < -32768.0f)
        elem = -32768.0f;
    int16_t sample = static_cast<int16_t>(elem);

    std::copy(history.begin() + 1, history.end(), history.begin());
    history.back() = sample;

    correlator.sample(sample);
    corrThreshold = sampleFilter(std::abs(sample));

    switch (demodState) {
        case DemodState::INIT: {
            if (initCount == 0)
                demodState = DemodState::UNLOCKED;
            else
                initCount -= 1;
        } break;

        case DemodState::UNLOCKED:
            unlockedState();
            break;

        case DemodState::LOCKED:
            lockedState();
            break;
    }

    sampleCount += 1;

    return newFrame;
}

bool Demodulator::update(const bool invertPhase)
{
    // Read samples from the ADC: none with the audio path closed
    dataBlock_t baseband = input.read();
    if (baseband.data == NULL)
        return false;

    // Process samples
    for (size_t i = 0; i < baseband.len; i++)
        sample(baseband.data[i], invertPhase);

    return newFrame;
}

void Demodulator::setModulation(const Modulation modulation)
{
    this->modulation = modulation;
    learntFoldPeriod = 0.0f;
    setFoldPeriod(0.0f);

    float gain = C4FM_TIMING_GAIN;
    if (modulation == Modulation::CQPSK)
        gain = CQPSK_TIMING_GAIN;
    timingDetector = Modem::GardnerTed(gain);

    if (demodState == DemodState::LOCKED)
        unlock();
}

float Demodulator::foldPhase(const float value) const
{
    if (foldPeriod == 0.0f)
        return value;

    return value - foldPeriod * roundf(value * foldInverse);
}

void Demodulator::setFoldPeriod(const float period)
{
    foldPeriod = period;
    foldInverse = 0.0f;
    if (period != 0.0f)
        foldInverse = 1.0f / period;
}

void Demodulator::foldFromLevels(const bool verified)
{
    if (modulation != Modulation::CQPSK)
        return;

    auto outer = devEstimator.outerDeviation();
    const float level = 0.5f * static_cast<float>(outer.first - outer.second);
    if (level <= 0.0f)
        return;

    setFoldPeriod(FOLD_TURN * level);
    if (verified)
        learntFoldPeriod = foldPeriod;
}

void Demodulator::quantize(const float sample)
{
    auto outerDeviation = devEstimator.outerDeviation();
    int8_t symbol;

    if (sample > (2.0f * outerDeviation.first) / 3.0f) {
        symbol = +3;
    } else if (sample < (2.0f * outerDeviation.second) / 3.0f) {
        symbol = -3;
    } else if (sample > devEstimator.zeroOffset()) {
        symbol = +1;
    } else {
        symbol = -1;
    }

    if (pduActive) {
        pduEnsure(demodPdu, frameIndex + 1);
        pduWriteSlot(demodPdu, frameIndex, symbolToValue(symbol));
    } else if (frameIndex < FRAME_SYMBOLS) {
        // A trunking unit longer than a frame is followed, not stored.
        setSymbol(*demodFrame, frameIndex, symbol);
    }

    uint8_t msbConf;
    uint8_t lsbConf;
    softDibit(sample, msbConf, lsbConf);
    if (pduActive) {
        // Reliability per captured dibit, feeding the soft Viterbi: the
        // packet blocks are the reason this vector exists, the 4-state
        // trellis has too little free distance for hard slicing alone.
        if (2 * (frameIndex + 1) > demodPduSoft.size())
            demodPduSoft.resize(2 * (frameIndex + 1), 0);
        // softDibit confidences are LLR magnitudes: 0 means NO information,
        // not "certainly wrong". The Viterbi costs expect a probability with
        // neutrality at 127, so fold the margin onto [128, 255]: flipping a
        // boundary sample then costs the same as keeping it, and a confident
        // bit costs everything to flip.
        demodPduSoft[2 * frameIndex] =
            static_cast<uint8_t>((msbConf + 255U + 1U) >> 1);
        demodPduSoft[2 * frameIndex + 1] =
            static_cast<uint8_t>((lsbConf + 255U + 1U) >> 1);
    }
    if ((2 * frameIndex + 1u) < demodSoft->size()) {
        (*demodSoft)[2 * frameIndex] = msbConf;
        (*demodSoft)[2 * frameIndex + 1] = lsbConf;
    }

    frameIndex += 1;
}

void Demodulator::softDibit(const float sample, uint8_t &msb, uint8_t &lsb)
{
    auto outerDeviation = devEstimator.outerDeviation();
    const float zero = static_cast<float>(devEstimator.zeroOffset());
    float du = static_cast<float>(std::max(std::abs(outerDeviation.first),
                                           std::abs(outerDeviation.second)))
             / 3.0f;
    if (du < 1.0f) {
        // Levels not trained yet: everything is equally (un)reliable.
        msb = 255;
        lsb = 255;
        return;
    }

    // First dibit bit: the sign about zeroOffset. Second bit: outer versus
    // inner about the +-2/3 deviation boundaries. Confidence is the margin
    // from the corresponding boundary, saturating at SOFT_FULL deviation
    // units.
    const float mag = std::abs(sample - zero);
    float msbMargin = mag;
    float lsbMargin = std::abs(mag - 2.0f * du);

    auto scale = [du](float margin) {
        float c = margin * 255.0f / (SOFT_FULL * du);
        if (c > 255.0f)
            c = 255.0f;
        return static_cast<uint8_t>(c);
    };
    msb = scale(msbMargin);
    lsb = scale(lsbMargin);
}

void Demodulator::reset()
{
    frameIndex = 0;
    frameSymbols = 0;
    frameDuid = 0;
    frameNac = 0;
    dataBlocks = 0;
    readyBytes = 0;
    readyDuid = 0;
    readyNac = 0;
    pduActive = false;
    pduPending = false;
    unitSkipped = false;
    readyIsPdu = false;
    sampleCount = 0;
    symbolBase = 0;
    symbolFrac = 0.0f;
    missedSyncs = 0;
    lastSyncValid = false;
    corrThreshold = 0.0f;
    newFrame = false;
    dcEstimate = 0.0f;
    dcCount = 0;
    inverted = false;
    demodState = DemodState::INIT;
    initCount = RX_SAMPLE_RATE / 50; // 50ms of init time

    history.fill(0);
    lastSymbol = 0.0f;
    fsCorr.fill(0);
    rxf_24k.reset();
    correlator.reset();
    fsSync.reset();
    sampleFilter.reset();
    devEstimator.init({ 0, 0 });

    // A new reception starts unfolded, see learntFoldPeriod.
    learntFoldPeriod = 0.0f;
    setFoldPeriod(0.0f);
}

void Demodulator::setTiming(const float centre)
{
    float base = floorf(centre);
    symbolBase = static_cast<uint32_t>(base);
    symbolFrac = centre - base;
}

void Demodulator::unlockedState()
{
    int32_t syncThresh = static_cast<int32_t>(corrThreshold * SYNC_THRESHOLD);

    // The P25 frame sync is polarity-rigid: only a positive correlation
    // peak is accepted (hardware polarity inversion is a platform flag).
    // The negative threshold is set to INT32_MIN to disable it.
    if (fsSync.update(correlator, syncThresh, INT32_MIN) == 0)
        return;

    /*
     * The synchronizer reports the phase of the correlation peak, which is
     * the base instant of the last frame sync symbol, and the fractional
     * position of the true peak relative to it. The peak lies within the
     * last few samples: recover its absolute sample count.
     */
    uint32_t phase = fsSync.samplingIndex();
    uint32_t peak =
        sampleCount
        - ((sampleCount + SAMPLES_PER_SYMBOL - phase) % SAMPLES_PER_SYMBOL);

    // Initial symbol levels from the frame sync, all outer symbols.
    devEstimator.init(correlator.maxDeviation(phase));
    foldFromLevels(false);

    // The frame sync is known: store it and start on the first NID symbol.
    // Its bits are perfectly reliable by assumption, like the reference
    // demodulators that acquire on the syncword.
    demodSoft->fill(0);
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        (*demodFrame)[i] = FS_SYNC_BYTES[i];
    for (size_t i = 0; i < 2 * SYNCWORD_SYMBOLS; i++)
        (*demodSoft)[i] = 255;
    frameIndex = SYNCWORD_SYMBOLS;

    setTiming(static_cast<float>(peak) + fsSync.fractionalOffset()
              + static_cast<float>(SAMPLES_PER_SYMBOL));

    // The unit length is known once the NID is decoded.
    frameSymbols = 0;
    missedSyncs = 1;
    lastSyncValid = true;
    fsSync.reset();
    demodState = DemodState::LOCKED;
}

void Demodulator::unlock()
{
    setFoldPeriod(learntFoldPeriod);
    frameIndex = 0;
    frameSymbols = 0;
    dataBlocks = 0;
    pduActive = false;
    pduPending = false;
    unitSkipped = false;
    fsSync.reset();
    demodState = DemodState::UNLOCKED;
}

void Demodulator::lockedState()
{
    /*
     * While the last frame sync symbol is being received, collect the FS
     * correlation at the five instants around its sampling base, for the
     * timing refinement done once the symbol is in.
     */
    if (frameIndex == (SYNCWORD_SYMBOLS - 1)) {
        int32_t pos = static_cast<int32_t>(sampleCount - symbolBase) + 2;
        if ((pos >= 0) && (pos < static_cast<int32_t>(SAMPLES_PER_SYMBOL)))
            fsCorr[pos] = correlator.convolve(FS_SYNC_WORD.data());
    }

    // Symbols are read two samples after their base instant, when the
    // four samples surrounding the fractional centre are available.
    if (sampleCount != (symbolBase + 2))
        return;

    float value = Modem::cubicInterpolate(&history[CENTRE_WINDOW], symbolFrac);
    quantize(value);
    devEstimator.sample(static_cast<int16_t>(value));
    symbolBase += SAMPLES_PER_SYMBOL;
    trackTiming(value);

    if (frameIndex == SYNCWORD_SYMBOLS) {
        bool valid = checkFrameSync(demodFrame->data(), FS_SYNC_BYTES,
                                    FS_MAX_DISTANCE);

        // Update the levels only between two valid syncs, so dropout noise
        // is left out; update the timing only on a valid sync, so noise
        // cannot drag the sampling lattice.
        if (valid && lastSyncValid)
            devEstimator.update();
        else
            devEstimator.reinit();

        if (valid)
            refineTiming();

        if (valid)
            foldFromLevels(true);
        else
            setFoldPeriod(learntFoldPeriod);

        // Noise forms one syncword now and then, rarely two in a row: a new
        // lock is lost on its first missed sync, a verified one on the
        // fifth in a row.
        if (valid)
            missedSyncs = 5;
        else
            missedSyncs -= 1;

        lastSyncValid = valid;

        if (missedSyncs == 0) {
            unlock();
            return;
        }
    }

    /*
     * The NID is in: its DUID gives the length of this unit. A unit whose
     * NID cannot be decoded (or whose DUID is reserved) cannot be
     * delimited, so the lock is dropped and the next frame sync is hunted
     * for afresh.
     */
    if (frameIndex == NID_END_SYMBOLS) {
        uint8_t nid[Nid::BYTES];
        Nid::fromFrame(demodFrame->data(), nid);

        // Reliability of the 64 NID bits, gathered from the dibit soft
        // metrics: frame bits 48 to 113 skipping the status dibit, the
        // same walk Nid::fromFrame() does.
        uint8_t rel[64];
        {
            unsigned n = 0;
            for (unsigned i = 48; i < 114; i++) {
                if ((i == 70) || (i == 71))
                    continue;
                rel[n] = (*demodSoft)[i];
                n += 1;
            }
        }

        uint16_t nac;
        uint8_t duid;
        size_t symbols = 0;
        bool nidValid = Nid::decode(nid, nac, duid, rel);
        if (nidValid) {
            symbols = Nid::frameBytes(duid) * 4;

            // A trunking unit is framed one block at a time, from the
            // first; a packet unit is framed by its header block below.
            if (duid == Nid::DUID_TSDU) {
                dataBlocks = 1;
                symbols = DataUnit::symbols(dataBlocks);
            }
        }

        if (!nidValid || ((symbols == 0) && (duid != Nid::DUID_PDU))) {
            unlock();
            return;
        }

        frameDuid = duid;
        frameNac = nac;

        if (duid == Nid::DUID_PDU) {
            /*
             * The length of a packet unit lives in its header block. Until
             * that block decodes the unit has no end: the stream moves to
             * the PDU buffer and frameSymbols stays 0.
             */
            pduActive = true;
            pduPending = true;
            pduEnsure(demodPdu, NID_END_SYMBOLS);
            for (unsigned i = 0; i < NID_END_SYMBOLS; i++)
                pduWriteSlot(demodPdu, i, rawSlotValue(demodFrame->data(), i));
        } else {
            frameSymbols = symbols;
        }
    }

    /*
     * PDU header block end: BTF says how long the unit is. A header that
     * does not decode leaves the unit undelimited, so the lock drops.
     * Confirmed packets, packets without data and packets too long for the
     * receive buffer are followed to their end, the lock kept, and left
     * out.
     */
    if (pduPending && (frameIndex == PDU_HEADER_END_SYMBOLS)) {
        uint8_t coded[PDU_CODED_BYTES];
        uint8_t softHdr[Trellis::BLOCK_BITS];
        pduCollectBlock(demodPdu.data(), 0, coded);
        pduCollectSoft(demodPduSoft.data(), 0, softHdr);

        uint8_t info[PDU_INFO_BYTES];
        Trellis::decode(coded, softHdr, info);

        PduHeader hdr;
        if (PduHeader::decode(info, hdr) == false) {
            unlock();
            return;
        }

        const size_t blocks = hdr.unitBlocks();
        frameSymbols = static_cast<uint16_t>(4 * pduUnitBytes(blocks));
        pduPending = false;

        if (hdr.confirmed() || (hdr.btf == 0) || (blocks > PDU_MAX_BLOCKS)) {
            pduActive = false;
            unitSkipped = true;
        }
    }

    if ((frameSymbols != 0) && (frameIndex == frameSymbols)) {
        if (dataBlocks != 0) {
            if (frameDataUnit() == false) {
                unlock();
                return;
            }

            // More blocks to come
            if (frameIndex != frameSymbols)
                return;
        }

        // A unit too long to store is left out, the lock kept.
        const bool tooLong = (pduActive == false)
                          && (frameSymbols > FRAME_SYMBOLS);
        if (unitSkipped || tooLong) {
            frameIndex = 0;
            frameSymbols = 0;
            unitSkipped = false;
            return;
        }

        if (pduActive) {
            std::swap(readyPdu, demodPdu);
            std::swap(readyPduSoft, demodPduSoft);
            readyIsPdu = true;
            pduActive = false;
        } else {
            std::swap(readyFrame, demodFrame);
            readyIsPdu = false;
        }
        std::swap(readySoft, demodSoft);
        readyBytes = frameSymbols / 4;
        readyDuid = frameDuid;
        readyNac = frameNac;
        frameIndex = 0;
        frameSymbols = 0;
        newFrame = true;
    }
}

bool Demodulator::frameDataUnit()
{
    uint8_t block[Trellis::DATA_BYTES];
    if (DataUnit::readBlock(demodFrame->data(), dataBlocks - 1, block) == false)
        return false;

    if (DataUnit::lastBlock(block) || (dataBlocks == DataUnit::MAX_TSBK)) {
        dataBlocks = 0;
        return true;
    }

    dataBlocks += 1;
    frameSymbols = DataUnit::symbols(dataBlocks);
    return true;
}

void Demodulator::trackTiming(const float value)
{
    const float previous = lastSymbol;
    lastSymbol = value;

    // refineTiming() owns the timing while the frame sync is received
    if (frameIndex <= (SYNCWORD_SYMBOLS + 1))
        return;

    /*
     * The symbol centre lies symbolFrac after history[CENTRE_WINDOW + 1];
     * half a symbol (two and a half samples) earlier is in the window two
     * or three samples before.
     */
    float middle;
    if (symbolFrac >= 0.5f)
        middle = Modem::cubicInterpolate(&history[CENTRE_WINDOW - 2],
                                         symbolFrac - 0.5f);
    else
        middle = Modem::cubicInterpolate(&history[CENTRE_WINDOW - 3],
                                         symbolFrac + 0.5f);

    auto outer = devEstimator.outerDeviation();
    const float level = 0.5f * static_cast<float>(outer.first - outer.second);
    const float zero = static_cast<float>(devEstimator.zeroOffset());
    const float shift = timingDetector.correction(value, middle, previous, zero,
                                                  level);

    setTiming(static_cast<float>(symbolBase) + symbolFrac + shift);
}

void Demodulator::refineTiming()
{
    /*
     * fsCorr[2] is the correlation at the base instant of the last FS
     * symbol, fsCorr[1] and fsCorr[3] one sample either side. A whole
     * sample of drift moves the peak to a neighbour: follow it by at most
     * one sample per frame, then refine to a fraction with a parabola.
     */
    int32_t peakIdx = 2;
    for (int32_t i = 1; i <= 3; i++) {
        if (fsCorr[i] > fsCorr[peakIdx])
            peakIdx = i;
    }

    float offset = static_cast<float>(peakIdx - 2)
                 + Modem::parabolicPeakOffset(fsCorr[peakIdx - 1],
                                              fsCorr[peakIdx],
                                              fsCorr[peakIdx + 1]);

    // symbolBase already points at the next symbol's integer base: the
    // measured offset is the full fractional position relative to that
    // base, so it replaces the previous estimate rather than adding to it.
    setTiming(static_cast<float>(symbolBase) + offset);
}

constexpr std::array<float, 3> Demodulator::sfNum;
constexpr std::array<float, 3> Demodulator::sfDen;
