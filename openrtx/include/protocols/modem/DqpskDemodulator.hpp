/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_DQPSK_DEMODULATOR_H
#define MODEM_DQPSK_DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "calibration/calibInfo_DQPSK.h"
#include "protocols/modem/DiffPhaseFrontEnd.hpp"
#include "protocols/modem/MlseDetector.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace Modem
{

/**
 * Demodulator for pi/4-DQPSK at 18000 symbols per second received through
 * an FM discriminator sampled at 48 kHz: front end, symbol timing, removal
 * of the discriminator's mean, and the sequence detector. It knows nothing
 * of frames and gives soft bits.
 *
 * Two ways of following the signal are offered. A continuous signal (a
 * base station) is acquired once and then tracked. A channel of separate
 * bursts from different transmitters (direct mode) is watched for bursts,
 * each of which is detected on its own timing; what lies between gives
 * erased soft bits, so that the bit clock runs on.
 */
class DqpskDemodulator
{
public:
    /**
     * How the signal is followed.
     */
    enum class Timing : uint8_t {
        CONTINUOUS, ///< Acquire once, then track.
        BURST,      ///< Find and detect each burst on its own.
    };

    /**
     * Constructor.
     */
    DqpskDemodulator();

    /**
     * Destructor.
     */
    ~DqpskDemodulator();

    /**
     * Allocate the working memory and start searching for a signal.
     *
     * @param calibration: receiver calibration; it must outlive this object.
     * @param timing: how the signal is followed.
     */
    void init(const struct dqpskCalibration &calibration, const Timing timing);

    /**
     * Free the working memory.
     */
    void terminate();

    /**
     * Forget the signal and search again, as after a change of frequency.
     * What the detector learnt about the receiver is kept.
     */
    void reset();

    /**
     * Process a block of discriminator samples.
     *
     * @param in: samples at SAMPLE_RATE.
     * @param len: number of samples.
     * @param soft: output soft bits, above zero for a 1; room for
     * softCapacity(len) values is needed.
     * @return number of soft bits written.
     */
    size_t process(const int16_t *in, const size_t len, int8_t *soft);

    /**
     * Tell the demodulator that what it gives decodes: it then holds on to
     * its timing through a stretch of poor signal. A continuous signal not
     * confirmed for a second and a half is searched for again: the timing may be
     * held on a signal that jumped, with nothing decoding. With burst timing
     * what the detector learnt of the bursts is kept while they decode.
     */
    void signalOk();

    /**
     * @return true while symbols are detected.
     */
    bool locked() const
    {
        return state == State::TRACK;
    }

    /**
     * Mean of the discriminator output: the receiver's own bias plus the
     * carrier offset.
     *
     * @return mean in Hz.
     */
    int32_t meanHz() const;

    /**
     * How far behind the input the soft bits are: what a transmitter timed
     * by the received signal needs. With burst timing the bits between the
     * bursts keep the timing of the last one.
     *
     * @param bits: soft bits back from the ones that come next.
     * @return samples at SAMPLE_RATE from the start of the symbol of those
     * bits to the last sample given to process().
     */
    int32_t lag(const int32_t bits) const;

    /**
     * Carrier offset of the received signal. The mean of the discriminator
     * does not give it, as a receiver adds a bias of its own there. What
     * does is the IF filter: off its centre it distorts the two sidebands
     * differently, and the symbols then fit a table made at that offset
     * better than the centred one. The estimate comes from comparing the
     * fit of the three calibration tables.
     *
     * @param hz: offset in Hz, above zero when the signal is above the tuned
     * frequency; limited to the span of the tables.
     * @return true when hz is a new estimate, made since the last call.
     */
    bool carrierOffset(int32_t &hz);

    /**
     * @return mean squared error of the detected symbols.
     */
    uint32_t residual() const
    {
        return detector.meanResidual();
    }

    /**
     * @return number of times a signal, or a burst, was acquired.
     */
    uint32_t acquisitions() const
    {
        return acquired;
    }

    /**
     * @return symbol timing, in front end samples modulo a symbol.
     */
    uint8_t timingPhase() const
    {
        return static_cast<uint8_t>(nextSymbol % SYMBOL_SAMPLES);
    }

    /**
     * @param len: number of input samples.
     * @return largest number of soft bits process() writes for them.
     */
    static constexpr size_t softCapacity(const size_t len)
    {
        return 2
             * ((len * DiffPhaseFrontEnd::INTERPOLATION) / SYMBOL_SAMPLES
                + BURST_BACKLOG + BURST_WINDOW);
    }

    static constexpr uint32_t SAMPLE_RATE = 48000; ///< Input rate, Hz.
    static constexpr uint32_t SYMBOL_RATE = 18000; ///< Symbols per second.

private:
    enum class State : uint8_t {
        ACQUIRE, ///< Searching for a signal and its timing.
        TRACK,   ///< Detecting symbols.
    };

    /**
     * How a detected symbol fits the table.
     */
    struct symbolFit {
        uint16_t residual; ///< Squared error, a sixteenth of the detector's.
        int16_t error;     ///< Mean error of its two observations.
        bool outer;        ///< It is one of the two larger phase changes.
    };

    /**
     * Phase change over half a symbol.
     *
     * @param start: sample the symbol starts at.
     * @param half: 0 for the first half, 1 for the second.
     * @return phase change less the mean, 2 pi = 65536.
     */
    int16_t observe(const uint32_t start, const unsigned half) const;

    /**
     * Run the detector, from a reset, over a stretch of symbols and give
     * their soft bits.
     *
     * @param start: first sample of the stretch.
     * @param count: number of symbols.
     * @param soft: where to write soft bits.
     * @param skip: number of leading symbols whose soft bits are dropped.
     * @return number of soft bits written.
     */
    size_t detectWindow(const uint32_t start, const size_t count, int8_t *soft,
                        const size_t skip);

    /**
     * Run the detector, from a reset and with its table held, over a
     * stretch of symbols to see how well they fit.
     *
     * @param start: first sample of the stretch.
     * @param count: number of symbols.
     * @param from: first detected symbol that is scored.
     * @param meanError: if not nullptr, mean of the error of the scored
     * symbols per half symbol, in phase units of the front end.
     * @return mean squared error of the scored symbols.
     */
    uint32_t scoreWindow(const uint32_t start, const size_t count,
                         const size_t from, int32_t *meanError);

    /**
     * Search the window at the start of the buffered samples.
     *
     * @param soft: where to write the soft bits of the window.
     * @return number of soft bits written: those of the window, or as many
     * of no value when no signal was found, so that time goes on for who
     * reads them.
     */
    size_t acquire(int8_t *soft);

    /**
     * Soft bits of no value for a stretch without a signal.
     *
     * @param soft: where to write them.
     * @param samples: length of the stretch, in front end samples.
     * @return number of soft bits written.
     */
    static size_t silence(int8_t *soft, const uint32_t samples);

    /**
     * Detect the symbols that the buffered samples complete.
     *
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t track(int8_t *soft);

    /**
     * Take in a detected symbol: mean, timing and lock supervision.
     *
     * @param symbol: the detector's output.
     */
    void supervise(const struct mlseSymbol &symbol);

    /**
     * Add a detected symbol to the comparison of the calibration tables.
     *
     * @param pattern: pattern of the symbol.
     * @param at: sample the symbol starts at.
     */
    void estimateOffset(const uint16_t pattern, const uint32_t at);

    /**
     * Watch the buffered samples for bursts and detect those that ended.
     *
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t scanBursts(int8_t *soft);

    /**
     * Run the detector, from a reset and with its table held, over a
     * stretch of symbols and give the fit of each.
     *
     * @param start: first sample of the stretch.
     * @param count: number of symbols.
     * @param fit: output, count entries.
     */
    void profileWindow(const uint32_t start, const size_t count,
                       struct symbolFit *fit);

    /**
     * Where a burst lies in a stretch of symbols, and how well it fits.
     */
    struct burstFit {
        uint32_t residual;  ///< Mean squared error of its symbols.
        uint32_t worst;     ///< The same, of the worst part of it.
        uint32_t start;     ///< Sample the burst and its margin start at.
        int32_t correction; ///< Error of the mean per half symbol.
        uint16_t outer;     ///< Symbols with the larger phase changes.
        uint8_t tau;        ///< Timing the fit was made at.
    };

    /**
     * Look for a burst in a stretch of symbols at one timing.
     *
     * @param first: first sample of the stretch.
     * @param count: number of symbols.
     * @return the best place for a burst.
     */
    struct burstFit fitBurst(const uint32_t first, const size_t count);

    /**
     * Take a detected burst out of the sums of the watch, so that the next
     * one shows on its own.
     *
     * @param end: sample the burst ended at.
     */
    void forgetBurst(const uint32_t end);

    /**
     * Look for a burst in a stretch of symbols and, if there is one, detect
     * it. The search starts from the mean the caller has set.
     *
     * @param first: first sample of the stretch.
     * @param count: number of symbols.
     * @param anyTiming: try every timing, not only that of the last burst
     * and the ones next to it.
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t searchBurst(const uint32_t first, const size_t count,
                       const bool anyTiming, int8_t *soft);

    /**
     * Detect the burst that set the watch off.
     *
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t detectBurst(int8_t *soft);

    /**
     * Detect a burst in the next slot of a transmitter heard before.
     *
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t detectSlot(int8_t *soft);

    /**
     * Write erased soft bits up to a sample, to keep the bit clock.
     *
     * @param upTo: sample to fill up to.
     * @param soft: where to write soft bits.
     * @return number of soft bits written.
     */
    size_t fillGap(const uint32_t upTo, int8_t *soft);

    static constexpr size_t SYMBOL_SAMPLES = 8; ///< At the front end output.
    static constexpr size_t HALF_SAMPLES = SYMBOL_SAMPLES / 2;
    static constexpr size_t RING = 8192;        ///< Phase samples kept.
    static constexpr size_t CHUNK = 256;        ///< Input samples at a time.
    static constexpr size_t ACQ_SYMBOLS = 192;  ///< Search length.
    static constexpr unsigned MEAN_SHIFT = 9;   ///< Mean loop gain, 2^-n.
    static constexpr uint32_t ACQ_RESIDUAL_MAX = 60000; ///< Else no signal.
    static constexpr size_t ACQ_LOOK = 64;           ///< Short look, symbols.
    static constexpr uint32_t ACQ_LOOK_STEP = 2;     ///< Timings it skips.
    static constexpr uint32_t ACQ_LOOK_MAX = 120000; ///< Else surely none.
    static constexpr uint32_t LOSS_RESIDUAL = 60000; ///< Poor signal.
    static constexpr uint32_t TIMING_WINDOW = 512;   ///< Symbols a decision.
    static constexpr uint32_t OFFSET_WINDOW = 9000;  ///< Symbols an estimate.
    static constexpr int64_t OFFSET_GAIN_ONE = 256;  ///< offsetGainQ8 of 1.
    static constexpr uint32_t LOSS_SYMBOLS = 18000;  ///< Poor before a search.
    static constexpr uint32_t QUIET_SYMBOLS = 27000; ///< Without signalOk()
                                                     ///< before a search.

    static constexpr size_t BURST_SUM = 232;    ///< Symbols the watch sums.
    static constexpr size_t BURST_LENGTH = 235; ///< Longest burst, symbols.
    static constexpr size_t BURST_PERIOD = 255; ///< Symbols of a time slot.
    static constexpr uint8_t BURST_SLOTS = 76;  ///< Slots looked into after.
    static constexpr size_t BURST_MARGIN = 4;   ///< Detected either side.
    static constexpr size_t BURST_SLACK = 8;    ///< Searched beyond a burst.
    static constexpr size_t BURST_BEFORE = 380; ///< Searched before a trigger.
    static constexpr size_t BURST_EDGE = 2;     ///< Ramps, left unscored.
    static constexpr size_t BURST_WINDOW = BURST_BEFORE + BURST_LENGTH
                                         + BURST_SLACK;
    static constexpr size_t BURST_WAIT = BURST_LENGTH + BURST_SLACK
                                       + MlseDetector::LATENCY + 2;
    static constexpr int32_t BURST_THRESHOLD = 5200; ///< Of the phasor sum.
    static constexpr uint32_t BURST_RESIDUAL_FAR = 120000; ///< No other timing.
    static constexpr uint32_t BURST_RESIDUAL_NONE = 400000; ///< This is noise.
    static constexpr uint32_t BURST_RESIDUAL_MAX = 80000;   ///< Else no burst.
    static constexpr uint32_t BURST_RESIDUAL_GOOD = 55000;  ///< Timing found.
    static constexpr uint32_t BURST_PART_MAX = 100000;      ///< Of any part.
    static constexpr size_t BURST_PARTS = 4;        ///< Parts looked at.
    static constexpr uint16_t BURST_OUTER_MIN = 58; ///< Of a burst's symbols.
    static constexpr uint8_t BURST_UNPROVEN = 36;   ///< Not decoding: relearn.
    static constexpr size_t BURST_HOLD = BURST_WINDOW + BURST_WAIT;
    static constexpr size_t BURST_BACKLOG = BURST_HOLD + 64;

    /**
     * State of the watch for bursts. Four times the phase change of a
     * pi/4-DQPSK symbol is always pi, so its phasor summed over the length
     * of a burst is large where a burst is and at the right timing, and
     * only there. The phase change is a guess made without knowing the
     * neighbouring symbols, by weights from the calibration, and so the sum
     * is far from what a clean signal would give: it only tells that there
     * is something for the detector to look at.
     */
    struct burstWatch {
        std::array<int8_t, 256> cosine; ///< A turn of cosine, full scale 127.
        std::array<int32_t, SYMBOL_SAMPLES> sumCos; ///< Sums, per timing.
        std::array<int32_t, SYMBOL_SAMPLES> sumSin;
        std::array<uint8_t, BURST_SUM * SYMBOL_SAMPLES> angle; ///< Summed.
        std::array<uint8_t, BURST_SUM> used; ///< Angles that are in the sums.
        std::array<uint8_t, BURST_SUM> kept; ///< Scratch of forgetBurst().
        uint32_t scanned;                    ///< Samples the watch has seen.
        uint32_t emitted;                    ///< Sample the soft bits reach.
        uint32_t triggerAt; ///< Sample at which the sum went over.
        uint32_t slotAt;    ///< Sample the next slot's burst would start at.
        int32_t slotMean;   ///< Mean per half symbol of the last burst.
        uint8_t slots;      ///< Slots still to look into without a trigger.
        uint8_t priorShift; ///< Speed the mean follows at, slower in time.
        int32_t prior;      ///< Mean per half symbol, over the long run.
        uint8_t timing;     ///< Timing of the last burst.
        uint8_t bestTiming; ///< Timing at which the sum was largest.
        int64_t bestSize;   ///< That largest sum, squared.
        bool pending;       ///< A burst waits for its end.
        bool again;         ///< The search goes on after a stretch without.
        uint8_t unproven;   ///< Bursts detected since signalOk().
        std::array<struct symbolFit, BURST_WINDOW> fit; ///< Scratch.
    };

    int32_t biasHalf;                         ///< Calibrated mean.
    const struct dqpskCalibration *cal;       ///< Receiver calibration.
    DiffPhaseFrontEnd frontEnd;               ///< Samples to phase.
    MlseDetector detector;                    ///< Phase to symbols.
    std::unique_ptr<int32_t[]> phase;         ///< Phase samples, a ring.
    std::unique_ptr<struct burstWatch> watch; ///< Only for bursts.
    std::array<uint32_t, 32> starts; ///< Start sample of recent symbols.
    uint64_t timingSum[3];           ///< Error early, on time and late.
    uint64_t offsetSum[3];           ///< Error below, centred and above.
    uint32_t offsetCount;            ///< Symbols in the offset sums.
    int32_t offsetHz;                ///< Last carrier offset estimate.
    uint32_t written;                ///< Phase samples received.
    uint32_t nextSymbol;             ///< Sample the next symbol starts at.
    uint32_t symbols;                ///< Symbols given to the detector.
    uint32_t acquired;               ///< Acquisitions so far.
    uint32_t poor;                   ///< Symbols since the signal was good.
    uint32_t quiet;                  ///< Symbols since signalOk().
    uint32_t timingCount;            ///< Symbols in the timing sums.
    int32_t meanHalf;                ///< Phase mean per half symbol.
    Timing timing;                   ///< How the signal is followed.
    State state;                     ///< Searching or detecting.
    bool offsetNew;                  ///< offsetHz was not read yet.
};

} /* Modem */

#endif /* MODEM_DQPSK_DEMODULATOR_H */
