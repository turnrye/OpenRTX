/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_DSTAR_H
#define OPMODE_DSTAR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Demodulator.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"
#include "rtx/OpMode.hpp"
#include <cstdint>

/**
 * D-STAR digital voice (DV) operating mode, without voice so far: it
 * receives the header and the slow data of a transmission, and sends a
 * header and frames of silence carrying the text message.
 */
class OpMode_DSTAR : public OpMode
{
public:
    /**
     * Modem tuning: what a radio's baseband path needs for its signal on
     * the air to be standard. A target sets it in its hwconfig.h with
     * CONFIG_DSTAR_TX_LEVEL, and with CONFIG_DSTAR_TX_INVERT and
     * CONFIG_DSTAR_RX_INVERT when its polarity differs from M17's.
     */
    struct Tuning {
        uint16_t txLevel; ///< Level of a run of ones, in stream counts.
        bool txInvert;    ///< Invert the TX baseband, beyond M17's.
        bool rxInvert;    ///< Invert the RX baseband, beyond M17's.
    };

    /**
     * Counters of the reception since boot, for bench diagnostics.
     */
    struct Stats {
        uint32_t headers;    ///< Headers with a valid CRC.
        uint32_t badHeaders; ///< Headers with a bad CRC.
        uint32_t frames;     ///< Frames received.
        uint32_t syncs;      ///< Frames carrying the data sync.
        uint32_t texts;      ///< Text messages received.
        uint32_t fastData;   ///< Fast data blocks received.
        uint32_t ends;       ///< Transmissions ended by the end pattern.
        uint32_t losses;     ///< Transmissions ended by a lost lock.
        uint32_t bitErrors;  ///< Bits the FEC corrected in the good headers.
        uint32_t bits;       ///< Coded bits of those headers.
    };

    /**
     * Constructor.
     */
    OpMode_DSTAR();

    /**
     * Destructor.
     */
    ~OpMode_DSTAR();

    /**
     * Get the modem tuning in use.
     *
     * @return the tuning.
     */
    static const Tuning &tuning();

    /**
     * Replace the modem tuning, from the next reception and transmission
     * on: for bench work finding a target's values. Call it on the RTX
     * thread.
     *
     * @param tuning: new tuning.
     */
    static void setTuning(const Tuning &tuning);

    /**
     * Read the reception counters. Call it on the RTX thread.
     *
     * @param stats: counters, filled in.
     */
    static void getStats(Stats &stats);

    /**
     * Enable the operating mode.
     */
    virtual void enable() override;

    /**
     * Disable the operating mode.
     */
    virtual void disable() override;

    /**
     * Update the internal FSM.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param newCfg: flag used inform the internal FSM that a new RTX
     * configuration has been applied.
     */
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    /**
     * Get the mode identifier corresponding to the OpMode class.
     *
     * @return the corresponding flag from the opmode enum.
     */
    virtual opmode getID() override
    {
        return OPMODE_DSTAR;
    }

    virtual struct rxPath rxPath() override;

    /**
     * Check if RX squelch is open.
     *
     * @return true while a transmission is received.
     */
    virtual bool rxSquelchOpen() override
    {
        return locked;
    }

private:
    /**
     * Wait for the receiver to start or for the PTT.
     *
     * @param status: pointer to the rtxStatus_t structure.
     */
    void offState(rtxStatus_t *const status);

    /**
     * Receive, until the PTT is pressed.
     *
     * @param status: pointer to the rtxStatus_t structure.
     */
    void rxState(rtxStatus_t *const status);

    /**
     * Transmit: the preamble and the header first, then a silence frame
     * carrying the slow data at each call, and the end pattern once PTT is
     * released.
     *
     * @param status: rtx status.
     */
    void txState(rtxStatus_t *const status);

    /**
     * Start a transmission: build the header from the rtx status, turn the
     * transmitter on and send the preamble and the header.
     *
     * @param status: rtx status.
     */
    void startTransmission(const rtxStatus_t *const status);

    /**
     * Take a header received.
     *
     * @param status: pointer to the rtxStatus_t structure.
     */
    void receiveHeader(rtxStatus_t *const status);

    /**
     * Take a frame received.
     *
     * @param status: pointer to the rtxStatus_t structure.
     */
    void receiveFrame(rtxStatus_t *const status);

    /**
     * Publish the routing of a header received.
     *
     * @param header: header, with a valid CRC.
     * @param status: pointer to the rtxStatus_t structure.
     */
    static void publishHeader(const DStar::Header &header,
                              rtxStatus_t *const status);

    /**
     * Forget the transmission received.
     *
     * @param status: pointer to the rtxStatus_t structure.
     */
    static void clearReception(rtxStatus_t *const status);

    /**
     * Set the polarity of the baseband for the radio.
     */
    void updatePolarity();

    DStar::Modulator modulator;     ///< GMSK modulator.
    DStar::Demodulator demodulator; ///< GMSK demodulator.
    DStar::FrameEncoder encoder;    ///< Layer 2 encoder.
    DStar::FrameDecoder decoder;    ///< Layer 2 decoder.
    bool startRx;                   ///< Start the receiver.
    bool startTx;                   ///< Start a transmission.
    bool locked;                    ///< A transmission is received.
    bool invertTxPhase;             ///< Invert the TX baseband.
    bool invertRxPhase;             ///< Invert the RX baseband.
};

#endif /* OPMODE_DSTAR_H */
