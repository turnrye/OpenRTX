/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_M17_H
#define OPMODE_M17_H

#include "protocols/M17/FrameDecoder.hpp"
#include "protocols/M17/FrameEncoder.hpp"
#ifdef CONFIG_M17_REMOTE_MODEM
#include "protocols/M17/RemoteDemodulator.hpp"
#include "protocols/M17/RemoteModulator.hpp"
#else
#include "protocols/M17/Demodulator.hpp"
#include "protocols/M17/Modulator.hpp"
#endif
#include "protocols/M17/MetaText.hpp"
#include "protocols/M17/PacketDeframer.hpp"
#include "protocols/M17/PacketFramer.hpp"
#include "core/audio_path.h"
#include "core/ringbuf.hpp"
#include "OpMode.hpp"
#include <atomic>
#ifdef CONFIG_M17_REFLECTOR
#include "protocols/M17/JitterBuffer.hpp"
#include "protocols/M17/ReflectorClient.hpp"
#endif

/**
 * Specialisation of the OpMode class for the management of M17 operating mode.
 */
class OpMode_M17 : public OpMode
{
public:
    /**
     * Constructor.
     */
    OpMode_M17();

    /**
     * Destructor.
     */
    ~OpMode_M17();

    /**
     * Enable the operating mode.
     *
     * Application must ensure this function is being called when entering the
     * new operating mode and always before the first call of "update".
     */
    virtual void enable() override;

    /**
     * Disable the operating mode. This function stops the DMA transfers
     * between the baseband, microphone and speakers. It also ensures that
     * the radio, the audio amplifier and the microphone are in OFF state.
     * Packet descriptors still pending are handed back to their owner with
     * PKT_STATUS_ERROR, as are any submitted while the mode is disabled when
     * it is next enabled.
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
     * @param status: pointer to the rtxStatus_t structure containing the current
     * RTX status. Internal FSM may change the current value of the opStatus flag.
     * @param newCfg: flag used inform the internal FSM that a new RTX configuration
     * has been applied.
     */
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    /**
     * Get the mode identifier corresponding to the OpMode class.
     *
     * @return the corresponding flag from the opmode enum.
     */
    virtual opmode getID() override
    {
        return OPMODE_M17;
    }

    /**
     * Check if RX squelch is open.
     *
     * @return true if RX squelch is open.
     */
    virtual bool rxSquelchOpen() override
    {
        return dataValid;
    }

    /**
     * Submit a packet reception request.
     *
     * @param packet: pointer to packet descriptor.
     * @return zero on success, a negative error code otherwise.
     */
    virtual int addPacketRx(struct pktDesc *packet) override;

    /**
     * Submit a packet transmission request.
     *
     * @param packet: pointer to packet descriptor.
     * @return zero on success, a negative error code otherwise.
     */
    virtual int addPacketTx(struct pktDesc *packet) override;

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
     * Whether PTT asks for a voice transmission that may go out: pressed,
     * allowed, and released since the latest failed one.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @return true if it does.
     */
    bool pttKeys(const rtxStatus_t *const status);

    /**
     * End a packet transmission the modulator could not carry: unkey, hand
     * the packet back with -EIO, back to receive.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void txPacketAbort(rtxStatus_t *const status);

    /**
     * End a transmission the modulator could not carry: unkey, back to
     * receive, and no new transmission until PTT is released.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void txAbort(rtxStatus_t *const status);

    /**
     * Function handling packet TX.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void txPacketState(rtxStatus_t *const status);

    /**
     * Hand back every pending packet descriptor with PKT_STATUS_ERROR and
     * res set to -ECANCELED. Called on both enable() and disable(), so that
     * the mode owns descriptors only while it is enabled: one submitted to a
     * disabled mode is never completed, it is returned on the next enable().
     */
    void cancelPackets();

#ifdef CONFIG_M17_REFLECTOR
    /**
     * Apply the reflector configuration of the RTX status: open the link to
     * a new reflector, link again when the module or the callsign of the
     * station changed, go back to the radio when no reflector is given.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void reflectorConfigure(rtxStatus_t *const status);

    /**
     * Leave the reflector and close the link to it, if there is one.
     */
    void reflectorClose();

    /**
     * Get the state of the link for the RTX status.
     *
     * @return state of the link with the reflector.
     */
    enum reflLinkState reflectorLinkState() const;

    /**
     * Run the link with the reflector: link to it if not done yet, take in
     * the datagrams received since the last call and send the one the link
     * has to send, if any. Never waits for the network.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param listen: true to keep the stream frames received for their
     * playout, false to drop them.
     */
    void reflectorUpdate(const rtxStatus_t *const status, const bool listen);

    /**
     * Send a frame of the outgoing stream to the reflector, with the link
     * setup data of the frame encoder.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param payload: payload of the stream frame.
     * @param isLast: true if this is the last frame of the stream.
     */
    void reflectorSend(const rtxStatus_t *const status,
                       const M17::payload_t &payload, const bool isLast);

    /**
     * Open the link anew when it went down or stays down: after a change of
     * network the reflector is only reached again from a new socket.
     *
     * @param now: current time, in milliseconds.
     */
    void reflectorCheckLink(const int64_t now);

    /**
     * Check if PTT can start a voice transmission to the reflector: there
     * has to be a link, and a transmission cut short is not started again
     * until PTT is released.
     *
     * @return true if a transmission can start.
     */
    bool reflectorCanTx() const;

    /**
     * Check if the voice transmission under way has to be cut short, for
     * having lost its link or lasted too long.
     *
     * @return true if the transmission has to end with this frame.
     */
    bool reflectorTxOver();

    /**
     * Hand the packet received from the reflector to who is waiting for one,
     * if it passes the filters of a packet received from the air.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     */
    void reflectorPacketIn(const rtxStatus_t *const status);

    /**
     * Send the pending packet to the reflector, as one datagram, and hand
     * its descriptor back: with -ENOTCONN when there is no link to send it
     * over.
     *
     * @param status: pointer to the rtxStatus_t structure containing the
     * current RTX status.
     * @param lsf: Link Setup Frame of the packet.
     */
    void reflectorSendPacket(rtxStatus_t *const status,
                             M17::LinkSetupFrame &lsf);

    /**
     * Leave the reflector, if linked to it.
     */
    void reflectorLeave();
#endif

#ifdef CONFIG_M17_REMOTE_MODEM
    // The physical layer runs on a modem outside the MCU
    using Modulator = M17::RemoteModulator;
    using Demodulator = M17::RemoteDemodulator;
#else
    using Modulator = M17::Modulator;
    using Demodulator = M17::Demodulator;
#endif

    // GPS update interval in superframes. Each superframe is 6 LICH frames
    // (~240 ms), so 25 superframes ≈ 6 seconds.
    static constexpr uint16_t GPS_UPDATE_TICKS = 25;

#ifdef CONFIG_M17_REFLECTOR
    // Pause of the RX loop when the reflector has sent nothing, in ms: the
    // same job the wait for baseband samples does for a radio.
    static constexpr uint8_t REFLECTOR_POLL_MS = 5;

    // Datagrams taken in from the reflector at each turn, at most: a few
    // more than the frames of a stream coming between two turns of the TX
    // loop, 40 ms apart, so that nothing piles up in the socket.
    static constexpr uint8_t REFLECTOR_MAX_DATAGRAMS = 8;

    // Time without a link after which it is opened anew, in ms: long enough
    // for a few link requests to go unanswered.
    static constexpr int64_t REFLECTOR_REOPEN_MS = 20000;
#endif

    bool startRx;                    ///< Flag for RX management.
    bool startTx;                    ///< Flag for TX management.
    bool locked;                     ///< Demodulator locked on data stream.
    bool dataValid;                  ///< Demodulated data is valid
    bool extendedCall;               ///< Extended callsign data received
    bool invertTxPhase;              ///< TX signal phase inversion setting.
    bool invertRxPhase;              ///< RX signal phase inversion setting.
    bool txFailed;                   ///< No voice TX until PTT is released.
    pathId rxAudioPath;              ///< Audio path ID for RX
    pathId txAudioPath;              ///< Audio path ID for TX
    Modulator modulator;             ///< M17 modulator.
    Demodulator demodulator;         ///< M17 demodulator.
    M17::FrameDecoder decoder;       ///< M17 frame decoder
    M17::FrameEncoder encoder;       ///< M17 frame encoder
    uint16_t gpsTimer;               ///< GPS data transmission interval timer
    M17::MetaText metaText;          ///< M17 metatext accumulator
    M17::PacketDeframer pktDeframer; ///< Data Link Layer packet deframer
    M17::PacketFramer pktFramer;     ///< Data Link Layer packet framer

    NbRingBuffer<struct pktDesc *, 1>
        rxPktQueue;            ///< Pending RX descriptor (single-slot)
    struct pktDesc *currRxPkt; ///< Descriptor being filled

    std::atomic<struct pktDesc *>
        currTxPkt;      ///< Pending TX descriptor (single-slot)
    bool pktTxStarted;  ///< Phase flag: preamble+LSF sent
    bool pktTxLastSent; ///< Phase flag: last packet frame sent

#ifdef CONFIG_M17_REFLECTOR
    M17::ReflectorClient reflector; ///< Link with the reflector.
    M17::JitterBuffer jitter;       ///< Playout of the stream received.
    int64_t reflectorLinkTime;      ///< Latest time the link was up or opened.
    char reflectorHost[sizeof(rtxStatus_t::reflHost)]; ///< Reflector address.
    char reflectorModule;     ///< Reflector module to link to.
    bool reflectorOn;         ///< A reflector stands in for the radio.
    bool reflectorCfgPending; ///< Reflector configuration to be applied.
    bool reflectorLinked;     ///< The link was up at the latest check.
    bool reflectorTxLockout;  ///< No voice TX until PTT is released.
#endif
};

#endif /* OPMODE_M17_H */
