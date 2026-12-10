/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_TETRA_H
#define OPMODE_TETRA_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <tetra/tetra.h>
#include <atomic>
#include <memory>
#include "OpMode.hpp"
#include "core/audio_path.h"
#include "protocols/TETRA/MobileTransmitter.hpp"

/**
 * TETRA operating mode: trunked mode reception of a base station with its
 * calls followed to their traffic channels, and direct mode reception.
 * Speech goes to the speaker, short data to the messaging layer, and what
 * is heard is reported in the radio status.
 *
 * Air interface encryption is not implemented: an encrypted call is
 * reported as such and stays silent.
 */
class OpMode_TETRA : public OpMode
{
public:
    /**
     * Counters and measurements of the receiver, for diagnostics. The
     * counters wrap.
     */
    struct Stats {
        uint32_t blocks;       ///< Blocks received with a good checksum.
        uint32_t acquisitions; ///< Signals or bursts the demodulator found.
        uint32_t residual;     ///< How badly the symbols fit.
        uint32_t trafficSlots; ///< Traffic slots received.
        uint32_t badFrames;    ///< Speech frames with bad parity.
        uint32_t messages;     ///< Short data messages received.
        uint32_t retunes;      ///< Changes of carrier asked by the cell.
        uint32_t played;       ///< Speech frames played.
        uint32_t concealed;    ///< Speech frames concealed.
        int32_t offsetHz;      ///< Carrier offset of the signal.
        int32_t meanHz;        ///< Mean of the baseband, as a deviation.
        uint32_t txSlots;      ///< Slots sent with a burst in them.
        uint32_t txSpeech;     ///< Speech frames sent to a cell.
        uint32_t delivered;    ///< Texts a cell reported as delivered.
        uint16_t callId;       ///< Call of the station on a cell.
        uint8_t station;       ///< A TETRA::Mobile::State, on a cell.
        uint8_t delivery;      ///< A TETRA::Mobile::Delivery.
        bool attached;         ///< The cell accepted our group.
        bool talking;          ///< Speech is being sent to a cell.
    };

    /**
     * Constructor.
     */
    OpMode_TETRA();

    /**
     * Destructor.
     */
    ~OpMode_TETRA();

    /**
     * Read the receiver's counters. To be called from the RTX thread.
     *
     * @param stats: counters, all zero when the mode is not enabled.
     */
    static void getStats(Stats &stats);

    /**
     * Record the baseband the receiver is given from now on, for the
     * calibration of a radio. To be called from the RTX thread. The
     * recording is kept until the next one or until the mode is disabled.
     *
     * @param samples: samples to record, CAPTURE_MAX at most.
     * @return 0 on success, -EINVAL for a bad length, -EPERM when the mode
     * is not enabled.
     */
    static int startCapture(const size_t samples);

    /**
     * Read a part of the recording. To be called from the RTX thread.
     *
     * @param offset: first sample to read.
     * @param out: samples read.
     * @param count: number of samples to read.
     * @return samples read: fewer than asked for past what was recorded
     * so far.
     */
    static size_t readCapture(const size_t offset, int16_t *out,
                              const size_t count);

    /**
     * @return samples recorded so far, and the length asked for.
     */
    static size_t captured(size_t &wanted);

    /**
     * Leave the call on a trunked cell, or refuse the one that rings. To
     * be called from the RTX thread.
     *
     * @return 0 on success, -ENOENT if there is no call, -ENOTSUP if the
     * mode does not transmit on a cell.
     */
    static int hangUp();

    static constexpr size_t CAPTURE_MAX = 96000; ///< Two seconds.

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
     * @param status: pointer to the rtxStatus data structure.
     * @param newCfg: flag used to inform that a new configuration was
     * applied to the radio.
     */
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    /**
     * @return the constant OPMODE_TETRA.
     */
    virtual opmode getID() override
    {
        return OPMODE_TETRA;
    }

    /**
     * @return true while the speech of a call is being received.
     */
    virtual bool rxSquelchOpen() override
    {
        return receiving;
    }

    /**
     * Provide a buffer to receive the next short data message into, a
     * struct tetraPacket. One descriptor is pending at a time.
     *
     * @param packet: packet descriptor.
     * @return zero on success, -EBUSY if a descriptor is pending, -EINVAL
     * if the buffer is too small.
     */
    virtual int addPacketRx(struct pktDesc *packet) override;

    /**
     * Send a short data message, a struct tetraPacket. Only where the radio
     * can transmit TETRA, and in direct mode.
     *
     * @param packet: packet descriptor.
     * @return zero on success, -ENOTSUP where the radio cannot transmit
     * TETRA, -EBUSY if a message is being sent.
     */
    virtual int addPacketTx(struct pktDesc *packet) override;

private:
    struct Context;

    /**
     * What of the configuration the receiver is built from.
     */
    struct Setup {
        uint32_t frequency; ///< Channel frequency.
        uint32_t issi;      ///< Our identity.
        uint32_t dstId;     ///< Our group.
        uint32_t mni;       ///< Our network.
        bool direct;        ///< Direct mode.
        bool rxAll;         ///< Play every call.
        bool privateCall;   ///< dstId is a unit, not a group of ours.

        /**
         * @return true if the two are the same.
         */
        bool operator==(const Setup &other) const
        {
            return (frequency == other.frequency) && (issi == other.issi)
                && (dstId == other.dstId) && (mni == other.mni)
                && (direct == other.direct) && (rxAll == other.rxAll)
                && (privateCall == other.privateCall);
        }
    };

    /**
     * The call being heard.
     */
    struct Call {
        uint32_t src;   ///< Talker, 0 when nobody talks.
        uint32_t dst;   ///< Called party.
        bool valid;     ///< There is a call.
        bool group;     ///< It is a group call.
        bool encrypted; ///< It is encrypted.
        bool emergency; ///< It is an emergency call.
    };

    /**
     * Functions of the states of the FSM.
     */
    void offState(rtxStatus_t *const status);
    void rxState(rtxStatus_t *const status);
    void txState(rtxStatus_t *const status);

    /**
     * Tell whether the radio may transmit now: it can modulate TETRA, it is
     * in direct mode with an identity, and nobody is heard on the channel.
     *
     * @return true if a transmission may start.
     */
    bool mayTransmit() const;

    /**
     * Leave reception and start the transmit chain.
     *
     * @return true if the transmitter runs.
     */
    bool startTx();

    /**
     * Stop the transmit chain and go back to reception.
     *
     * @param status: radio status.
     */
    void stopTx(rtxStatus_t *const status);

    /**
     * Transmit the message of the descriptor waiting, whole.
     *
     * @param status: radio status.
     */
    void sendPacket(rtxStatus_t *const status);

    /**
     * @return true if the station registers and transmits on a cell.
     */
    bool trunkedTx() const;

    /**
     * The part of reception that transmits on a cell: the PTT, the time of
     * the uplink, the microphone and the messages to send.
     *
     * @param status: status of the RTX.
     */
    void trunked(rtxStatus_t *const status);

    /**
     * Give a message to the station on the cell, and tell the messaging
     * layer what became of the one given before.
     */
    void trunkedPacket();

    /**
     * Take a burst for the uplink of the cell.
     *
     * @param kind: kind of burst.
     * @param bits: its bits.
     * @param count: number of bits.
     * @param slot: slot of the uplink it goes in.
     * @param start: sample of the reception that slot starts at.
     */
    void onBurst(const TETRA::MobileTransmitter::Burst kind,
                 const uint8_t *bits, const size_t count,
                 const struct tetra_time &slot, const uint32_t start);

    static void burstHook(void *user, TETRA::MobileTransmitter::Burst kind,
                          const uint8_t *bits, size_t count,
                          const struct tetra_time &slot, uint32_t start);
    static bool speechHook(void *user, uint8_t *frames, size_t count);

    /**
     * Modulate a slot of the transmitter and send it to the radio.
     *
     * @param bits: the slot, one bit per byte.
     * @param active: false for a slot in which nothing is sent.
     */
    void onSlot(const uint8_t *bits, const bool active);

    static void slotHook(void *user, const uint8_t *bits, bool active);

    /**
     * Build the receiver for a configuration, when it changed.
     *
     * @param status: radio status.
     * @param newCfg: a configuration was applied.
     */
    void configure(rtxStatus_t *const status, const bool newCfg);

    /**
     * Write what is heard in the radio status.
     */
    void report(rtxStatus_t *const status);

    /**
     * Tune the receiver to the traffic channel followed, or back.
     */
    void tune(rtxStatus_t *const status);

    /**
     * Event handlers, called by the receiver while it processes samples.
     */
    void onEvent(const struct tetra_event *ev);
    void onCall(const struct tetra_call &call);
    void onTraffic(const struct tetra_traffic &traffic);
    void onSds(const struct tetra_sds &sds);
    bool onRetune(const struct tetra_retune &retune);

    /**
     * Forget the call and let its audio play out.
     */
    void endCall();

    /**
     * Close the speaker path.
     */
    void stopAudio();

    /**
     * Hand a received message to the messaging layer, if both are there.
     */
    void deliverMessage();

    /**
     * Hand back the packet descriptors, cancelled.
     */
    void cancelPackets();

    /**
     * @return true if the PTT asks for a transmission that may start.
     */
    bool pttAsksTx(const rtxStatus_t *const status);

    /**
     * Refuse the transmission the PTT asks for, with the reject tone.
     */
    void refuseTx();

    static void eventHook(void *user, const struct tetra_event *ev);
    static bool retuneHook(void *user, const struct tetra_retune *retune);

    static constexpr size_t BLOCK_SAMPLES = 1440; ///< 30 ms of baseband.
    static constexpr uint8_t TRAFFIC_HOLD = 12;   ///< Blocks a slot lasts.

    static OpMode_TETRA *active;            ///< Enabled instance, or null.

    std::unique_ptr<Context> ctx;           ///< Receive chain, while enabled.
    std::atomic<struct pktDesc *> rxPacket; ///< Descriptor to receive into.
    std::atomic<struct pktDesc *> txPacket; ///< Descriptor to transmit.
    struct pktDesc *reportPacket;           ///< Text whose report is awaited.
    rtxStatus_t *current;                   ///< Status of this update.
    Setup setup;                            ///< What the receiver is for.
    Call call;                              ///< Call being heard.
    Stats stats;                            ///< Diagnostic counters.
    uint32_t homeRx;                        ///< Channel RX frequency.
    uint32_t homeTx;                        ///< Channel TX frequency.
    uint32_t trafficRx;                     ///< Traffic channel followed.
    uint32_t trafficTx;                     ///< Its uplink.
    uint32_t cellTx;                        ///< Uplink of the cell, or 0.
    uint32_t rxSamples;                     ///< Samples received so far.
    uint32_t reportDeadline;                ///< Sample the report is due by.
    pathId rxAudioPath;                     ///< Speaker path, or -1.
    pathId txAudioPath;                     ///< Microphone path, or -1.
    uint8_t trafficAge;                     ///< Blocks since a traffic slot.
    uint8_t posSeq;                         ///< Positions received.
    bool startRx;                           ///< Reception has to start.
    bool startCall;                         ///< The call set-up is to send.
    bool pttHeld;                           ///< The PTT as the cell knows it.
    bool following;                         ///< On a traffic channel.
    bool receiving;                         ///< Speech is being received.
    bool txRefused;                         ///< The PTT held was refused.
    bool rejectTone;                        ///< The reject tone plays.
    bool haveMessage;                       ///< A message waits.
};

#endif /* OPMODE_TETRA_H */
