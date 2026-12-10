/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_PROFILE_H
#define MODEM_PROFILE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace Modem
{

/**
 * Where the modem takes its samples from.
 */
enum class Input : uint8_t {
    DISCRIMINATOR, ///< Flat FM discriminator output
    AUDIO,         ///< De-emphasised, filtered voice audio
};

/**
 * How the modem turns the filtered baseband into symbols.
 */
enum class Detector : uint8_t {
    SAMPLE_SLICE, ///< Sample at the symbol centre, slice into levels
    DIFF_PHASE,   ///< Phase change over each symbol, folded into a turn
    AFSK,         ///< Tone pair demodulation, on audio
    NONE,         ///< No modem: analogue
};

/**
 * Shape of the transmitted pulse.
 */
enum class Pulse : uint8_t {
    RRC,           ///< Root raised cosine: Nyquist with its matched filter
    RAISED_COSINE, ///< Raised cosine: Nyquist
    GAUSSIAN,      ///< Gaussian: intersymbol interference by design
};

/**
 * Line code between the detector and the frame bits.
 */
enum class LineCode : uint8_t {
    NRZ,        ///< One symbol is its bits
    NRZI,       ///< A bit is a change of level, or none
    MANCHESTER, ///< A bit is a pair of half symbols
};

/**
 * How the discriminator DC offset is removed.
 */
enum class DcRemoval : uint8_t {
    BLOCK, ///< DC blocking filter of core/dsp.h
    TRACK, ///< Running mean, then a slow one-pole tracker
};

/**
 * How the symbol timing is estimated.
 */
enum class Timing : uint8_t {
    ZERO_CROSSING, ///< Sampling phase from the zero crossing energy
    SYNC_PEAK,     ///< Fractional timing from the frame sync correlation
    CROSSING_LOOP, ///< Symbol clock stepped by the zero crossings
};

/**
 * What the engine does when the synchroniser finds a syncword.
 */
enum class Acquire : uint8_t {
    VERIFY,  ///< Slice the syncword out of the correlator, lock if exact
    TRUST,   ///< Lock at once; the next syncword confirms the lock
    PATTERN, ///< Match the hard bits of each phase, then pick the phase
};

/**
 * Equaliser or sequence detector after the detector.
 */
enum class Equaliser : uint8_t {
    NONE,   ///< No equalisation
    LINEAR, ///< Linear equaliser, equaliserTaps taps
    MLSE,   ///< Sequence detector on a learned context table
};

/**
 * A bit pattern that Acquire::PATTERN looks for in the hard bits of each
 * sampling phase.
 */
struct syncPattern {
    uint32_t bits;     ///< Pattern, its last bit in bit 0
    uint8_t length;    ///< Bits of the pattern, up to 32
    uint8_t maxErrors; ///< Bit errors allowed in a match
};

/**
 * What a mode tells the modem engine about its physical layer. Constant,
 * one per mode, in flash. The descriptive fields (input, pulse, IF
 * bandwidth, deviation, line code, slots) are read by the layers around
 * the engine: the radio driver maps the IF bandwidth to its filters and
 * can refuse a profile it cannot receive.
 *
 * The receive filter is the mode's own function, so that its length is a
 * constant the compiler builds the loop for: it gets the last rxTapsLen
 * samples, newest first, and returns the filter output, accumulated from
 * the newest sample to the oldest. Fir<>::dot() of core/fir.hpp does it.
 *
 * trackGain is the timing correction, in samples, of a unit Gardner error
 * between syncwords (negative, against the error), 0 for none; the tracker
 * reads the half-way sample at five samples per symbol.
 *
 * Detector::DIFF_PHASE receives a phase modulation (P25 CQPSK) through an
 * FM discriminator. The receive filter integrates the discriminator over a
 * symbol, which gives the phase change of the symbol, and the engine folds
 * it into one turn of carrier phase centred on zero: a phase step beyond
 * half a turn comes out of the discriminator a whole turn off. phaseTurn is
 * that turn in units of the outer symbol level, so the fold starts once the
 * levels are known. The symbols are then sliced into levels as with
 * SAMPLE_SLICE.
 *
 * Acquire::PATTERN keeps a register of the hard bits of every sampling
 * phase and compares it with the patterns, the first first. On a match it
 * picks the sampling phase over one symbol by correlating the last
 * syncSymbols bits of the pattern, which is at least that long, and calls
 * demod_ops::acquired(). It goes with Timing::CROSSING_LOOP, which reads a
 * symbol every samplesPerSymbol samples and moves that instant by a sample
 * when the mean distance of the zero crossings from the middle between two
 * symbols, filtered with the gain trackGain, passes 0.6 samples, and with
 * a mode that frames the symbols itself through demod_ops::stream(). The
 * engine builds them only on a target that defines CONFIG_MODEM_PATTERN.
 *
 * C++14 has no designated initializers: a profile lists its values in the
 * order of the fields, one per line with the field's name in a comment.
 */
struct modemProfile {
    float (*rxFilter)(const float *hist); ///< Receive filter, see below
    const struct syncPattern *patterns;   ///< Acquire::PATTERN patterns
    const int8_t *sync;       ///< Acquisition syncword, one symbol per element

    uint32_t sampleRate;      ///< Baseband sample rate, in Hz
    uint32_t symbolRate;      ///< Symbol rate, in symbols per second
    uint32_t deviation;       ///< Outer symbol deviation, in Hz
    uint32_t ifBandwidth;     ///< IF bandwidth to receive with, in Hz
    float syncThreshold;      ///< Sync trigger, times the mean |sample|
    float trackGain;          ///< SYNC_PEAK or CROSSING_LOOP: see below
    float phaseTurn;          ///< DIFF_PHASE: a turn in outer levels

    uint16_t rxTapsLen;       ///< Number of receive filter taps
    uint16_t frameSymbols;    ///< Frame length; 0 when demod_ops tells it
    uint16_t maxFrameSymbols; ///< Frame storage allocated at init

    uint8_t syncSymbols;      ///< Syncword length, in symbols
    uint8_t levels;           ///< Symbol levels: 2 or 4
    uint8_t softBytes;        ///< Bytes of soft information per symbol
    uint8_t lockLoss;         ///< Missed syncs in a row that lose a lock
    uint8_t slots;            ///< 1 for FDMA, n for TDMA(n)
    uint8_t equaliserTaps;    ///< Taps of a linear equaliser
    uint8_t patternCount;     ///< Patterns of Acquire::PATTERN

    Input input;              ///< Sample source
    Detector detector;        ///< Symbol detector
    Pulse pulse;              ///< Transmitted pulse shape
    LineCode lineCode;        ///< Line code
    DcRemoval dcRemoval;      ///< DC removal
    Timing timing;            ///< Symbol timing estimator
    Acquire acquire;          ///< Acquisition policy
    Equaliser equaliser;      ///< Equaliser strategy
    bool bipolarSync;         ///< The inverted syncword is a syncword too
};

/**
 * Symbol levels as estimated by the engine, offsets included.
 */
struct modemLevels {
    int32_t outerPos; ///< Positive outer symbol level
    int32_t outerNeg; ///< Negative outer symbol level
    int32_t zero;     ///< Zero offset
};

/**
 * Flags returned by demod_ops::syncCheck().
 */
enum syncCheckFlags : uint8_t {
    SYNC_LEVELS = 0x01, ///< Good enough to train the levels and the timing
    SYNC_LOCK = 0x02,   ///< Counts as a sync for the lock
    SYNC_END = 0x04,    ///< End of transmission: drop the lock after it
};

/**
 * Flags returned by demod_ops::stream().
 */
enum streamFlags : uint8_t {
    STREAM_LEVELS = 0x01, ///< Train the levels on the symbols so far
    STREAM_UNLOCK = 0x02, ///< Drop the lock
};

/**
 * Length of the frame being received, as demod_ops::frameLength() knows it.
 */
struct frameStatus {
    uint16_t symbols; ///< Frame length in symbols, 0 when not known yet
    bool deliver;     ///< Deliver the frame when complete, or follow it only
    bool abort;       ///< The frame cannot be delimited: drop the lock
};

/**
 * The mode hooks of the modem engine. Every hook gets the private pointer
 * given to the engine.
 */
struct demod_ops {
    /**
     * Slice a symbol: decide its bits and write its soft information.
     *
     * @param priv: mode private data.
     * @param value: filtered baseband at the symbol centre.
     * @param levels: current symbol levels.
     * @param soft: where the symbol's softBytes bytes go.
     * @return the symbol bits, most significant first in the frame.
     */
    uint8_t (*slice)(void *priv, float value, const struct modemLevels *levels,
                     uint8_t *soft);

    /**
     * Check the syncword at the start of a frame, once it is in.
     *
     * @param priv: mode private data.
     * @param frame: frame starting with the syncword.
     * @return a combination of syncCheckFlags.
     */
    uint8_t (*syncCheck)(void *priv, const uint8_t *frame);

    /**
     * Tell the length of a variable-length frame. Called after each symbol
     * stored, unless the profile gives a fixed frame length.
     *
     * @param priv: mode private data.
     * @param frame: frame being received.
     * @param soft: its soft information.
     * @param symbols: symbols received so far.
     * @return what is known of the frame.
     */
    struct frameStatus (*frameLength)(void *priv, const uint8_t *frame,
                                      const uint8_t *soft, size_t symbols);

    /**
     * Forget the frame being received: the lock is lost. May be NULL.
     *
     * @param priv: mode private data.
     */
    void (*unlock)(void *priv);

    /**
     * Forget everything, delivered frames included: the engine is reset.
     * May be NULL.
     *
     * @param priv: mode private data.
     */
    void (*reset)(void *priv);

    /**
     * Acquire::PATTERN found a pattern and picked the sampling phase: the
     * lock is taken. May be NULL.
     *
     * @param priv: mode private data.
     * @param pattern: index of the pattern in the profile.
     * @param bits: hard bits of the phase that matched, the last in bit 0.
     */
    void (*acquired)(void *priv, size_t pattern, uint32_t bits);

    /**
     * Take a symbol of a stream the mode frames itself. When set, the
     * engine stores no frame and calls neither slice(), syncCheck() nor
     * frameLength(); the symbol levels have the symbol in already.
     *
     * @param priv: mode private data.
     * @param value: filtered baseband at the symbol centre.
     * @param levels: current symbol levels.
     * @return a combination of streamFlags.
     */
    uint8_t (*stream)(void *priv, float value,
                      const struct modemLevels *levels);
};

struct mlseSymbol;

/**
 * The hooks of the sequence detector of an Equaliser::MLSE profile. Every
 * hook gets the detector's context. When they are called is the engine's
 * business, see SequenceSupervisor.
 */
struct seqdet_ops {
    /**
     * Forget the received signal, keep what the table learnt.
     *
     * @param ctx: the detector.
     */
    void (*reset)(void *ctx);

    /**
     * Load the calibration again, dropping what the table learnt.
     *
     * @param ctx: the detector.
     */
    void (*reload)(void *ctx);

    /**
     * Take the two observations of a symbol.
     *
     * @param ctx: the detector.
     * @param first: observation over the first half of the symbol.
     * @param second: observation over the second half.
     * @param out: the symbol decided, a fixed latency back.
     * @return true when out was written.
     */
    bool (*step)(void *ctx, int16_t first, int16_t second,
                 struct mlseSymbol *out);
};

} // namespace Modem

#endif // MODEM_PROFILE_H
