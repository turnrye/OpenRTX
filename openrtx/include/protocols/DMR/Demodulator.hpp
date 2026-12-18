/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2009-2017 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_DEMODULATOR_H
#define DMR_DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/fir.hpp"
#include "core/iir.hpp"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/Constants.hpp"
#include "interfaces/symbolmodem.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DMR
{

/**
 * The 4FSK receiver of the software baseband: from the baseband of an FM
 * discriminator to the bits of each burst, a port of MMDVM's DMR receive
 * chain (IO.cpp root raised cosine filter, DMRDMORX.cpp
 * synchronisation and symbol decisions), GPL-2.0-or-later. It knows only
 * about syncs and the TDMA timing; what the bursts mean is the burst
 * decoder's.
 *
 * Input: 24 kHz, 5 samples per symbol, a positive sample a positive
 * deviation. The decision levels are taken from the syncs, so the amplitude
 * does not matter. Once a sync is found, a burst comes back at the same
 * place of every TDMA frame, 60 ms, or of every timeslot from a repeater,
 * and the bursts without a sync there are handed over too, until 13 frames
 * have gone without one.
 *
 * At 5 samples per symbol the sampling instants can be a tenth of a symbol
 * away from the symbol centres, which with a roll-off of 0.2 cost about 1%
 * of bit errors on a clean signal. Unlike MMDVM, the symbols are read
 * between the samples, at the correlation peak of the last sync, from a
 * parabola through the correlation at the samples around it.
 */
class Demodulator
{
public:
    static constexpr uint32_t SAMPLE_RATE = 24000; ///< Input rate, Hz.
    static constexpr size_t SAMPLES_PER_SYMBOL = SAMPLE_RATE / SYMBOL_RATE;
    static constexpr size_t SLOT_SAMPLES = SLOT_SYMBOLS * SAMPLES_PER_SYMBOL;

    /**
     * The transmissions looked for.
     */
    enum class Link : uint8_t {
        DIRECT,   ///< Mobile station syncs, a burst every 60 ms.
        REPEATER, ///< Base station syncs, a burst every 30 ms, after a CACH.
    };

    /**
     * What the receiver found.
     */
    struct Event {
        enum Type : uint8_t {
            BURST,                  ///< A burst.
            LOST,                   ///< No sync for too long: signal gone.
        } type;
        SyncKind sync;              ///< Sync found in the burst.
        int8_t slot;                ///< From the CACH, 0 for TS1, or -1.
        uint32_t sampleIndex;       ///< Sample count after its end.
        uint8_t burst[BURST_BYTES]; ///< Its bits.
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
     * Reset the receiver, its pending events included. The link and the
     * phase inversion are kept.
     */
    void reset();

    /**
     * Drop the synchronisation and look for a transmission on any timing.
     * Pending events are kept.
     */
    void unlock();

    /**
     * Turn the input over, for a receiver whose discriminator gives a
     * negative level for a positive deviation.
     *
     * @param invert: true to invert.
     */
    void invertPhase(const bool invert);

    /**
     * Select the transmissions looked for, dropping the synchronisation when
     * it changes.
     *
     * @param link: direct mode or a repeater's downlink.
     */
    void setLink(const Link link);

    /**
     * Get the samples taken since the last reset, to relate a burst to the
     * time it was received.
     *
     * @return the sample count, wrapping around.
     */
    uint32_t sampleCount() const
    {
        return sampleTotal;
    }

    /**
     * Tell whether the receiver is locked to a transmission.
     *
     * @return true from a sync until the synchronisation is lost.
     */
    bool locked() const
    {
        return isLocked;
    }

    /**
     * Process a block of samples. More than EVENTS events pending drop the
     * oldest: take them at least every 3840 samples.
     *
     * @param samples: the samples.
     * @param count: number of samples.
     */
    void process(const int16_t *samples, const size_t count);

    /**
     * Take received symbols in place of samples, from a physical layer
     * outside the MCU (interfaces/symbolmodem.h) that filters and times
     * them: each symbol is held for a symbol's samples, with no receive
     * filter or DC estimate. A break in the stream ends a lock, and an empty
     * symbol stands for no time. Once fed symbols, the demodulator takes
     * nothing else until reset().
     *
     * @param symbols: received symbols, the outer level about format.outer.
     * @param count: number of symbols.
     * @param outer: soft value of an outer symbol.
     */
    void symbols(const struct softSymbol *symbols, const size_t count,
                 const int16_t outer);

    /**
     * Take the oldest pending event.
     *
     * @param ev: the event, written only if there is one.
     * @return true if an event was taken.
     */
    bool popEvent(Event &ev);

    static constexpr size_t FILTER_TAPS = 41; ///< Taps of the receive filter.

private:
    /**
     * Remove the DC offset of a sample and filter it.
     */
    int16_t filter(const int16_t raw);

    /**
     * Look for a sync ending at the current sample, keeping the one that
     * correlates best in this frame and the decision levels it gives.
     *
     * @param first: true when not locked yet.
     */
    void correlateSync(const bool first);

    /**
     * Correlate the samples of a sync with its pattern, and take decision
     * levels from them.
     *
     * @param start: position of the sample of the first sync symbol.
     * @param pattern: sync symbol signs.
     * @param c: centre level.
     * @param t: +1/+3 decision threshold, from the centre.
     * @return the correlation.
     */
    int32_t syncLevels(const size_t start, const uint32_t pattern, int16_t &c,
                       int16_t &t) const;

    /**
     * Check the bits of a sync against its pattern.
     */
    bool syncBitsOk(const size_t start, const uint64_t expected,
                    const int16_t c, const int16_t t) const;

    /**
     * Correlate the samples of a sync, ending at a position, with a pattern.
     */
    int32_t correlate(const size_t last, const uint32_t pattern) const;

    /**
     * Estimate where the correlation peak of the last sync falls between
     * samples.
     *
     * @return its offset, in 1/256 of a sample, -128 to 128.
     */
    int16_t estimateTiming() const;

    /**
     * Turn samples of the history into bits with given decision levels.
     *
     * @param start: position of the first sample.
     * @param count: number of symbols.
     * @param bits: output bits.
     * @param offset: position of the first output bit.
     * @param centre: centre level.
     * @param threshold: +1/+3 decision threshold, from the centre.
     * @param timing: offset of the symbol centres from the samples, 1/256 of
     * a sample: the symbols are read by quadratic interpolation.
     */
    void samplesToBits(size_t start, const size_t count, uint8_t *bits,
                       const size_t offset, const int16_t centre,
                       const int16_t threshold, const int16_t timing) const;

    /**
     * Hand over the burst ending at the current sample.
     */
    void endOfBurst();

    /**
     * Timeslot of a repeater burst, from its CACH checked against the
     * alternation of the timeslots.
     */
    int8_t burstSlot(const uint8_t *cach);

    /**
     * Queue an event, dropping the oldest when the queue is full.
     */
    void pushEvent(const Event &ev);

    /**
     * Sync found in the frame being received.
     */
    enum class Control : uint8_t { NONE, VOICE, DATA };

    static constexpr size_t FRAME_SAMPLES = FRAME_SYMBOLS * SAMPLES_PER_SYMBOL;
    static constexpr size_t EVENTS = 4;     ///< Capacity of the queue.
    static constexpr size_t LEVELS = 4;     ///< Syncs the levels average.
    static constexpr uint8_t MAX_LOST = 13; ///< Frames without a sync.

    static const std::array<int16_t, FILTER_TAPS> RX_FILTER;
    static const std::array<float, 2> DC_NUM; ///< DC estimate, numerator.
    static const std::array<float, 2> DC_DEN; ///< DC estimate, denominator.

    Fir<int16_t, FILTER_TAPS, int16_t, int32_t> rxFilter; ///< Matched filter.
    Iir<2> dcFilter;                                      ///< DC estimate.

    std::array<int16_t, FRAME_SAMPLES> buffer;      ///< History, a TDMA frame.
    std::array<uint32_t, SAMPLES_PER_SYMBOL> signs; ///< Signs, per phase.
    std::array<Event, EVENTS> events;               ///< Event queue.
    std::array<int16_t, LEVELS> centre;             ///< Last centre levels.
    std::array<int16_t, LEVELS> threshold;          ///< Last thresholds.

    // Receiver state.
    uint64_t dataSync;    ///< Data sync looked for.
    uint64_t voiceSync;   ///< Voice sync looked for.
    uint32_t dataSigns;   ///< Signs of the data sync.
    uint32_t voiceSigns;  ///< Signs of the voice sync.
    uint32_t syncPattern; ///< Signs of the last sync found.
    uint32_t sampleTotal; ///< Samples processed.
    int32_t maxCorr;      ///< Best correlation in this frame.
    uint16_t dataPtr;     ///< Current position in the history.
    uint16_t syncPtr;     ///< End of the last sync.
    uint16_t endPtr;      ///< One sample after the end of the burst.
    int16_t timing;       ///< Symbol timing offset, 1/256 sample.
    Link link;            ///< Transmissions looked for.
    Control control;      ///< Sync found in the current frame.
    int8_t lastSlot;      ///< Timeslot of the last burst, or -1.
    uint8_t slotMismatch; ///< CACHs in a row against the alternation.
    uint8_t bitPtr;       ///< Current sampling phase.
    uint8_t lostCount;    ///< Frames since the last sync.
    uint8_t levelPtr;     ///< Position in centre and threshold.
    uint8_t eventHead;    ///< Oldest event.
    uint8_t eventCount;   ///< Events queued.
    bool inverted;        ///< Input turned over.
    bool fromSymbols;     ///< Fed symbols, not samples.
    bool isLocked;        ///< Locked to a transmission.
    bool haveEnd;         ///< endPtr is valid.
};

} // namespace DMR

#endif // DMR_DEMODULATOR_H
