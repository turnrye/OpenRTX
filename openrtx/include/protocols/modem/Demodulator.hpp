/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_DEMODULATOR_H
#define MODEM_DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "core/dsp.h"
#include "core/iir.hpp"
#include "interfaces/symbolmodem.h"
#include "protocols/modem/BasebandInput.hpp"
#include "protocols/modem/ClockRecovery.hpp"
#include "protocols/modem/Correlator.hpp"
#include "protocols/modem/DevEstimator.hpp"
#include "protocols/modem/ModemProfile.hpp"
#include "protocols/modem/SequenceSupervisor.hpp"
#include "protocols/modem/Synchronizer.hpp"

namespace Modem
{

/**
 * The receive half of the modem, one for every mode: DC removal, receive
 * filter, syncword correlator and synchroniser, symbol timing, level
 * estimation, the profile's detector and the lock state machine. A mode
 * gives a constant modemProfile and its demod_ops hooks, and gets frames
 * that start with a syncword; it never sees samples.
 *
 * Retune contract: reset() clears every estimator, the DC estimate, the
 * filters, the timing and the levels included, so that nothing learned on
 * one channel survives on the next. Whoever retunes the radio while the
 * demodulator runs calls it; startBasebandSampling() does too.
 *
 * A physical layer outside the MCU (interfaces/symbolmodem.h) gives the
 * engine its symbols in place of the baseband, see setSymbolSource(): the
 * half of the engine after the symbol timing then runs on them, the
 * syncword search, the lock, the levels and the mode's hooks, so that a
 * mode receives through a coprocessor without a change.
 */
class Demodulator
{
public:
    /**
     * Constructor.
     *
     * @param profile: physical layer of the mode, kept by reference.
     * @param ops: mode hooks, kept by reference.
     * @param priv: private pointer handed to the hooks.
     */
    Demodulator(const struct modemProfile &profile, const struct demod_ops &ops,
                void *priv);

    /**
     * Destructor.
     */
    ~Demodulator();

    /**
     * Take the symbols from a physical layer outside the MCU in place of the
     * baseband, before init(), on a target that defines CONFIG_MODEM_SYMBOLS
     * (the others do not pay the flash for it, and keep to the baseband).
     * update() then reads them from the source, startBasebandSampling() and
     * stopBasebandSampling() start and stop it.
     *
     * The syncword search runs on the symbols: a syncword correlating with
     * at least half its peak at the source's outer level is checked as the
     * profile's acquisition says, Acquire::VERIFY slicing it exactly,
     * Acquire::TRUST allowing an eighth of its symbols wrong, and
     * Acquire::PATTERN matching the hard bits. The profile's syncThreshold
     * is for filtered samples, it is not used. The levels are estimated as
     * on the baseband unless the source says they are fixed.
     *
     * @param ops: the source, kept by reference.
     * @param priv: private pointer handed to the source.
     */
    void setSymbolSource(const struct symbol_source_ops &ops, void *priv);

    /**
     * Allocate the buffers and reset the demodulator.
     */
    void init();

    /**
     * Stop sampling and free the buffers.
     */
    void terminate();

    /**
     * Start sampling the baseband and reset the demodulator.
     */
    void startBasebandSampling();

    /**
     * Stop sampling the baseband.
     */
    void stopBasebandSampling();

    /**
     * Reset the demodulator to its state after init(): unlocked, with every
     * estimator cleared. This is the retune contract.
     */
    void reset();

    /**
     * Demodulate one block of baseband samples, blocking until it is in,
     * or the symbols a symbol source has.
     *
     * @param invertPhase: invert the baseband before demodulating; not the
     * symbols of a source, which come the right way round.
     * @return true if a new frame is ready.
     */
    bool update(const bool invertPhase = false);

    /**
     * Process a single baseband sample.
     *
     * @param rawSample: signed 16-bit baseband sample.
     * @param invertPhase: invert the sample before demodulating.
     * @return true if a new frame is ready and not yet consumed.
     */
    bool sample(const int16_t rawSample, const bool invertPhase = false);

    /**
     * Process a symbol from a physical layer outside the MCU, under a
     * symbol source.
     *
     * @param symbol: the symbol.
     * @param invertPhase: invert the symbol before demodulating.
     * @return true if a new frame is ready and not yet consumed.
     */
    bool symbol(const struct softSymbol &symbol,
                const bool invertPhase = false);

    /**
     * The symbol stream of a mode, for a symbol source or sink.
     *
     * @param profile: physical layer of the mode.
     * @return the stream, the fields of the transport cleared.
     */
    static struct symbolFormat streamFormat(const struct modemProfile &profile);

    /**
     * @return true when locked on a stream.
     */
    bool isLocked() const
    {
        return (state == State::LOCKED) || (state == State::SYNC_UPDATE);
    }

    /**
     * Give an Equaliser::MLSE profile its sequence detector, before init().
     * The engine resets the detector and reloads its table as
     * SequenceSupervisor tells, on a target that defines CONFIG_MODEM_MLSE.
     *
     * @param ops: the hooks of the detector.
     * @param ctx: the detector, given to every hook.
     */
    void setSequenceDetector(const struct seqdet_ops &ops, void *ctx);

    /**
     * Tell the engine that what it delivers decodes. Under an MLSE profile
     * a lock without it for 1.5 s is dropped.
     */
    void signalOk();

    /**
     * Switch to another profile of the same mode, with the same sample
     * rate, symbol rate, syncword and frame storage: what may differ is
     * how the symbols are detected. The lock is dropped and the stream
     * acquired afresh.
     *
     * @param profile: new profile, kept by reference.
     */
    void setProfile(const struct modemProfile &profile);

    /**
     * @return the symbol levels currently estimated.
     */
    struct modemLevels levels();

    /**
     * @return the DC removed from the baseband ahead of the receive
     * filter, before any inversion of the baseband.
     */
    float dcOffset() const
    {
        return dcEstimate;
    }

    /**
     * Mark the ready frame as consumed.
     */
    void consume()
    {
        newFrame = false;
    }

    /**
     * @return the bits of the last frame delivered, syncword first, packed
     * most significant bit first.
     */
    const uint8_t *frame() const
    {
        return readyFrame.get();
    }

    /**
     * @return the soft information of the last frame delivered, softBytes
     * per symbol.
     */
    const uint8_t *soft() const
    {
        return readySoft.get();
    }

    /**
     * @return the reliability of the symbols of the last frame delivered,
     * one byte per symbol, under a symbol source; nullptr on the baseband.
     */
    const uint8_t *reliability() const
    {
        return readyRel.get();
    }

    /**
     * @return the length of the last frame delivered, in symbols.
     */
    size_t frameSymbols() const
    {
        return readySymbols;
    }

    /**
     * @return the symbol timing state, for tests: the sampling point of a
     * zero-crossing profile, or the symbol base of a sync-peak one.
     */
    uint32_t timingState() const
    {
        return (profile->timing == Timing::ZERO_CROSSING) ? samplingPoint :
                                                            symbolBase;
    }

private:
    /**
     * Demodulate the symbols of the source, update() under a symbol
     * source. Stops at a new frame, or for a turn when the stream breaks
     * under a lock.
     *
     * @param invertPhase: invert the symbols.
     * @return true if a new frame is ready.
     */
    bool updateSymbols(const bool invertPhase);

    /**
     * Search for a syncword in the symbols, under a symbol source.
     *
     * @param value: the symbol just in.
     */
    void searchSymbol(const int16_t value);

    /**
     * Lock on the syncword just in, under a symbol source.
     *
     * @param sign: sign of its correlation.
     */
    void acquireSymbols(const int8_t sign);

    /**
     * Count the symbols of the syncword just in that are not the profile's,
     * sliced at the source's outer level, under a symbol source.
     *
     * @param sign: sign of its correlation.
     * @return the number of wrong symbols.
     */
    size_t syncSymbolErrors(const int8_t sign) const;

    /**
     * Initial symbol levels at an acquisition: from the syncword in the
     * correlator, or the source's when they are fixed.
     *
     * @param phase: sampling phase of the syncword.
     * @return the positive and the negative outer level.
     */
    std::pair<int32_t, int32_t> acquireLevels(const uint8_t phase) const;

    /**
     * @return true under a symbol source, on a target that builds them.
     */
    bool fromSymbols() const;

    /**
     * @return true when the symbol levels are estimated, false under a
     * source whose levels are fixed.
     */
    bool trackLevels() const;

    /**
     * Check the syncword stored at the start of the frame, slicing it
     * exactly, and lock on it or search again, Acquire::VERIFY.
     */
    void verifySync();

    /**
     * Remove the DC, filter and saturate a sample.
     *
     * @param rawSample: baseband sample.
     * @param invertPhase: invert the sample.
     * @return the filtered sample.
     */
    int16_t filter(const int16_t rawSample, const bool invertPhase);

    /**
     * Per-sample step of the symbol timing estimator.
     *
     * @param sample: filtered sample.
     */
    void timingSample(const int16_t sample);

    /**
     * Count a frame received under the lock towards the time an MLSE
     * profile allows without signalOk(), and drop the lock past it.
     *
     * @param symbols: symbols of the frame.
     */
    void countQuiet(const size_t symbols);

    /**
     * Run a filtered sample through the state machine of Acquire::PATTERN
     * and Timing::CROSSING_LOOP, which go together.
     *
     * @param sample: filtered sample.
     */
    void patternSample(const int16_t sample);

    /**
     * Tell whether the current sample is a symbol instant, steering the
     * instant from the zero crossings, Timing::CROSSING_LOOP.
     *
     * @param sample: filtered sample.
     * @return true at a symbol instant.
     */
    bool crossingInstant(const int16_t sample);

    /**
     * Hand a symbol to the mode, demod_ops::stream.
     *
     * @param sample: filtered sample at the symbol instant.
     */
    void streamSymbol(const int16_t sample);

    /**
     * Steer the symbol instant from a zero crossing, Timing::CROSSING_LOOP.
     *
     * @param sample: filtered sample.
     */
    void trackCrossing(const int16_t sample);

    /**
     * Tell whether the current sample is a symbol instant while locked,
     * and the value of the symbol there.
     *
     * @param sample: filtered sample.
     * @param value: symbol value, when the function returns true.
     * @return true at a symbol instant.
     */
    bool symbolInstant(const int16_t sample, float &value);

    /**
     * Keep the syncword correlation of this sample, if it is close enough
     * to the base instant of the last syncword symbol, Timing::SYNC_PEAK.
     */
    void keepPeak();

    /**
     * Read the symbol centred past its base instant and move to the next
     * symbol, Timing::SYNC_PEAK.
     *
     * @return the symbol value.
     */
    float peakSymbol();

    /**
     * Slice a symbol and store it in the frame being received.
     *
     * @param value: symbol value.
     */
    void storeSymbol(const float value);

    /**
     * Grow the frame storage.
     *
     * @param symbols: symbols the storage must take.
     */
    void reserve(const size_t symbols);

    /**
     * Search for a syncword to lock on.
     */
    void unlockedState();

    /**
     * Look for a pattern in the hard bits of this sampling phase,
     * Acquire::PATTERN.
     *
     * @param sample: filtered sample.
     */
    void searchPatterns(const int16_t sample);

    /**
     * Correlate the pattern found over a symbol and lock on the best
     * sampling phase, Acquire::PATTERN.
     */
    void pickState();

    /**
     * Verify a syncword found in the previous sample, Acquire::VERIFY.
     */
    void syncedState();

    /**
     * Lock on a syncword found in this sample, Acquire::TRUST.
     *
     * @param phase: sampling phase of the correlation peak.
     */
    void acquireTrusted(const size_t phase);

    /**
     * Receive a symbol of the frame, check its syncword, deliver it once
     * complete.
     *
     * @param value: symbol value.
     */
    void lockedState(const float value);

    /**
     * Apply the sync decision of a fixed-length frame just delivered.
     */
    void syncUpdateState();

    /**
     * Count a sync decision toward the lock.
     *
     * @param flags: flags of the syncword, see syncCheckFlags.
     * @return false if the lock is lost.
     */
    bool countSync(const uint8_t flags);

    /**
     * Drop the lock and search for a syncword again.
     */
    void unlock();

    /**
     * Refine the symbol timing from the syncword correlations around the
     * last syncword symbol, Timing::SYNC_PEAK.
     */
    void refineTiming();

    /**
     * Set the symbol timing from a symbol centre, Timing::SYNC_PEAK.
     *
     * @param centre: sample count of a symbol centre.
     */
    void setTiming(const float centre);

    /**
     * Track the symbol timing between syncwords with a Gardner detector on
     * the symbol just read, Timing::SYNC_PEAK with a trackGain.
     *
     * @param value: symbol value.
     */
    void trackTiming(const float value);

    /**
     * The profile's detector, on a filtered sample: Detector::DIFF_PHASE
     * folds it into one turn of carrier phase centred on zero once a fold
     * period is set, Detector::SAMPLE_SLICE leaves it as it is.
     *
     * @param value: filtered sample.
     * @return the detected sample.
     */
    float detect(const float value) const;

    /**
     * Set the fold period, caching its reciprocal.
     *
     * @param period: one turn of carrier phase in sample units, 0 for no
     * folding.
     */
    void setFold(const float period);

    /**
     * Fold with the period the profile's phaseTurn gives at the outer
     * symbol level, Detector::DIFF_PHASE.
     *
     * @param verified: the level comes from a verified syncword, keep the
     * period for when the lock is lost.
     */
    void foldFromLevels(const bool verified);

    /**
     * Write the bits of a symbol in a frame.
     *
     * @param frame: frame.
     * @param index: symbol index.
     * @param bits: symbol bits.
     */
    void putSymbol(uint8_t *frame, const size_t index, const uint8_t bits);

    /**
     * Bits of a syncword symbol.
     *
     * @param symbol: symbol level.
     * @return the symbol bits.
     */
    uint8_t symbolBits(const int8_t symbol) const;

    /**
     * Internal state of the demodulator.
     */
    enum class State : uint8_t {
        INIT,        ///< Initialising
        UNLOCKED,    ///< Searching for a syncword
        SYNCED,      ///< Syncword found, to be verified
        LOCKED,      ///< Locked
        SYNC_UPDATE, ///< Applying the sync decision of a fixed frame
        PICK,        ///< Picking the sampling phase of a pattern
    };

    /*
     * Coefficients of the filter of the mean |sample|, which scales the
     * syncword trigger.
     */
    static constexpr std::array<float, 3> sfNum = { 4.24433681e-05f,
                                                    8.48867363e-05f,
                                                    4.24433681e-05f };
    static constexpr std::array<float, 3> sfDen = { 1.0f, -1.98148851f,
                                                    0.98165828f };

    /*
     * Discriminator DC estimate of DcRemoval::TRACK: running mean for the
     * first DC_FAST_RATIO-th of a second after a reset, then a slow
     * one-pole tracker.
     */
    static constexpr uint32_t DC_FAST_RATIO = 10;
    static constexpr float DC_SLOW_ALPHA = 1.0e-4f;

    /*
     * Time after a reset before searching for a syncword, as a fraction of
     * a second.
     */
    static constexpr uint32_t HOLDOFF_RATIO = 50;

    /*
     * Timing::SYNC_PEAK reads a symbol this many samples after its base
     * instant, when the four samples around the centre are in.
     */
    static constexpr uint32_t PEAK_READ_DELAY = 2;

    /*
     * Timing::SYNC_PEAK keeps the last HISTORY_SAMPLES filtered samples:
     * the four from CENTRE_WINDOW on surround the symbol centre, the four
     * before hold the half-way sample of the timing tracker.
     */
    static constexpr size_t HISTORY_SAMPLES = 8;
    static_assert((HISTORY_SAMPLES & (HISTORY_SAMPLES - 1)) == 0,
                  "The history ring wraps with a mask");
    static constexpr size_t CENTRE_WINDOW = 4;

    /*
     * Timing::CROSSING_LOOP: mean crossing error that moves the symbol
     * instant by a sample, above half a sample so that a steady error of
     * half a sample does not dither, and the distance from the middle
     * between two symbols past which a crossing is noise, in samples.
     */
    static constexpr float CROSSING_STEP = 0.6f;
    static constexpr float CROSSING_WINDOW = 2.0f;

    /*
     * Under a symbol source, the longest wait for symbols in an update, in
     * ms: an eighth of an M17 frame.
     */
    static constexpr uint32_t POLL_MS = 5;

    const struct modemProfile *profile;       ///< Physical layer of the mode
    const struct demod_ops &ops;              ///< Mode hooks
    void *priv;                               ///< Private pointer of the hooks

    std::unique_ptr<uint8_t[]> demodFrame;    ///< Frame being received
    std::unique_ptr<uint8_t[]> readyFrame;    ///< Frame delivered
    std::unique_ptr<uint8_t[]> demodSoft;     ///< Soft bits being received
    std::unique_ptr<uint8_t[]> readySoft;     ///< Soft bits delivered
    std::unique_ptr<int16_t[]> corrBuf;       ///< Correlator storage
    std::unique_ptr<float[]> firHist;         ///< Receive filter history
    std::unique_ptr<uint8_t[]> syncBits[2];   ///< Syncword bits, +/- polarity
    std::unique_ptr<int8_t[]> patternSymbols; ///< PATTERN: symbols to pick
    std::unique_ptr<uint8_t[]> demodRel;      ///< Source: reliability
    std::unique_ptr<uint8_t[]> readyRel;      ///< Source: reliability out
    std::unique_ptr<uint8_t[]> syncRel;       ///< Source: syncword's, ring
    std::unique_ptr<softSymbol[]> symbolBuf;  ///< Source: symbols read

    BasebandInput input;                      ///< Baseband on its way in
    Correlator correlator;                    ///< Syncword correlator
    Synchronizer synchronizer;                ///< Syncword peak finder
    ClockRecovery clockRec;                   ///< Zero crossing clock recovery
    DevEstimator devEstimator;                ///< Symbol levels
    SequenceSupervisor sequence;              ///< MLSE: detector contract
    Iir<3> thresholdFilter;                   ///< Mean |sample|
    struct dcBlock dcBlock;                   ///< DcRemoval::BLOCK state
    const struct symbol_source_ops *source;   ///< Symbol source, or none
    void *sourcePriv;                         ///< Private data of the source
    struct symbolFormat streamFmt;            ///< Source: its stream

    size_t capacity;                          ///< Frame storage, in symbols
    size_t frameBytes;                        ///< Frame storage, in bytes
    size_t samplesPerSymbol;                  ///< Samples per symbol
    size_t samplePhase;   ///< Phase of the last sample within its symbol
    size_t readySymbols;  ///< Length of the frame delivered
    size_t firPos;        ///< Receive filter history position
    size_t symbolChunk;   ///< Source: symbols read at once, at most
    size_t symbolHead;    ///< Source: next symbol read to demodulate
    size_t symbolCount;   ///< Source: symbols read left to demodulate
    int32_t syncGate;     ///< Source: least syncword correlation
    uint32_t idleMs;      ///< Source: time without symbols, in ms
    uint32_t sampleCount; ///< Free-running sample counter
    uint32_t symbolBase;  ///< SYNC_PEAK: sample count of the next symbol
    uint32_t holdoff;     ///< Samples left before searching
    uint32_t dcCount;     ///< TRACK: samples in the DC estimate
    uint32_t dcFast;      ///< TRACK: samples of the running mean
    float dcEstimate;     ///< TRACK: DC estimate
    float symbolFrac;     ///< SYNC_PEAK: symbol centre past symbolBase
    float lastSymbol;     ///< SYNC_PEAK: value of the last symbol
    float foldPeriod;     ///< One phase turn, 0 when not folding
    float foldInverse;    ///< 1 / foldPeriod, 0 likewise
    float learntFold;     ///< Fold period of the last verified syncword
    float corrThreshold;  ///< Mean |sample|
    std::array<int16_t, 2 * HISTORY_SAMPLES> history;      ///< SYNC_PEAK
    std::array<int32_t, Synchronizer::MAX_SPS> peakCorr;   ///< SYNC_PEAK
    std::array<uint32_t, Synchronizer::MAX_SPS> phaseBits; ///< PATTERN
    uint32_t bestSample;   ///< PATTERN: sample of the best correlation
    int32_t bestCorr;      ///< PATTERN: best correlation
    float crossingError;   ///< CROSSING_LOOP: mean crossing error
    uint16_t frameIndex;   ///< Symbols of the frame received
    uint8_t samplingPoint; ///< ZERO_CROSSING: phase of the symbol centre
    uint8_t historyHead;   ///< SYNC_PEAK: oldest sample of the history
    uint8_t countdown;     ///< PICK, CROSSING_LOOP: samples to the next step
    uint8_t sinceSymbol;   ///< CROSSING_LOOP: samples since the last symbol
    uint8_t pattern;       ///< PATTERN: index of the pattern found
    uint8_t triggerPhase;  ///< PATTERN: sampling phase that found it
    uint8_t bestPhase;     ///< PATTERN: phase of the best correlation
    uint8_t missedSyncs;   ///< Missed syncs left before the lock is lost
    uint8_t pendingSync;   ///< Sync decision of a fixed frame
    uint8_t lastRel;       ///< Source: reliability of the last symbol
    uint8_t symbolFill;    ///< Source: symbols in the correlator, up to
                           ///< the syncword
    int8_t syncSign;       ///< Sign of the last correlation peak
    State state;           ///< Demodulator state
    bool newFrame;         ///< A frame is ready and not consumed
    bool folding;          ///< foldPeriod is not 0
    bool lastSyncValid;    ///< The last syncword trained the levels
    bool resetClockRec;    ///< ZERO_CROSSING: reset at the next symbol
    bool updateSampPoint;  ///< ZERO_CROSSING: update the sampling point
    bool sourceRunning;    ///< Source: started
};

} // namespace Modem

#endif // MODEM_DEMODULATOR_H
