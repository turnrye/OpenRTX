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

#include <cstddef>
#include <cstdint>
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/p25.h"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/ModemProfile.hpp"

namespace P25
{

/**
 * P25 Phase 1 C4FM demodulator: the modem engine with the P25 profile.
 *
 * The discriminator baseband is sampled at 24 kHz (5 samples/symbol),
 * passed through the TIA-102 receive filter (one-symbol integrate and
 * dump, which pairs with the transmitter's x/sin(x) shaping to a Nyquist
 * raised cosine) and sliced at the symbol centres.
 *
 * Because the integrate-and-dump window has hard edges, a timing error of
 * half a sample (10% of a symbol) already closes the inner eye: the
 * profile asks the engine for sub-sample timing from the frame sync
 * correlation. Data units differ in length: this class reads the NID, and
 * the header block of a packet data unit, to tell the engine where each
 * unit ends.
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
     *         status dibits in place — packet data units included, which
     *         are longer than frame_t. Valid together with getFrame() while
     *         a new frame is pending.
     */
    const uint8_t *getRawUnit() const
    {
        return engine.frame();
    }

    /**
     * @return Per-symbol slicing reliabilities (msb, lsb per slot, see
     *         softDibit) of the delivered packet unit, for
     *         pduCollectSoft(). Valid exactly while getRawUnit() refers to
     *         a PDU.
     */
    const uint8_t *getRawPduSoft() const
    {
        return readyIsPdu ? engine.soft() : nullptr;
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
     * demod_ops::slice: slice a P25 symbol into its dibit and the two
     * reliabilities of softDibit().
     */
    static uint8_t slice(void *priv, float value,
                         const struct Modem::modemLevels *levels,
                         uint8_t *soft);

    /**
     * demod_ops::syncCheck: check the frame sync of a data unit.
     */
    static uint8_t syncCheck(void *priv, const uint8_t *frame);

    /**
     * demod_ops::frameLength: delimit a data unit from its NID and, for a
     * packet data unit, its header block.
     */
    static struct Modem::frameStatus frameLength(void *priv,
                                                 const uint8_t *frame,
                                                 const uint8_t *soft,
                                                 size_t symbols);

    /**
     * demod_ops::unlock: forget the data unit being received.
     */
    static void unlock(void *priv);

    /**
     * demod_ops::reset: forget the data units, the delivered one included.
     */
    static void resetUnits(void *priv);

    /**
     * Confidence of the two dibit bits of a sample read at a symbol
     * centre, in the TIA dibit map (01 = +3, 00 = +1, 10 = -1, 11 = -3).
     * Each confidence is the distance of the sample from the decision
     * boundary of that bit, saturating at SOFT_FULL deviation units,
     * scaled to 0..255.
     *
     * @param sample: filtered baseband sample at the symbol centre.
     * @param levels: symbol levels.
     * @param msb: confidence of the sign bit (first dibit bit).
     * @param lsb: confidence of the outer/inner bit (second dibit bit).
     */
    static void softDibit(const float sample,
                          const struct Modem::modemLevels &levels, uint8_t &msb,
                          uint8_t &lsb);

    /**
     * Read the NID of the unit being received, once it is in.
     *
     * @param frame: unit being received.
     * @param soft: its reliabilities.
     * @return false if the unit cannot be delimited.
     */
    bool readNid(const uint8_t *frame, const uint8_t *soft);

    /**
     * Read the header block of a packet data unit, once it is in.
     *
     * @param frame: unit being received.
     * @param soft: its reliabilities.
     * @return false if the unit cannot be delimited.
     */
    bool readPduHeader(const uint8_t *frame, const uint8_t *soft);

    /**
     * Frame a TSDU once its last block known so far is in: decode that
     * block and extend the unit to the block that follows it, if any.
     *
     * @param frame: unit being received.
     * @return false if the block is damaged, the unit length unknown.
     */
    bool frameDataUnit(const uint8_t *frame);

    /**
     * Forget the data unit being received.
     */
    void clearUnit();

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

    /*
     * Dibit confidence saturation: a decision margin of SOFT_FULL times
     * the deviation unit (a third of the outer level) maps to confidence
     * 255.
     */
    static constexpr float SOFT_FULL = 1.0f;

    static const struct Modem::modemProfile PROFILE; ///< P25 C4FM
    static const struct Modem::modemProfile CQPSK;   ///< P25 CQPSK
    static const struct Modem::demod_ops OPS;        ///< P25 hooks

    Modem::Demodulator engine;                       ///< The modem engine
    size_t readyBytes;     ///< Length of the delivered unit, bytes
    uint16_t frameSymbols; ///< Length of the unit being received
    uint16_t frameNac;     ///< NAC of the unit being received
    uint16_t readyNac;     ///< NAC of the delivered unit
    uint8_t frameDuid;     ///< DUID of the unit being received
    uint8_t readyDuid;     ///< DUID of the delivered unit
    uint8_t dataBlocks;    ///< Blocks of a data unit framed, 0 when done
    bool pduActive;        ///< The unit being received is a PDU
    bool pduPending;       ///< PDU header block not decoded yet
    bool unitSkipped;      ///< The unit is followed, not delivered
    bool readyIsPdu;       ///< The delivered unit is a PDU
    bool inverted;         ///< The baseband is inverted before decoding
};

} // namespace P25

#endif // P25_MODEM_DEMODULATOR_H
