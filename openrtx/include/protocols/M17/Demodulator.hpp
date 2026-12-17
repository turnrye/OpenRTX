/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DEMODULATOR_H
#define DEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/M17/Constants.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/ModemProfile.hpp"

namespace M17
{

/**
 * M17 demodulator: the modem engine with the M17 profile, delivering
 * 40 ms frames that start with their syncword.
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
     * Allocate buffers for baseband signal sampling and initialise
     * demodulator.
     */
    void init();

    /**
     * Shutdown demodulator and deallocate data buffers.
     */
    void terminate();

    /**
     * Starts the sampling of the baseband signal in a double buffer.
     */
    void startBasebandSampling();

    /**
     * Stops the sampling of the baseband signal in a double buffer.
     */
    void stopBasebandSampling();

    /**
     * Returns the a frame decoded from the baseband signal.
     *
     * @return reference to the internal data structure containing the last
     * decoded frame.
     */
    const frame_t &getFrame();

    /**
     * Get the soft bits of the last demodulated frame, one per coded bit and
     * parallel to the frame returned by getFrame(): 0x0000 is a confident 0,
     * 0xFFFF a confident 1. Valid for the same lifetime as getFrame(), and
     * like getFrame() marks the frame as read.
     *
     * @return reference to the soft bits of the latest demodulated frame.
     */
    const softFrame_t &getSoftFrame();

    /**
     * Get the reliability of the symbols of the last demodulated frame,
     * from a symbol source: one byte per symbol, 0 erased to
     * SYMBOL_RELIABLE sure.
     *
     * @return the reliabilities, or nullptr on the baseband.
     */
    const uint8_t *getReliability() const;

    /**
     * Demodulates data from the ADC and fills the idle frame.
     * Everytime this function is called a whole ADC buffer is consumed.
     *
     * @param invertPhase: invert the phase of the baseband signal before
     * decoding.
     * @return true if a new frame has been fully decoded.
     */
    bool update(const bool invertPhase = false);

    /**
     * Process a single baseband sample through the demodulation chain.
     *
     * @param rawSample: signed 16-bit baseband sample.
     * @param invertPhase: invert the phase of the sample before decoding.
     * @return true if a new frame has been fully decoded and not yet read
     * with getFrame() or getSoftFrame().
     */
    bool sample(int16_t rawSample, bool invertPhase = false);

    /**
     * @return true if a demodulator is locked on an M17 stream.
     */
    bool isLocked();

    /**
     * Reset the demodulator, every estimator included, as after a retune.
     */
    void reset();

    /**
     * @return the physical layer of the mode, for the layers around the
     * demodulator.
     */
    static const struct Modem::modemProfile &profile();

private:
    /**
     * demod_ops::slice: slice an M17 symbol into its two bits and their
     * soft values.
     */
    static uint8_t slice(void *priv, float value,
                         const struct Modem::modemLevels *levels,
                         uint8_t *soft);

    /**
     * demod_ops::syncCheck: check the syncword of a frame.
     */
    static uint8_t syncCheck(void *priv, const uint8_t *frame);

    /**
     * Slice a sample into its symbol.
     *
     * @param sample: baseband sample at the sampling point.
     * @param levels: symbol levels.
     * @return the symbol.
     */
    static int8_t hardSlice(const int16_t sample,
                            const struct Modem::modemLevels &levels);

    /**
     * Slice a sample into the two soft bits of its symbol, in the order of
     * its coded bits: +3 = 01, +1 = 00, -1 = 10, -3 = 11. The first bit is
     * the sign, decided at zero. The second is 1 only for an outer symbol,
     * so it is decided at hardSlice()'s threshold between the inner and the
     * outer level, two thirds of the outer level. Its confidence is
     * measured from that threshold rather than from zero, because a sample
     * on the threshold is as likely an inner symbol as an outer one. Both
     * bits take their 0/1 decision from hardSlice() and are fully confident
     * from the nearest symbol level on.
     *
     * @param sample: baseband sample at the sampling point.
     * @param levels: symbol levels.
     * @return the soft bits, 0x0000 a confident 0 and 0xFFFF a confident 1.
     */
    static std::array<uint16_t, 2>
    softSlice(const int16_t sample, const struct Modem::modemLevels &levels);

    /**
     * Check a syncword by its symbol signs, independent of the deviation.
     *
     * @param frame: frame starting with the syncword.
     * @return true if the signs match an LSF, stream or packet syncword.
     */
    static bool validSyncSigns(const uint8_t *frame);

    static const struct Modem::modemProfile PROFILE; ///< M17 physical layer
    static const struct Modem::demod_ops OPS;        ///< M17 hooks

    Modem::Demodulator engine;                       ///< The modem engine
};

} // namespace M17

#endif // DEMODULATOR_H
