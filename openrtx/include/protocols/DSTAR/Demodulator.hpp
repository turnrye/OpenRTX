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

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/ModemProfile.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace DStar
{

/**
 * D-STAR GMSK demodulator, at 5 samples a bit at 24 kHz. Over the FM
 * discriminator GMSK is two level FSK: a Gaussian filter, then a slicer at
 * zero. The modem engine does the sampling, after the structure of MMDVM's
 * DStarRX:
 *
 * - unlocked, a hard bit register per sampling phase looks for the frame
 *   sync before a header, or for the data sync of a stream already going,
 *   with few bit errors (Acquire::PATTERN); the correlator then picks the
 *   best phase;
 * - a zero crossing timing loop keeps the sampling at the middle of the
 *   bits (Timing::CROSSING_LOOP).
 *
 * This class frames the bit stream, knowing only the syncs:
 *
 * - after a frame sync it collects the 660 soft bits of the coded header;
 * - then it cuts frames of 96 bits, looks for the data sync in a narrow
 *   window around its place every 21 frames and moves the frame boundary
 *   to it, and watches for the end pattern on every bit;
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
     * Receive the symbols of a physical layer outside the MCU in place of
     * the baseband, before init(): see Modem::Demodulator.
     *
     * @param ops: the symbol source, kept by reference.
     * @param priv: private pointer handed to the source.
     */
    void setSymbolSource(const struct symbol_source_ops &ops, void *priv);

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
        return engine.isLocked();
    }

    /**
     * Tell whether a header came.
     *
     * @return true if the last update brought a header.
     */
    bool headerReady() const
    {
        return (events & EVENT_HEADER) != 0;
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
        return (events & EVENT_FRAME) != 0;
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
        return (events & EVENT_END) != 0;
    }

    /**
     * Tell whether the lock was lost.
     *
     * @return true if the last update lost the lock without an end
     * pattern.
     */
    bool lockLost() const
    {
        return (events & EVENT_LOSS) != 0;
    }

    /**
     * @return the physical layer of the mode.
     */
    static const struct Modem::modemProfile &profile();

    static constexpr uint32_t RX_SAMPLE_RATE = 24000;
    static constexpr size_t SAMPLES_PER_SYMBOL = RX_SAMPLE_RATE / SYMBOL_RATE;

    /// Frames without a data sync before the lock goes (MMDVM's MAX_FRAMES).
    static constexpr size_t MAX_FRAMES = 150;

    /// The same before the first data sync since the lock.
    static constexpr size_t FIRST_SYNC_FRAMES = SUPERFRAME_FRAMES + 1;

private:
    /**
     * What the bit stream carries at present.
     */
    enum class State : uint8_t {
        HEADER, ///< The coded header.
        DATA,   ///< Frames.
    };

    /**
     * Forget the transmission, Modem::demod_ops::reset.
     *
     * @param priv: the demodulator.
     */
    static void resetStream(void *priv);

    /**
     * Start a transmission on the pattern found, Modem::demod_ops::acquired.
     *
     * @param priv: the demodulator.
     * @param pattern: index of the pattern in PATTERNS.
     * @param bits: hard bits that matched, the last in bit 0.
     */
    static void acquired(void *priv, size_t pattern, uint32_t bits);

    /**
     * Take a bit, Modem::demod_ops::stream.
     *
     * @param priv: the demodulator.
     * @param value: filtered sample at the middle of the bit.
     * @param levels: symbol levels.
     * @return a combination of Modem::streamFlags.
     */
    static uint8_t bit(void *priv, float value,
                       const struct Modem::modemLevels *levels);

    /**
     * Take a bit of a frame.
     *
     * @param one: the bit is a 1.
     * @return a combination of Modem::streamFlags.
     */
    uint8_t dataBit(const bool one);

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
     * @param levels: symbol levels.
     * @return 0 for a sure 0 to 255 for a sure 1.
     */
    static uint8_t softBit(const int16_t sample,
                           const struct Modem::modemLevels &levels);

    /**
     * What the last sample or block brought.
     */
    enum event : uint8_t {
        EVENT_HEADER = 0x01, ///< A header.
        EVENT_FRAME = 0x02,  ///< A frame.
        EVENT_END = 0x04,    ///< The end pattern.
        EVENT_LOSS = 0x08,   ///< The loss of the lock.
    };

    /// Bits of the sync window, before and after its place.
    static constexpr size_t SYNC_SEARCH = 2;

    /// findDataSync() found none.
    static constexpr size_t SYNC_NOT_FOUND = SIZE_MAX;

    static const struct Modem::modemProfile PROFILE; ///< Physical layer.
    static const struct Modem::demod_ops OPS;        ///< Engine hooks.

    Modem::Demodulator engine;                       ///< Sampling and timing.
    std::unique_ptr<softHeader_t> header; ///< Soft bits of the header.
    uint64_t historyLow;  ///< Last 64 bits, the newest in bit 0.
    uint64_t historyHigh; ///< The 64 bits before them.
    frame_t frame;        ///< Last frame.
    uint16_t bitCount;    ///< Bits of the header or frame so far.
    uint8_t frameNumber;  ///< Position of the frame in its superframe.
    uint8_t lostFrames;   ///< Frames since the last data sync.
    State state;          ///< What the bit stream carries.
    bool synced;          ///< A data sync came since the lock.
    uint8_t events;       ///< Events of the last sample or block.
};

} /* DStar */

#endif /* DSTAR_DEMODULATOR_H */
