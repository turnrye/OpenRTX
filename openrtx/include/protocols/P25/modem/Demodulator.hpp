/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MODEM_DEMODULATOR_H
#define P25_MODEM_DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/iir.hpp"
#include <cstdint>
#include <cstddef>
#include <memory>
#include <array>
#include <cmath>
#include <vector>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/p25.h"
#include "protocols/modem/BasebandInput.hpp"
#include "protocols/modem/Correlator.hpp"
#include "protocols/modem/Synchronizer.hpp"
#include "protocols/modem/DevEstimator.hpp"
#include "protocols/modem/GardnerTed.hpp"

namespace P25
{

/**
 * P25 Phase 1 C4FM demodulator, M17-style architecture.
 *
 * The discriminator baseband is sampled at 24 kHz (5 samples/symbol),
 * passed through the TIA-102 receive filter (one-symbol integrate and
 * dump, which pairs with the transmitter's x/sin(x) shaping to a Nyquist
 * raised cosine) and sliced at the symbol centres.
 *
 * Because the integrate-and-dump window has hard edges, a timing error of
 * half a sample (10% of a symbol) already closes the inner eye: symbol
 * timing is therefore estimated with sub-sample resolution from the frame
 * sync correlation (parabolic fit of the peak across phases), at
 * acquisition and again at every validated frame sync, and the filtered
 * baseband is read at the fractional instant with a cubic interpolator.
 */
class Demodulator
{
public:
    /**
     * Modulation of the received signal (TIA-102.BAAA-A 9.1, page 41). Both
     * are received through the FM discriminator.
     */
    enum class Modulation {
        C4FM,  ///< Constant envelope 4-level FM
        CQPSK, ///< Linear simulcast (LSM), amplitude and phase modulated
    };

    /**
     * Constructor.
     */
    Demodulator();

    /**
     * Destructor.
     */
    ~Demodulator();

    /**
     * Allocate buffers for baseband signal sampling and initialise demodulator.
     */
    void init();

    /**
     * Shutdown demodulator and deallocate data buffers.
     */
    void terminate();

    /**
     * Forget what was learnt of the signal received: lock, levels, symbol
     * timing and carrier offset. A receiver retuned to another channel
     * calls it, as the new signal has nothing in common with the old one.
     */
    void reset();

    /**
     * Starts the sampling of the baseband signal in a double buffer.
     */
    void startBasebandSampling();

    /**
     * Stops the sampling of the baseband signal in a double buffer.
     */
    void stopBasebandSampling();

    /**
     * Returns the last data unit decoded from the baseband signal. Only the
     * first getFrameLength() bytes are meaningful: units are of different
     * lengths, see Nid::frameBytes().
     *
     * @return reference to the internal data structure containing the last
     * decoded frame.
     */
    const frame_t &getFrame();

    /**
     * @return length in bytes of the last decoded data unit.
     */
    size_t getFrameLength()
    {
        return readyBytes;
    }

    /**
     * @return Raw bitstream of the delivered unit — frame sync first,
     *         status dibits in place — including for packet data units,
     *         which live in a growable buffer instead of the LDU-sized
     *         frame. Valid together with getFrame() while a new frame is
     *         pending.
     */
    const uint8_t *getRawUnit() const
    {
        return readyIsPdu ? readyPdu.data() : readyFrame->data();
    }

    /**
     * @return Per-symbol slicing reliabilities (msb, lsb per slot, see
     *         softDibit) of the delivered packet unit. Valid exactly while
     *         getRawUnit() refers to a PDU.
     */
    const uint8_t *getRawPduSoft() const
    {
        return readyIsPdu ? readyPduSoft.data() : nullptr;
    }

    /**
     * @return data unit ID of the last decoded data unit.
     */
    uint8_t getDuid()
    {
        return readyDuid;
    }

    /**
     * @return network access code carried by the last decoded data unit.
     */
    uint16_t getNac()
    {
        return readyNac;
    }

    /**
     * @return reliability bytes matching the last decoded frame, as
     * produced by softDibit(). Only the bits of getFrameLength() bytes are
     * meaningful.
     */
    const soft_t &getFrameSoft();

    /**
     * Demodulates data from the ADC and fills the idle frame.
     * Everytime this function is called a whole ADC buffer is consumed.
     *
     * @param invertPhase: invert the phase of the baseband signal before decoding.
     * @return true if a new frame has been fully decoded.
     */
    bool update(const bool invertPhase = false);

    /**
     * Process a single baseband sample through the demodulation chain.
     *
     * @param rawSample: signed 16-bit baseband sample.
     * @param invertPhase: invert the phase of the sample before decoding.
     * @return true if a new frame has been fully decoded and not yet read
     * with getFrame().
     */
    bool sample(int16_t rawSample, bool invertPhase = false);

    /**
     * @return true if a demodulator is locked on a P25 stream.
     */
    bool isLocked();

    /**
     * Estimate the frequency offset of the signal received, from the DC of
     * the discriminator and the symbol levels: the offset of the zero level
     * as a share of the outer deviation, 1800 Hz (TIA-102.BAAA-B 7.2, table
     * 14). It measures how far the receiver is tuned from the transmitter.
     *
     * @return the offset, in Hz, positive when the signal sits above the
     * frequency received; 0 until the symbol levels are known.
     */
    int32_t frequencyOffset();

    /**
     * Set the modulation of the received signal. It can be changed between
     * two update() calls: the lock is dropped and the stream acquired
     * afresh.
     *
     * CQPSK through a discriminator puts most of a symbol's phase change
     * into a few samples where the envelope dips, and a phase step beyond
     * 180 degrees comes out of the discriminator a whole turn off. With
     * CQPSK selected, the filtered baseband is folded back into one turn
     * of carrier phase, which the integrate and dump filter makes exact.
     *
     * @param modulation: modulation of the received signal.
     */
    void setModulation(const Modulation modulation);

private:
    /**
     * Quantize a given sample to its corresponding symbol and append it to
     * the ongoing frame.
     *
     * @param sample: baseband sample at the symbol centre.
     */
    void quantize(const float sample);

    /**
     * Confidence of the two dibit bits of a sample read at a symbol
     * centre, in the TIA dibit map (01 = +3, 00 = +1, 10 = -1, 11 = -3).
     * Each confidence is the distance of the sample from the decision
     * boundary of that bit, saturating at SOFT_FULL deviation units,
     * scaled to 0..255.
     *
     * @param sample: filtered baseband sample at the symbol centre.
     * @param msb: confidence of the sign bit (first dibit bit).
     * @param lsb: confidence of the outer/inner bit (second dibit bit).
     */
    void softDibit(const float sample, uint8_t &msb, uint8_t &lsb);

    /**
     * State handler function for DemodState::UNLOCKED: search for the P25
     * frame sync to acquire a lock on.
     */
    void unlockedState();

    /**
     * State handler function for DemodState::LOCKED: read symbols at the
     * estimated centres, re-validate and re-time on every frame sync,
     * decode the NID to learn the unit length, deliver complete units.
     */
    void lockedState();

    /**
     * Drop the lock and go back to hunting for a frame sync.
     */
    void unlock();

    /**
     * Frame a TSDU once its last block known so far is in: decode that
     * block and extend the unit to the block that follows it, if any.
     *
     * @return false if the block is damaged, the unit length unknown.
     */
    bool frameDataUnit();

    /**
     * Refine the symbol timing from the frame sync correlations gathered
     * around the sampling instant of the last frame sync symbol.
     */
    void refineTiming();

    /**
     * Track the symbol timing between frame syncs with a Gardner detector
     * on the symbol just read: the "stochastic gradient clock recovery" of
     * the TIA-102.BAAA-A QPSK demodulator (9.6, page 44). Simulcast
     * multipath and the CQPSK envelope move the best sampling instant
     * within a frame, faster than the frame sync re-timing follows.
     *
     * @param value: filtered sample at the symbol centre.
     */
    void trackTiming(const float value);

    /**
     * Set the symbol timing from an estimated symbol centre.
     *
     * @param centre: absolute sample count of a symbol centre, as a
     * fractional value.
     */
    void setTiming(const float centre);

    /**
     * Fold a filtered sample into one turn of carrier phase centred on
     * zero, when a fold period is set.
     *
     * @param value: filtered baseband sample.
     * @return the folded sample.
     */
    float foldPhase(const float value) const;

    /**
     * Set the fold period, caching its reciprocal.
     *
     * @param period: one turn of carrier phase in sample units, 0 for no
     * folding.
     */
    void setFoldPeriod(const float period);

    /**
     * Fold with the period given by the outer symbol level, when receiving
     * CQPSK.
     *
     * @param verified: the level comes from a validated frame sync, keep
     * the period for when the lock is lost.
     */
    void foldFromLevels(const bool verified);

    /**
     * Baseband sampled at 24 kHz, half of an LDU per buffer.
     */
    static constexpr size_t RX_SAMPLE_RATE = 24000;
    static constexpr size_t SAMPLES_PER_SYMBOL = RX_SAMPLE_RATE / SYMBOL_RATE;
    static constexpr size_t FRAME_SAMPLES = FRAME_SYMBOLS * SAMPLES_PER_SYMBOL;
    static constexpr size_t SAMPLE_BUF_SIZE = FRAME_SAMPLES / 2;
    static constexpr size_t SYNCWORD_SAMPLES = SAMPLES_PER_SYMBOL
                                             * SYNCWORD_SYMBOLS;

    /*
     * The NID occupies frame bits 48 to 113 (64 bits plus the status symbol
     * at bits 70 and 71): it is complete once 57 symbols are in.
     */
    static constexpr size_t NID_END_SYMBOLS = 57;

    /*
     * A packet data unit keeps receiving its header block right after the
     * NID. The block's 98 information dibits end at unit slot 157 (the
     * status dibits of slots 71, 107 and 143 in the block's span included),
     * so the block is decodable when symbol 158 is in.
     */
    static constexpr size_t PDU_HEADER_END_SYMBOLS = 158;

    /*
     * The longest packet data unit stored: the header, the second header
     * and the data blocks of the largest packet the receive buffer takes,
     * its four octet packet CRC included (TIA-102.BAAA-B 5.6 and 5.7).
     */
    static constexpr size_t PDU_MAX_BLOCKS =
        2 + ((P25_MAX_PACKET_DATA + 4 + 11) / 12);

    /**
     * Internal state of the demodulator.
     */
    enum class DemodState {
        INIT,     ///< Initializing
        UNLOCKED, ///< Not locked, searching for a frame sync
        LOCKED    ///< Locked
    };

    /**
     * Coefficients of the sample filter
     */
    static constexpr std::array<float, 3> sfNum = { 4.24433681e-05f,
                                                    8.48867363e-05f,
                                                    4.24433681e-05f };
    static constexpr std::array<float, 3> sfDen = { 1.0f, -1.98148851f,
                                                    0.98165828f };

    /*
     * Frame sync detection threshold, in units of the filtered mean
     * |sample|. For equiprobable symbols the mean |sample| is 2/3 of the
     * outer level, so the ideal FS correlation peak (24 outer symbols,
     * weights +-3) is 24 * 3 * 1.5 = 108 times that mean; trigger at
     * half of it. The Hamming-distance check on the next frame sync gates
     * the lock after the trigger.
     */
    static constexpr float SYNC_THRESHOLD = 0.5f * 4.5f * SYNCWORD_SYMBOLS;

    /*
     * Discriminator DC estimate: running mean for the first DC_FAST_SAMPLES
     * after a reset (immediate convergence on the ADC pedestal), then a
     * slow one-pole tracker. The audio DC blocker is unsuitable here: its
     * 8 ms time constant follows symbol runs and closes the inner eye.
     */
    static constexpr uint32_t DC_FAST_SAMPLES = RX_SAMPLE_RATE / 10;
    static constexpr float DC_SLOW_ALPHA = 1.0e-4f;

    /*
     * Dibit confidence saturation: a decision margin of SOFT_FULL times
     * the deviation unit (a third of the outer level) maps to confidence
     * 255.
     */
    static constexpr float SOFT_FULL = 1.0f;

    /// Deviation of the outer symbols, in Hz.
    static constexpr float OUTER_DEVIATION_HZ = 1800.0f;

    /*
     * One turn of carrier phase in units of the outer symbol level: the
     * outer symbols step the phase by +-135 degrees (TIA-102.BAAA-A Table
     * 9-1, page 41), so 360 degrees is 8/3 of the outer level. On an
     * off-air simulcast capture the decode rate plateaus between 2.6 and
     * 2.67 and drops by a sixth at 2.4 or 3.0.
     */
    static constexpr float FOLD_TURN = 8.0f / 3.0f;

    /*
     * Symbol timing correction, in samples, for a unit Gardner error; the
     * sign moves the sampling instant against the error. Simulcast moves
     * the best instant faster than noise does: on the off-air simulcast
     * capture gains from 0.05 to 0.2 all work and 0.15 does best, while on
     * C4FM in white noise 0.05 does best and 0.15 costs a quarter more
     * symbol errors near the decoding limit.
     */
    static constexpr float C4FM_TIMING_GAIN = -0.05f;
    static constexpr float CQPSK_TIMING_GAIN = -0.15f;

    /*
     * Filtered samples kept, and the first of the four samples around the
     * symbol centre among them: the four before those hold the half-way
     * sample of the timing detector.
     */
    static constexpr size_t HISTORY_SAMPLES = 8;
    static constexpr size_t CENTRE_WINDOW = 4;

    Modulation modulation; ///< Modulation received
    float foldPeriod;      ///< One turn, 0 when not folding
    float foldInverse;     ///< 1 / foldPeriod, 0 likewise
    /*
     * Fold period learnt at the last validated frame sync, 0 when none
     * since the reception started. The first acquisition is made unfolded,
     * so no per-target discriminator gain needs calibrating, and a lost
     * lock is hunted for again with the learnt period.
     */
    float learntFoldPeriod;
    DemodState demodState;               ///< Demodulator state
    Modem::BasebandInput input;          ///< Baseband on its way in.
    std::unique_ptr<frame_t> demodFrame; ///< Frame being demodulated.
    std::unique_ptr<frame_t>
        readyFrame; ///< Fully demodulated frame to be returned.
    std::unique_ptr<soft_t> demodSoft; ///< Reliabilities of demodFrame bits
    std::unique_ptr<soft_t> readySoft; ///< Reliabilities of the delivered frame
    /*
     * Packet data units are longer than the LDU-sized frame and carry no
     * soft-bit consumer: they stream into a growable byte buffer instead,
     * with the same slot indexing as demodFrame.
     */
    std::vector<uint8_t> demodPdu;     ///< PDU being demodulated
    std::vector<uint8_t> demodPduSoft; ///< Reliabilities, 2 octets per slot
    std::vector<uint8_t> readyPduSoft; ///< ... delivered with the unit
    std::vector<uint8_t> readyPdu;     ///< Fully demodulated PDU
    bool pduActive = false;            ///< The unit being received is a PDU
    bool pduPending = false;           ///< PDU header block not decoded yet
    bool unitSkipped = false;          ///< The unit is followed, not delivered
    bool readyIsPdu = false;           ///< The delivered unit is a PDU
    bool newFrame;                     ///< A new frame has been fully decoded.
    uint16_t frameIndex;               ///< Index for filling the raw frame.
    uint16_t frameSymbols; ///< Length of the unit being received, symbols
    uint8_t frameDuid;     ///< DUID of the unit being received
    uint16_t frameNac;     ///< NAC of the unit being received
    uint8_t dataBlocks;    ///< Blocks of a data unit framed, 0 when done
    size_t readyBytes;     ///< Length of the delivered unit, bytes
    uint8_t readyDuid;     ///< DUID of the delivered unit
    uint16_t readyNac;     ///< NAC of the delivered unit
    uint32_t sampleCount;  ///< Free-running sample counter
    uint32_t symbolBase;   ///< Sample count of the next symbol's base instant
    float symbolFrac;      ///< Symbol centre offset from the base instant
    uint8_t missedSyncs;   ///< Missed syncs left before the lock is lost
    bool lastSyncValid;    ///< The last frame sync was valid
    uint32_t initCount;    ///< Downcounter for initialization
    float corrThreshold;   ///< Correlation threshold
    float dcEstimate;      ///< Discriminator DC estimate
    bool inverted;         ///< The baseband is inverted before decoding
    uint32_t dcCount;      ///< Samples seen by the DC estimate since reset
    std::array<int16_t, HISTORY_SAMPLES> history; ///< Filtered, newest last
    float lastSymbol; ///< Filtered sample at the last symbol centre
    std::array<int32_t, SAMPLES_PER_SYMBOL> fsCorr; ///< FS correlations

    Modem::Correlator<SYNCWORD_SYMBOLS, SAMPLES_PER_SYMBOL> correlator;
    Modem::Synchronizer<SYNCWORD_SYMBOLS, SAMPLES_PER_SYMBOL> fsSync{
        std::array<int8_t, SYNCWORD_SYMBOLS>(FS_SYNC_WORD)
    };
    Iir<3> sampleFilter{ sfNum, sfDen };
    Modem::DevEstimator devEstimator;
    Modem::GardnerTed timingDetector{ C4FM_TIMING_GAIN };
};

} /* P25 */

#endif /* P25_MODEM_DEMODULATOR_H */
