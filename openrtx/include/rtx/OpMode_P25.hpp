/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_P25_H
#define OPMODE_P25_H

#include "core/audio_path.h"
#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Audio.h"
#include "protocols/P25/ImbeConcealment.hpp"
#include "protocols/P25/P25LowSpeedData.h"
#include "protocols/P25/PacketFramer.hpp"
#include "protocols/P25/PacketDeframer.hpp"
#include "protocols/P25/InboundStatus.hpp"
#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "core/ringbuf.hpp"
#include "rtx/P25Squelch.hpp"
#include "OpMode.hpp"
#include "rtx/SymbolModem.hpp"
#include <atomic>
#include <vector>

/**
 * Specialisation of the OpMode class for the management of P25 Phase 1
 * (C4FM) conventional voice.
 */
class OpMode_P25 : public OpMode
{
public:
    /**
     * TX preambles: short (120 ms) and long (212.5 ms) variants of three
     * patterns. EFJ is the unmodulated carrier an EF Johnson radio sends,
     * Kenwood the fielded +3,+3,-3,-3 square wave and TIA the alternating
     * +-3 preamble.
     */
    enum Preamble : uint8_t {
        PREAMBLE_EFJ_SHORT = 0,
        PREAMBLE_EFJ_LONG,
        PREAMBLE_KENWOOD_SHORT,
        PREAMBLE_KENWOOD_LONG,
        PREAMBLE_TIA_SHORT,
        PREAMBLE_TIA_LONG,
        PREAMBLE_NUM,
    };

    /**
     * Modem tuning: what a radio's baseband path needs for its signal on
     * the air to be standard. A target sets it in its hwconfig.h with
     * CONFIG_P25_TX_PREAMBLE, CONFIG_P25_TX_LEVEL, CONFIG_P25_TX_INVERT and
     * CONFIG_P25_RX_INVERT.
     */
    struct Tuning {
        uint8_t preamble; ///< TX preamble, a Preamble.
        uint8_t txLevel;  ///< TX baseband level, in steps.
        bool txInvert;    ///< Invert the TX baseband.
        bool rxInvert;    ///< Invert the RX baseband.
    };

    /**
     * Constructor.
     */
    OpMode_P25();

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
     * Counters of the receive audio since boot, for bench diagnostics.
     */
    struct RxAudioStats {
        uint32_t locks;      ///< Demodulator locks acquired.
        uint32_t unlocks;    ///< Demodulator locks lost.
        uint32_t stopLock;   ///< Audio stops at a lock acquired.
        uint32_t stopUnlock; ///< Audio stops after a lock lost.
        uint32_t stopNotUs;  ///< Audio stops, call not addressed to us.
        uint32_t stopNotClr; ///< Audio stops, call not known to be clear.
        uint32_t stopEnd;    ///< Audio stops at a terminator.
        uint32_t lduPlayed;  ///< Voice frames played.
        uint32_t lduErased;  ///< Voice frames repeated or muted.
    };

    /**
     * Read the receive audio counters.
     *
     * @param stats: counters, filled in.
     */
    static void getRxAudioStats(RxAudioStats &stats);

    /**
     * Receive counters of the data units the demodulator framed, counted
     * in builds with CONFIG_CAT_DEBUG only.
     */
    struct RxUnitStats {
        uint32_t units;       ///< Units framed, every NAC.
        uint32_t nacRejected; ///< Units dropped by the NAC screening.
        uint32_t tsdu;        ///< Trunking signalling units passed on.
        uint32_t blocks;      ///< Signalling blocks handed to the tracker.
        uint32_t noBlock;     ///< Signalling units with no readable block.
        uint32_t voiceErrors; ///< Bits the voice FEC corrected (debug builds).
        uint32_t voiceBits;   ///< Coded bits of those voice frames.
        uint16_t lastNac;     ///< NAC of the last unit framed.
    };

    /**
     * Read the receive unit counters.
     *
     * @param stats: counters, filled in.
     */
    static void getRxUnitStats(RxUnitStats &stats);

    /**
     * Destructor.
     */
    ~OpMode_P25();

    /**
     * Enable the operating mode.
     *
     * Application must ensure this function is being called when entering the
     * new operating mode and always before the first call of "update".
     */
    virtual void enable() override;

    /**
     * Disable the operating mode. This function stops the DMA transfers
     * corresponding to the baseband signal and shuts down the IMBE codec.
     *
     * Application must ensure this function is being called when exiting the
     * current operating mode.
     */
    virtual void disable() override;

    /**
     * Update the internal FSM.
     * Application code has to call this function periodically, to ensure proper
     * functionality.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status. Internal FSM may change the current value of the
     * opStatus flag.
     * @param newCfg: flag used inform the internal FSM that a new RTX
     * configuration has been applied.
     */
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    /**
     * Get the mode identifier.
     *
     * @return the constant OPMODE_P25.
     */
    virtual opmode getID() override
    {
        return OPMODE_P25;
    }

    /**
     * Check if RX squelch is open.
     *
     * @return true if the demodulator is locked on a data unit carrying our
     * NAC.
     */
    virtual bool rxSquelchOpen() override
    {
        return dataValid;
    }

    virtual struct rxPath rxPath() override;

    /**
     * Provide a packet buffer to receive the next data packet into.
     *
     * Only one receive descriptor is pending at a time; submitting while
     * one is unfulfilled — or while a packet is being received — fails
     * with -EBUSY.  A descriptor still pending when the mode is disabled
     * or reset is returned to its owner with an error status.
     *
     * @param packet: pointer to the descriptor to be filled.
     * @return zero on success, a negative error code otherwise.
     */
    int addPacketRx(struct pktDesc *packet) override;

    /**
     * Submit a packet for transmission.
     *
     * Only one transmit descriptor is pending at a time; submitting while
     * the previous one is unfulfilled fails with -EBUSY.  The descriptor
     * completes with PKT_STATUS_DONE when its packet data unit has been
     * transmitted.
     *
     * @param packet: pointer to the descriptor to be sent.
     * @return zero on success, a negative error code otherwise.
     */
    int addPacketTx(struct pktDesc *packet) override;

private:
    /**
     * Function handling the OFF operating state.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void offState(rtxStatus_t *const status);

    /**
     * Function handling the RX operating state.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void rxState(rtxStatus_t *const status);

    /**
     * Function handling the TX operating state.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void txState(rtxStatus_t *const status);

    /**
     * Handle a received data unit.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void handleUnit(rtxStatus_t *const status);

    /**
     * Handle a received trunking signalling data unit: hand its blocks to
     * the trunk tracker. A control channel plays no audio.
     */
    void handleTsdu();

    /**
     * Copy what the trunk tracker learned into the RTX status.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void reportTrunk(rtxStatus_t *const status);

    /**
     * Configure the trunk tracker from the RTX status: the control channel
     * is the frequency of the channel, the policy follows the squelch mode.
     * A new configuration retunes the radio to the channel: if a call is
     * being followed, go back to its voice channel.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param newCfg: the configuration has just changed.
     */
    void configureTrunk(rtxStatus_t *const status, const bool newCfg);

    /**
     * Run the timeouts of the trunk tracker and carry out the retune it
     * asks for, dropping the call data of the channel left.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void followTrunk(rtxStatus_t *const status);

    /**
     * Hand a received voice channel unit to the trunk tracker: its type
     * and the link control of a TDULC.
     *
     * @param duid: data unit ID.
     */
    void trunkVoiceUnit(const uint8_t duid);

    /**
     * Hand what the call data of a voice unit tells to the trunk tracker:
     * its encryption, and the link control of an LDU1.
     *
     * @param duid: data unit ID of the unit just decoded.
     */
    void trunkCallData(const uint8_t duid);

    /**
     * Tell whether P25 trunking is on: a trunked site is never transmitted
     * on from here, there is no registration nor any request to send.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @return true if it is on.
     */
    static bool trunking(const rtxStatus_t *const status);

    /**
     * Close the RX audio path and stop the codec, if open.
     */
    void stopRxAudio();

    /**
     * Queue one voice frame of the received LDU for playback, or what the
     * concealment puts in its place.
     *
     * @param n: index of the frame in the LDU, repaired in txUnit.
     * @param errors: bits the FEC corrected in each codeword of the frame.
     */
    void playVoiceFrame(const size_t n, const uint8_t *errors);

    /**
     * Set the squelch: Monitor while the monitor is on, otherwise Private
     * during a private call session, Selective with the destination check
     * on, else Normal.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void configureSquelch(const rtxStatus_t *const status);

    /**
     * Set the modulation the demodulator receives, when the configuration
     * changes it.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void configureModulation(const rtxStatus_t *const status);

    /**
     * Report the ALGID of the call being received in the RTX status, once
     * its encryption sync is known.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void reportEncryption(rtxStatus_t *const status);

    /**
     * Check whether the PTT asks for a transmission: held, on a channel that
     * allows it, and not refused since it was pressed.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @return true to key up.
     */
    bool pttAsksTx(const rtxStatus_t *const status);

    /**
     * Refuse a key-up for as long as the PTT is held, with the talk reject
     * tone, if the call cannot be put on the air: a unit ID out of 1 to
     * 9,999,999, for us or as the destination, or a talkgroup out of 1 to
     * 65535 (TIA-102.BAAD-B 6.1.1.1, page 24), or a repeater whose inbound channel is busy: voice is
     * polite (TIA-102.BAAD-B 4.1).
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @return true if the key-up was refused.
     */
    bool refuseTx(const rtxStatus_t *const status);

    /**
     * Get the destination of a call: the peer of the private call session,
     * in a unit-to-unit call, or else the talkgroup.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param unitToUnit: set for a unit-to-unit call.
     * @return the unit ID or talkgroup, 0 if the peer is not a unit ID.
     */
    static uint32_t txDestination(const rtxStatus_t *const status,
                                  bool &unitToUnit);

    /**
     * Note in the directed call record whether the call whose LDU1 was just
     * decoded is a unit-to-unit call to our unit ID, a new one if its
     * caller changed or the record was idle.
     *
     * @param unitId: our unit ID, 0 when unset.
     */
    void noteDirectedCall(const uint32_t unitId);

    /**
     * Tell whether a channel is a talk-around one, until channels carry
     * the setting: the same frequency to receive and transmit.
     *
     * @param status: the channel.
     * @return true for talk-around, false towards a repeater.
     */
    static bool talkaround(const rtxStatus_t *const status);

    /**
     * Tell whether polite access forbids a transmission now: the channel
     * goes through a repeater whose status symbols say its inbound channel
     * is busy. Talk-around is always impolite (TIA-102.BAAD-B 4.1).
     *
     * @param status: the channel.
     * @return true to hold the transmission.
     */
    bool channelBusy(const rtxStatus_t *const status);

    /**
     * Build and send one voice unit (LDU1 or LDU2) from nine IMBE frames
     * taken from the codec.
     *
     * @param ldu2: build an LDU2, else an LDU1.
     */
    void sendVoiceUnit(const bool ldu2);

    /**
     * Function handling the packet transmission state: a pending TX
     * descriptor is framed and emitted as one packet data unit, without
     * PTT — the same authorization rules as M17 packet mode.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void txPacketState(rtxStatus_t *const status);

    /**
     * Handle a received packet data unit: trellis-decode its blocks into
     * the pending RX descriptor.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void handlePdu(rtxStatus_t *const status);

    /**
     * Hand back to their owners any RX or TX packet descriptor left over,
     * with an error status.
     */
    void cancelPackets();

    /**
     * Choose the NAC and the status symbols of a transmission from the
     * channel: txNac and txStatusSymbol.
     *
     * @param status: the channel to transmit on.
     */
    void setTxChannel(const rtxStatus_t *const status);

    /**
     * Emit the transmission preamble chosen in the modem tuning.
     */
    void sendConfiguredPreamble();

    /*
     * Transmit level: the TX level of the tuning is kept in the same units as the
     * previous P25 implementation, where level 180 produced a 17300 counts
     * outer symbol level (0.93x spec deviation on the CS7000P LINE_IN /
     * HR_C6000 path).
     */
#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    // The PWM baseband sink radiates ~7.1 counts/Hz (MD-UV390 IQ captures,
    // Nov 2026: 16640 counts measured +-2344 Hz, agreeing with the older
    // level-180 capture at 17280 counts and +-2400 Hz), against 8.9
    // counts/Hz on the CS7000 DAC path the 96-count step was calibrated
    // on. The chain also saturates near +-2300 Hz, so keep the symbol
    // levels below the ceiling: 1800 Hz * 7.1 / 166 ~ 77.
    static constexpr float LEVEL_COUNTS_PER_STEP = 77.0f;
#else
    static constexpr float LEVEL_COUNTS_PER_STEP = 96.0f;
#endif

    /// Repeat any NAC: a repeater's setting, never transmitted either.
    static constexpr uint16_t NAC_REPEAT_ANY = 0xF7F;

    /// The default NAC, transmitted in place of the two above.
    static constexpr uint16_t NAC_DEFAULT = 0x293;

    bool startRx;       ///< Flag for RX management.
    bool startTx;       ///< Flag for TX management.
    bool locked;        ///< Flag for modem lock.
    bool dataValid;     ///< A voice unit with our NAC is being received.
    bool invertTxPhase; ///< TX signal phase inversion setting.
    bool invertRxPhase; ///< RX signal phase inversion setting.
    bool ldu2Next;      ///< Next voice unit to send is an LDU2.
    bool callForUs;     ///< The call being received passed the ID check.
    bool txRefused;     ///< A key-up was refused, the PTT still held.
    bool rejectTone;    ///< The talk reject tone plays.
    uint16_t txNac;     ///< NAC of the transmission in progress.
    pathId rxAudioPath; ///< Audio path ID for RX.
    pathId txAudioPath; ///< Audio path ID for TX.
    /// Status symbol of the transmission.
    P25::InboundStatus::Symbol txStatusSymbol;
    /// Modulation the demodulator receives.
    P25::Demodulator::Modulation rxModulation;

    P25::Modulator modulator;        ///< C4FM modulator.
    P25::Demodulator demodulator;    ///< C4FM and CQPSK demodulator.
    RadioSymbols symbols;            ///< The radio's symbol modem, if any.
    CP25Data rxData;                 ///< Link control of the received call.
    CP25Data txData;                 ///< Link control of our call.
    CP25Audio audio;                 ///< IMBE frame placement and FEC.
    CP25LowSpeedData lsd;            ///< Low speed data of our call.
    P25::InboundStatus inbound;      ///< Repeater inbound channel state.
    P25Squelch squelch;              ///< Which received calls play.
    P25::TrunkTracker trunk;         ///< What the control channel says.
    freq_t controlFrequency;         ///< Frequency of the channel.
    struct callRx callRx;            ///< Directed call to us, published.
    uint32_t callRxSrc;              ///< Its caller.
    uint8_t txUnit[216];             ///< Unit under construction.

    P25::PacketFramer pktFramer;     ///< Packet framer for TX
    P25::PacketDeframer pktDeframer; ///< Packet deframer for RX
    uint32_t lastRxPktCrc = 0;       ///< CRC of the last stored packet unit
    uint32_t lastRxPktSrc = 0; ///< ... and its source, for duplicate copies

    NbRingBuffer<struct pktDesc *, 1>
        rxPktQueue;            ///< Pending RX descriptor (single-slot)
    struct pktDesc *currRxPkt; ///< Descriptor being filled

    std::atomic<struct pktDesc *>
        currTxPkt;                ///< Pending TX descriptor (single-slot)
    std::vector<uint8_t> pktUnit; ///< Raw bytes of the packet unit being sent

    /// Repeat and mute decisions for the received voice.
    P25::ImbeConcealment concealment;
    /// Last received voice frame played, to repeat.
    uint8_t lastVoiceFrame[P25::ImbeConcealment::FRAME_BYTES];
};

#endif /* OPMODE_P25_H */
