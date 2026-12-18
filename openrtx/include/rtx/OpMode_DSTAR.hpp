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
#include "protocols/DSTAR/VoiceFrame.hpp"
#include "protocols/DSTAR/VoiceGate.hpp"
#include "core/audio_path.h"
#include "rtx/OpMode.hpp"
#include "rtx/SymbolModem.hpp"
#include <cstdint>

/**
 * D-STAR digital voice (DV) operating mode: it receives the header, the
 * slow data and, with CONFIG_DSTAR_VOICE, the voice of a transmission; it
 * sends a header and frames of silence carrying the text message.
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
        uint32_t fastData;   ///< Fast data superframes received.
        uint32_t ends;       ///< Transmissions ended by the end pattern.
        uint32_t losses;     ///< Transmissions ended by a lost lock.
        uint32_t bitErrors;  ///< Bits the FEC corrected in the good headers.
        uint32_t bits;       ///< Coded bits of those headers.
    };

    /**
     * Counters of the voice received since boot, for bench diagnostics:
     * each voice frame counts as one kind, by its pitch field and FEC.
     */
    struct VoiceStats {
        uint32_t frames;       ///< Voice frames received, fast data excluded.
        uint32_t speech;       ///< Frames of speech, played.
        uint32_t silence;      ///< Silence frames, played muted.
        uint32_t tones;        ///< Tone frames, played muted.
        uint32_t bad;          ///< Frames past correction, concealed.
        uint32_t refused;      ///< Frames the full codec queue refused.
        uint32_t corrected[4]; ///< Frames by bits the FEC corrected: 0, 1,
                               ///< 2, 3 or more (the voice gate's input).
        uint32_t gated[3];     ///< Gate actions: played, concealed, stopped.
    };

    /**
     * Counters of the voice transmitted since boot, for bench diagnostics.
     */
    struct TxVoiceStats {
        uint32_t frames;  ///< Voice frames transmitted.
        uint32_t speech;  ///< Of which encoded from the microphone.
        uint32_t silence; ///< Of which the silence frame, none being ready.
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
     * Read the voice counters. Call it on the RTX thread; only a build with
     * CONFIG_DSTAR_VOICE has them.
     *
     * @param stats: counters, filled in.
     */
    static void getVoiceStats(VoiceStats &stats);

    /**
     * Read the voice transmit counters. Call it on the RTX thread; only a
     * build with CONFIG_DSTAR_VOICE_TX has them.
     *
     * @param stats: counters, filled in.
     */
    static void getTxVoiceStats(TxVoiceStats &stats);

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
     * Play the voice of a frame received: open the speaker path and start
     * the codec on the first one, then queue each frame, muted when it is
     * a silence or a tone. The voice gate stops noise and fast data, whose
     * voice fields fail their FEC alike. Without CONFIG_DSTAR_VOICE,
     * nothing.
     *
     * @param voiceField: the voice field of the frame.
     */
    void playVoice(const uint8_t *voiceField);

    /**
     * Check if voice received is still queued for the speaker.
     *
     * @return true while the codec has frames to play.
     */
    bool voiceQueued();

    /**
     * Stop the codec and release the speaker path, if held.
     */
    void stopVoice();

    /**
     * Start encoding the microphone, on a path of its own. Without
     * CONFIG_DSTAR_VOICE_TX, nothing.
     */
    void startTxVoice();

    /**
     * Take the voice field of the next frame to transmit, without waiting:
     * the next one encoded, or the silence frame when none is ready.
     *
     * @return VOICE_SIZE bytes, valid until the next call.
     */
    const uint8_t *nextTxVoice();

    /**
     * Stop encoding and release the microphone path, if held.
     */
    void stopTxVoice();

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
    RadioSymbols symbols;           ///< The radio's symbol modem, if any.
    DStar::FrameEncoder encoder;    ///< Layer 2 encoder.
    DStar::FrameDecoder decoder;    ///< Layer 2 decoder.
    DStar::VoiceGate voiceGate;     ///< Plays the voice of a signal only.
    pathId rxAudioPath;             ///< Speaker path of the voice.
    pathId txAudioPath;             ///< Microphone path of the voice.
    bool voice;                     ///< The codec is set up.
    bool startRx;                   ///< Start the receiver.
    bool startTx;                   ///< Start a transmission.
    bool locked;                    ///< A transmission is received.
    bool invertTxPhase;             ///< Invert the TX baseband.
    bool invertRxPhase;             ///< Invert the RX baseband.

    /// Voice field of the frame being transmitted.
    std::array<uint8_t, DStar::VOICE_SIZE> txVoice;
};

#endif /* OPMODE_DSTAR_H */
