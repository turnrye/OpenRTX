/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/DSP.hpp"
#include "protocols/P25/modem/Utils.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "protocols/P25/PduHeader.hpp"
#include <algorithm>
#include <cmath>

using namespace P25;

/*
 * Frame sync detection threshold, in units of the filtered mean |sample|.
 * For equiprobable symbols the mean |sample| is 2/3 of the outer level, so
 * the ideal FS correlation peak (24 outer symbols, weights +-3) is
 * 24 * 3 * 1.5 = 108 times that mean; trigger at half of it. The
 * Hamming-distance check on the next frame sync gates the lock after the
 * trigger.
 */
static constexpr float SYNC_THRESHOLD = 0.5f * 4.5f * SYNCWORD_SYMBOLS;

/*
 * Bytes of soft information per symbol: the msb and lsb confidences.
 */
static constexpr uint8_t SOFT_BYTES = 2;

/*
 * A verified lock is lost on the fifth missed frame sync in a row.
 */
static constexpr uint8_t LOCK_LOSS = 5;

/*
 * Deviation of the outer symbols, in Hz.
 */
static constexpr float OUTER_DEVIATION_HZ = 1800.0f;

/*
 * One turn of carrier phase in units of the outer symbol level: the outer
 * symbols step the phase by +-135 degrees (TIA-102.BAAA-A Table 9-1, page
 * 41), so 360 degrees is 8/3 of the outer level. On an off-air simulcast
 * capture the decode rate plateaus between 2.6 and 2.67 and drops by a
 * sixth at 2.4 or 3.0.
 */
static constexpr float PHASE_TURN = 8.0f / 3.0f;

/*
 * Symbol timing correction, in samples, for a unit Gardner error (the
 * "stochastic gradient clock recovery" of the TIA-102.BAAA-A QPSK
 * demodulator, 9.6, page 44); the sign moves the sampling instant against
 * the error. Simulcast moves the best instant faster than noise does: on
 * the off-air simulcast capture gains from 0.05 to 0.2 all work and 0.15
 * does best, while on C4FM in white noise 0.05 does best and 0.15 costs a
 * quarter more symbol errors near the decoding limit.
 */
static constexpr float C4FM_TIMING_GAIN = -0.05f;
static constexpr float CQPSK_TIMING_GAIN = -0.15f;

/*
 * Receive filter: the integrate and dump response of the P25 receiver.
 */
static float rxFilter(const float *hist)
{
    return Fir<float, rx_filter_24k.size()>::dot(hist, rx_filter_24k.data());
}

const struct Modem::modemProfile Demodulator::PROFILE = {
    rxFilter,                      // rxFilter
    nullptr,                       // patterns
    FS_SYNC_WORD.data(),           // sync
    24000,                         // sampleRate
    SYMBOL_RATE,                   // symbolRate
    1800,                          // deviation
    12000,                         // ifBandwidth
    SYNC_THRESHOLD,                // syncThreshold
    C4FM_TIMING_GAIN,              // trackGain
    0.0f,                          // phaseTurn
    rx_filter_24k.size(),          // rxTapsLen
    0,                             // frameSymbols
    FRAME_SYMBOLS,                 // maxFrameSymbols
    SYNCWORD_SYMBOLS,              // syncSymbols
    4,                             // levels
    SOFT_BYTES,                    // softBytes
    LOCK_LOSS,                     // lockLoss
    1,                             // slots
    0,                             // equaliserTaps
    0,                             // patternCount
    Modem::Input::DISCRIMINATOR,   // input
    Modem::Detector::SAMPLE_SLICE, // detector
    Modem::Pulse::RAISED_COSINE,   // pulse
    Modem::LineCode::NRZ,          // lineCode
    Modem::DcRemoval::TRACK,       // dcRemoval
    Modem::Timing::SYNC_PEAK,      // timing
    Modem::Acquire::TRUST,         // acquire
    Modem::Equaliser::NONE,        // equaliser
    false,                         // bipolarSync
};

/*
 * CQPSK: the discriminator gives the phase change, the integrate and dump
 * filter sums it over the symbol and the fold takes it into one turn.
 */
const struct Modem::modemProfile Demodulator::CQPSK = {
    rxFilter,                    // rxFilter
    nullptr,                     // patterns
    FS_SYNC_WORD.data(),         // sync
    24000,                       // sampleRate
    SYMBOL_RATE,                 // symbolRate
    1800,                        // deviation
    12000,                       // ifBandwidth
    SYNC_THRESHOLD,              // syncThreshold
    CQPSK_TIMING_GAIN,           // trackGain
    PHASE_TURN,                  // phaseTurn
    rx_filter_24k.size(),        // rxTapsLen
    0,                           // frameSymbols
    FRAME_SYMBOLS,               // maxFrameSymbols
    SYNCWORD_SYMBOLS,            // syncSymbols
    4,                           // levels
    SOFT_BYTES,                  // softBytes
    LOCK_LOSS,                   // lockLoss
    1,                           // slots
    0,                           // equaliserTaps
    0,                           // patternCount
    Modem::Input::DISCRIMINATOR, // input
    Modem::Detector::DIFF_PHASE, // detector
    Modem::Pulse::RAISED_COSINE, // pulse
    Modem::LineCode::NRZ,        // lineCode
    Modem::DcRemoval::TRACK,     // dcRemoval
    Modem::Timing::SYNC_PEAK,    // timing
    Modem::Acquire::TRUST,       // acquire
    Modem::Equaliser::NONE,      // equaliser
    false,                       // bipolarSync
};

const struct Modem::demod_ops Demodulator::OPS = {
    Demodulator::slice,       // slice
    Demodulator::syncCheck,   // syncCheck
    Demodulator::frameLength, // frameLength
    Demodulator::unlock,      // unlock
    Demodulator::resetUnits,  // reset
    nullptr,                  // acquired
    nullptr,                  // stream
};

const struct Modem::modemProfile &Demodulator::profile()
{
    return PROFILE;
}

Demodulator::Demodulator() : engine(PROFILE, OPS, this)
{
    resetUnits(this);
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

const soft_t &Demodulator::getFrameSoft()
{
    return *reinterpret_cast<const soft_t *>(engine.soft());
}

bool Demodulator::isLocked()
{
    return engine.isLocked();
}

int32_t Demodulator::frequencyOffset()
{
    const struct Modem::modemLevels levels = engine.levels();
    const float span = static_cast<float>(levels.outerPos - levels.outerNeg)
                     / 2.0f;
    if (span <= 0.0f)
        return 0;

    // The DC is removed ahead of the receive filter: carry it through the
    // filter gain, the sum of its taps.
    float gain = 0.0f;
    for (const float tap : rx_filter_24k)
        gain += tap;

    const float dc = inverted ? -engine.dcOffset() : engine.dcOffset();
    const float zero = (dc * gain) + levels.zero;
    return static_cast<int32_t>(lrintf((zero / span) * OUTER_DEVIATION_HZ));
}

void Demodulator::setModulation(const Modulation modulation)
{
    if (modulation == Modulation::CQPSK)
        engine.setProfile(CQPSK);
    else
        engine.setProfile(PROFILE);
}

bool Demodulator::sample(int16_t rawSample, bool invertPhase)
{
    inverted = invertPhase;
    return engine.sample(rawSample, invertPhase);
}

bool Demodulator::update(const bool invertPhase)
{
    inverted = invertPhase;
    return engine.update(invertPhase);
}

uint8_t Demodulator::slice(void *priv, float value,
                           const struct Modem::modemLevels *levels,
                           uint8_t *soft)
{
    (void)priv;

    softDibit(value, *levels, soft[0], soft[1]);

    // TIA dibit map: +3 = 01, +1 = 00, -1 = 10, -3 = 11.
    if (value > (2.0f * levels->outerPos) / 3.0f)
        return 0x01;

    if (value < (2.0f * levels->outerNeg) / 3.0f)
        return 0x03;

    if (value > levels->zero)
        return 0x00;

    return 0x02;
}

uint8_t Demodulator::syncCheck(void *priv, const uint8_t *frame)
{
    (void)priv;

    if (checkFrameSync(frame, FS_SYNC_BYTES, FS_MAX_DISTANCE))
        return Modem::SYNC_LEVELS | Modem::SYNC_LOCK;

    return 0;
}

struct Modem::frameStatus Demodulator::frameLength(void *priv,
                                                   const uint8_t *frame,
                                                   const uint8_t *soft,
                                                   size_t symbols)
{
    Demodulator *demod = static_cast<Demodulator *>(priv);
    struct Modem::frameStatus status = { 0, true, false };

    /*
     * The NID is in: its DUID gives the length of this unit. A unit whose
     * NID cannot be decoded (or whose DUID is reserved) cannot be
     * delimited, so the lock is dropped and the next frame sync is hunted
     * for afresh.
     */
    if (symbols == NID_END_SYMBOLS) {
        if (demod->readNid(frame, soft) == false) {
            status.abort = true;
            return status;
        }
    }

    if (demod->pduPending && (symbols == PDU_HEADER_END_SYMBOLS)) {
        if (demod->readPduHeader(frame, soft) == false) {
            status.abort = true;
            return status;
        }
    }

    const bool end = (demod->frameSymbols != 0)
                  && (symbols == demod->frameSymbols);

    if (end && (demod->dataBlocks != 0)) {
        if (demod->frameDataUnit(frame) == false) {
            status.abort = true;
            return status;
        }
    }

    // A unit too long to store is left out, the lock kept.
    const bool tooLong = (demod->pduActive == false)
                      && (demod->frameSymbols > FRAME_SYMBOLS);

    status.symbols = demod->frameSymbols;
    status.deliver = (demod->unitSkipped == false) && (tooLong == false);

    // The unit is complete, unless its last block called for another.
    if (symbols != demod->frameSymbols)
        return status;

    if (status.deliver) {
        demod->readyBytes = demod->frameSymbols / 4;
        demod->readyDuid = demod->frameDuid;
        demod->readyNac = demod->frameNac;
        demod->readyIsPdu = demod->pduActive;
    }

    demod->frameSymbols = 0;
    demod->pduActive = false;
    demod->unitSkipped = false;
    return status;
}

void Demodulator::unlock(void *priv)
{
    static_cast<Demodulator *>(priv)->clearUnit();
}

void Demodulator::resetUnits(void *priv)
{
    Demodulator *demod = static_cast<Demodulator *>(priv);

    demod->clearUnit();
    demod->inverted = false;
    demod->frameDuid = 0;
    demod->frameNac = 0;
    demod->readyBytes = 0;
    demod->readyDuid = 0;
    demod->readyNac = 0;
    demod->readyIsPdu = false;
}

void Demodulator::softDibit(const float sample,
                            const struct Modem::modemLevels &levels,
                            uint8_t &msb, uint8_t &lsb)
{
    const float zero = static_cast<float>(levels.zero);
    float du = static_cast<float>(std::max(std::abs(levels.outerPos),
                                           std::abs(levels.outerNeg)))
             / 3.0f;
    if (du < 1.0f) {
        // Levels not trained yet: everything is equally (un)reliable.
        msb = 255;
        lsb = 255;
        return;
    }

    // First dibit bit: the sign about the zero offset. Second bit: outer
    // versus inner about the +-2/3 deviation boundaries. Confidence is the
    // margin from the corresponding boundary, saturating at SOFT_FULL
    // deviation units.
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

bool Demodulator::readNid(const uint8_t *frame, const uint8_t *soft)
{
    uint8_t nid[Nid::BYTES];
    Nid::fromFrame(frame, nid);

    // Reliability of the 64 NID bits, gathered from the dibit soft
    // metrics: frame bits 48 to 113 skipping the status dibit, the same
    // walk Nid::fromFrame() does.
    uint8_t rel[64];
    size_t n = 0;
    for (size_t i = 48; i < 114; i++) {
        if ((i == 70) || (i == 71))
            continue;
        rel[n] = soft[i];
        n += 1;
    }

    uint16_t nac;
    uint8_t duid;
    if (Nid::decode(nid, nac, duid, rel) == false)
        return false;

    size_t symbols = Nid::frameBytes(duid) * 4;

    // A trunking unit is framed one block at a time, from the first; a
    // packet unit is framed by its header block.
    if (duid == Nid::DUID_TSDU) {
        dataBlocks = 1;
        symbols = DataUnit::symbols(dataBlocks);
    }

    if ((symbols == 0) && (duid != Nid::DUID_PDU))
        return false;

    frameDuid = duid;
    frameNac = nac;

    // The length of a packet unit lives in its header block: until that
    // block decodes the unit has no end, and frameSymbols stays 0.
    if (duid == Nid::DUID_PDU) {
        pduActive = true;
        pduPending = true;
    } else {
        frameSymbols = symbols;
    }

    return true;
}

bool Demodulator::readPduHeader(const uint8_t *frame, const uint8_t *soft)
{
    /*
     * BTF says how long the unit is. A header that does not decode leaves
     * the unit undelimited, so the lock drops. Confirmed packets, packets
     * without data and packets too long for the receive buffer are
     * followed to their end, the lock kept, and left out.
     */
    uint8_t coded[PDU_CODED_BYTES];
    uint8_t softHdr[Trellis::BLOCK_BITS];
    pduCollectBlock(frame, 0, coded);
    pduCollectSoft(soft, 0, softHdr);

    uint8_t info[PDU_INFO_BYTES];
    Trellis::decode(coded, softHdr, info);

    PduHeader hdr;
    if (PduHeader::decode(info, hdr) == false)
        return false;

    const size_t blocks = hdr.unitBlocks();
    frameSymbols = static_cast<uint16_t>(4 * pduUnitBytes(blocks));
    pduPending = false;

    if (hdr.confirmed() || (hdr.btf == 0) || (blocks > PDU_MAX_BLOCKS)) {
        pduActive = false;
        unitSkipped = true;
    }

    return true;
}

bool Demodulator::frameDataUnit(const uint8_t *frame)
{
    uint8_t block[Trellis::DATA_BYTES];
    if (DataUnit::readBlock(frame, dataBlocks - 1, block) == false)
        return false;

    if (DataUnit::lastBlock(block) || (dataBlocks == DataUnit::MAX_TSBK)) {
        dataBlocks = 0;
        return true;
    }

    dataBlocks += 1;
    frameSymbols = DataUnit::symbols(dataBlocks);
    return true;
}

void Demodulator::clearUnit()
{
    frameSymbols = 0;
    dataBlocks = 0;
    pduActive = false;
    pduPending = false;
    unitSkipped = false;
}
