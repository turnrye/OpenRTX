/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_DEMODULATOR_H
#define DSTAR_DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/dsp.h"
#include "core/fir.hpp"
#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/modem/BasebandInput.hpp"
#include "protocols/modem/Correlator.hpp"
#include "protocols/modem/DevEstimator.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace DStar
{

/**
 * D-STAR GMSK demodulator, at 5 samples a bit at 24 kHz. Over the FM
 * discriminator GMSK is two level FSK: a Gaussian filter, then a slicer at
 * zero. It knows only the syncs, after the structure of MMDVM's DStarRX:
 *
 * - unlocked, a hard bit register per sampling phase looks for the frame
 *   sync before a header, or for the data sync of a stream already going,
 *   with few bit errors; the correlator then picks the best phase;
 * - after a frame sync it collects the 660 soft bits of the coded header;
 * - then it cuts frames of 96 bits, looks for the data sync in a narrow
 *   window around its place every 21 frames and moves the frame boundary
 *   to it, and watches for the end pattern on every bit;
 * - a zero crossing timing loop keeps the sampling at the middle of the
 *   bits in between;
 * - the lock goes after 150 frames without a data sync, or 22 when none
 *   has come yet since the lock.
 *
 * Descrambling, deinterleaving, error correction and the CRC belong to the
 * FrameDecoder.
 */
class Demodulator
{
public:
    /**
     * Constructor.
     */
    Demodulator();

    /**
     * Destructor.
     */
    ~Demodulator();

    /**
     * Allocate the buffers and initialise the demodulator.
     */
    void init();

    /**
     * Free the buffers.
     */
    void terminate();

    /**
     * Start sampling the baseband from the receiver.
     */
    void startBasebandSampling();

    /**
     * Stop sampling the baseband.
     */
    void stopBasebandSampling();

    /**
     * Demodulate the next block of baseband, blocking until it comes.
     *
     * @param invertPhase: turn the baseband over first.
     * @return true if the block brought a header, a frame, the end of the
     * transmission or the loss of the lock.
     */
    bool update(const bool invertPhase = false);

    /**
     * Demodulate a sample of baseband, at 24 kHz.
     *
     * @param sample: the sample.
     * @param invertPhase: turn the baseband over first.
     * @return true if it brought a header, a frame, the end of the
     * transmission or the loss of the lock.
     */
    bool sample(const int16_t sample, const bool invertPhase = false);

    /**
     * Tell whether the demodulator follows a transmission.
     *
     * @return true from a sync to the end of the transmission or the loss
     * of the lock.
     */
    bool isLocked() const
    {
        return (state == State::HEADER) || (state == State::DATA);
    }

    /**
     * Tell whether a header came.
     *
     * @return true if the last update brought a header.
     */
    bool headerReady() const
    {
        return newHeader;
    }

    /**
     * Get the last header received.
     *
     * @return its soft bits, still coded.
     */
    const softHeader_t &getHeader() const
    {
        return *header;
    }

    /**
     * Tell whether a frame came.
     *
     * @return true if the last update brought a frame.
     */
    bool frameReady() const
    {
        return newFrame;
    }

    /**
     * Get the last frame received.
     *
     * @return the frame.
     */
    const frame_t &getFrame() const
    {
        return frame;
    }

    /**
     * Tell whether the transmission ended.
     *
     * @return true if the last update brought the end pattern.
     */
    bool endReceived() const
    {
        return newEnd;
    }

    /**
     * Tell whether the lock was lost.
     *
     * @return true if the last update lost the lock without an end
     * pattern.
     */
    bool lockLost() const
    {
        return newLoss;
    }

    static constexpr uint32_t RX_SAMPLE_RATE = 24000;
    static constexpr size_t SAMPLES_PER_SYMBOL = RX_SAMPLE_RATE / SYMBOL_RATE;

    /// Frames without a data sync before the lock goes (MMDVM's MAX_FRAMES).
    static constexpr size_t MAX_FRAMES = 150;

    /// The same before the first data sync since the lock.
    static constexpr size_t FIRST_SYNC_FRAMES = SUPERFRAME_FRAMES + 1;

private:
    /**
     * Internal state.
     */
    enum class State : uint8_t {
        INIT,       ///< Letting the filters settle.
        UNLOCKED,   ///< Looking for a sync.
        PICK_PHASE, ///< Sync found, picking the best sampling phase.
        HEADER,     ///< Collecting the coded header.
        DATA,       ///< Collecting frames.
    };

    /**
     * Restart from the unlocked state.
     */
    void reset();

    /**
     * Go back to looking for a sync.
     */
    void unlock();

    /**
     * Remove the DC and run a sample through the receive filter.
     *
     * @param sample: baseband sample.
     * @param invertPhase: turn the baseband over.
     * @return the filtered sample.
     */
    int16_t filterSample(const int16_t sample, const bool invertPhase);

    /**
     * Run a filtered sample through the state machine.
     *
     * @param sample: filtered sample.
     */
    void process(const int16_t sample);

    /**
     * Look for a sync on the sampling phase of a sample.
     *
     * @param sample: filtered sample.
     */
    void unlockedState(const int16_t sample);

    /**
     * Correlate a sample's sync and keep the best phase.
     */
    void pickPhaseState();

    /**
     * Follow the timing and take a bit at each bit middle.
     *
     * @param sample: filtered sample.
     */
    void lockedState(const int16_t sample);

    /**
     * Steer the sampling from a zero crossing.
     *
     * @param sample: filtered sample.
     */
    void trackTiming(const int16_t sample);

    /**
     * Take a bit.
     *
     * @param sample: filtered sample at the middle of the bit.
     */
    void bit(const int16_t sample);

    /**
     * Take a bit of a frame.
     *
     * @param one: the bit is a 1.
     */
    void dataBit(const bool one);

    /**
     * Complete a frame.
     *
     * @param age: bits received after its last one.
     */
    void emitFrame(const size_t age);

    /**
     * Find the data sync at the end of the frame just collected.
     *
     * @return bits received after its last one, or SYNC_NOT_FOUND.
     */
    size_t findDataSync() const;

    /**
     * Get the soft bit of a sample.
     *
     * @param sample: filtered sample at the middle of a bit.
     * @return 0 for a sure 0 to 255 for a sure 1.
     */
    uint8_t softBit(const int16_t sample);

    /// Bits of the sync window, before and after its place.
    static constexpr size_t SYNC_SEARCH = 2;

    /// findDataSync() found none.
    static constexpr size_t SYNC_NOT_FOUND = SIZE_MAX;

    /// Bits correlated to pick the sampling phase.
    static constexpr size_t PICK_BITS = 24;

    /// Samples the phase picking correlator holds.
    static constexpr size_t PICK_SAMPLES = PICK_BITS * SAMPLES_PER_SYMBOL;

    /// Samples of baseband read at a time: 10 ms.
    static constexpr size_t BLOCK_SAMPLES = RX_SAMPLE_RATE / 100;

    Modem::BasebandInput input;           ///< Baseband on its way in.
    std::unique_ptr<softHeader_t> header; ///< Soft bits of the header.
    Fir<float, 15> filter;                ///< Gaussian receive filter.
    Modem::Correlator correlator;         ///< Phase picking correlator.
    std::array<int16_t, PICK_SAMPLES> corrStorage;      ///< Its memory.
    Modem::DevEstimator devEstimator;                   ///< Soft bit scale.
    struct dcBlock dcBlock;                             ///< DC removal.
    std::array<int8_t, PICK_BITS> frameSyncSymbols;     ///< Frame sync, +/-1.
    std::array<int8_t, PICK_BITS> dataSyncSymbols;      ///< Data sync, +/-1.
    std::array<uint32_t, SAMPLES_PER_SYMBOL> phaseBits; ///< Unlocked bits.
    const std::array<int8_t, PICK_BITS> *pickSymbols;   ///< Sync to pick.
    uint64_t historyLow;  ///< Last 64 bits, the newest in bit 0.
    uint64_t historyHigh; ///< The 64 bits before them.
    uint32_t sampleCount; ///< Free running sample counter.
    uint32_t bestSample;  ///< Sample of the best correlation.
    int32_t bestCorr;     ///< Best correlation of the phase pick.
    float timingError;    ///< Mean zero crossing error, in samples.
    frame_t frame;        ///< Last frame.
    uint16_t bitCount;    ///< Bits of the header or frame so far.
    int16_t lastSample;   ///< Filtered sample before this one.
    uint8_t phase;        ///< Sampling phase of this sample.
    uint8_t countdown;    ///< Samples to the next step.
    uint8_t sinceBit;     ///< Samples since the last bit.
    uint8_t triggerPhase; ///< Phase that found the sync.
    uint8_t frameNumber;  ///< Position of the frame in its superframe.
    uint8_t lostFrames;   ///< Frames since the last data sync.
    State state;          ///< Demodulator state.
    State target;         ///< State after the phase pick.
    bool synced;          ///< A data sync came since the lock.
    bool newHeader;       ///< A header came.
    bool newFrame;        ///< A frame came.
    bool newEnd;          ///< The end pattern came.
    bool newLoss;         ///< The lock went.
};

} /* DStar */

#endif /* DSTAR_DEMODULATOR_H */
