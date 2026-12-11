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
#include <array>
#include <atomic>
#include <cstring>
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
    static constexpr size_t CHANNELS = 4; ///< Logical channels counted.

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
        uint32_t delivered;    ///< Messages delivered: reported by a cell,
                               ///< or sent in direct mode and acknowledged.
        uint16_t callId;       ///< Call of the station on a cell; in direct
                               ///< mode, the requests for the channel sent.
        uint8_t station;       ///< A TETRA::Mobile::State on a cell, a
                               ///< TETRA::DirectStation::State in direct mode.
        uint8_t delivery;      ///< The Delivery of the same station.
        uint32_t dynamicGroup; ///< Group a cell assigned to us, or zero.
        uint32_t channelGood[CHANNELS]; ///< Good blocks of each logical
                                        ///< channel of a downlink, by
                                        ///< enum tetra_tmo_channel.
        uint32_t channelBad[CHANNELS];  ///< Bad blocks of the same.
        uint32_t pdus;                  ///< Layer 3 messages received.
        uint32_t callEvents;            ///< Call events received.
        uint8_t lastPduProto;           ///< Protocol of the last message.
        uint8_t lastPduType;            ///< Its type.
        uint8_t lastCall;               ///< The last call event, a
                                        ///< tetra_call_event plus one.
        bool speechRunning;             ///< The speech thread runs.
        bool speechPath;                ///< The path to the speaker is ours.
        bool speechFailed;              ///< The speech decoder did not start.
        bool attached;                  ///< The cell accepted our group.
        bool talking;                   ///< Speech is being sent.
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
     * Leave the call on a trunked cell, or refuse the one that rings. To
     * be called from the RTX thread.
     *
     * @return 0 on success, -ENOENT if there is no call, -ENOTSUP if the
     * mode does not transmit on a cell.
     */
    static int hangUp();

    /**
     * Set the priority of the calls made in direct mode, which the UI has
     * no setting for yet. To be called from the RTX thread.
     *
     * @param priority: 0 normal, 1 high, 2 pre-emptive, 3 emergency.
     * @return 0 on success, -EINVAL for another value or when the mode is
     * not enabled, -ENOTSUP if the mode does not transmit.
     */
    static int setPriority(const uint8_t priority);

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
     * The receive path of a TETRA signal: its symbols take the whole 25 kHz
     * channel and the pi/4-DQPSK calibration is made for the +/-7.5 kHz IF
     * filter. With the detector's narrow level the ADC clips at +/-4.75 kHz
     * of deviation, a third of the samples of a TETRA signal (measured on a
     * CS7000-PLUS, 2.32 Hz per ADC LSB); the wide one is 4.66 Hz per LSB.
     *
     * @return the receive path.
     */
    virtual struct rxPath rxPath() override;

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
        uint32_t frequency;            ///< Channel frequency.
        uint32_t issi;                 ///< Our identity.
        uint32_t dstId;                ///< Our group.
        uint32_t mni;                  ///< Our network.
        uint32_t scan[TETRA_SCAN_MAX]; ///< Groups heard besides ours.
        bool direct;                   ///< Direct mode.
        bool rxAll;                    ///< Play every call.
        bool privateCall; ///< dstId is a unit, not a group of ours.

        /**
         * @return true if the two are the same.
         */
        bool operator==(const Setup &other) const
        {
            return (frequency == other.frequency) && (issi == other.issi)
                && (dstId == other.dstId) && (mni == other.mni)
                && (memcmp(scan, other.scan, sizeof(scan)) == 0)
                && (direct == other.direct) && (rxAll == other.rxAll)
                && (privateCall == other.privateCall);
        }
    };

    /**
     * The call being heard.
     */
    struct Call {
        uint32_t src;    ///< Talker, 0 when nobody talks.
        uint32_t dst;    ///< Called party.
        bool valid;      ///< There is a call.
        bool group;      ///< It is a group call.
        bool encrypted;  ///< It is encrypted.
        bool emergency;  ///< It is an emergency call.
        bool unheralded; ///< Known by its traffic alone.
    };

    /**
     * Functions of the states of the FSM.
     */
    void offState(rtxStatus_t *const status);
    void rxState(rtxStatus_t *const status);

    /**
     * The part of reception that transmits in direct mode: the PTT, the
     * time of the channel, the microphone and the messages to send.
     *
     * @param status: status of the RTX.
     */
    void directMode(rtxStatus_t *const status);

    /**
     * Give a message to the station in direct mode, and tell the messaging
     * layer what became of the one given before.
     */
    void directPacket();

    /**
     * Open or close the microphone path and its encoder.
     *
     * @param wanted: true while speech is to be sent.
     */
    void microphone(const bool wanted);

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

    /**
     * Modulate a burst and send it at its time.
     *
     * @param kind: kind of burst, as the emulator's file tells it.
     * @param bits: its bits.
     * @param count: number of bits.
     * @param slot: slot it goes in.
     * @param start: sample of the reception that slot starts at.
     */
    void sendBurst(const uint8_t kind, const uint8_t *bits, const size_t count,
                   const struct tetra_time &slot, const uint32_t start);

    static void burstHook(void *user, TETRA::MobileTransmitter::Burst kind,
                          const uint8_t *bits, size_t count,
                          const struct tetra_time &slot, uint32_t start);
    static void directBurstHook(void *user, const uint8_t *bits,
                                const struct tetra_time &slot, uint32_t start);
    static bool speechHook(void *user, uint8_t *frames, size_t count);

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
     * Keep the main carriers of the cells around the one heard.
     *
     * @param network: the network broadcast of the cell.
     */
    void onNetwork(const struct tetra_network &network);

    /**
     * Leave a cell that is no longer heard for the next of its neighbours:
     * the cell left takes its place in the list, so that the search comes
     * back to it.
     *
     * @param status: rtx status.
     */
    void reselect(rtxStatus_t *const status);

    /**
     * Keep the position a unit sent, for the stations list.
     *
     * @param src: the unit.
     * @param latitude: latitude, microdegrees.
     * @param longitude: longitude, microdegrees.
     */
    void onPosition(const uint32_t src, const int32_t latitude,
                    const int32_t longitude);

    /**
     * Forget the call and let its audio play out.
     */
    void endCall();

    /**
     * End a call whose release was not heard and go back to the main
     * carrier from its traffic channel.
     *
     * @param status: the RTX status, retuned.
     */
    void leaveCall(rtxStatus_t *const status);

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

    /*
     * The receive path TETRA needs: the 25 kHz channel, and the frequency
     * of the largest phase step, 3pi/4 in a symbol of 1/18000 s (EN 300
     * 392-2, clause 5). A radio receives with what it has nearest to it.
     */
    static constexpr uint16_t IF_BANDWIDTH = 25000;
    static constexpr uint16_t DEVIATION = (18000 * 3) / 8;

    /*
     * The groups whose calls are ours: the one of the settings, those of
     * the scan list, and the one a cell assigned. A place not used holds
     * what no group can be.
     */
    static constexpr size_t GROUP_SCAN = 1;
    static constexpr size_t GROUP_DYNAMIC = GROUP_SCAN + TETRA_SCAN_MAX;
    static constexpr size_t GROUPS = GROUP_DYNAMIC + 1;
    static constexpr uint32_t NO_GROUP = 0xFFFFFFFF;
    static constexpr uint8_t TRAFFIC_HOLD = 12; ///< Blocks a slot lasts.

    /// Samples without the cell before one of its neighbours is tried: 5 s.
    static constexpr uint32_t RESELECT_SAMPLES = 240000;

    /// Samples a call stays without traffic, its release not heard: 10 s,
    /// longer than a network holds a call between its overs.
    static constexpr uint32_t CALL_IDLE_SAMPLES = 480000;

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
    uint32_t heardAt;                       ///< rxSamples with a cell heard.
    uint32_t callHeardAt;                   ///< rxSamples with the call heard.
    uint8_t neighbourCount;                 ///< Neighbour cells known.
    uint8_t nextNeighbour;                  ///< The one tried next.
    uint32_t reportDeadline;                ///< Sample the report is due by.
    pathId rxAudioPath;                     ///< Speaker path, or -1.
    pathId txAudioPath;                     ///< Microphone path, or -1.
    uint8_t trafficAge;                     ///< Blocks since a traffic slot.
    uint8_t posSeq;                         ///< Positions received.
    uint8_t txPriority;                     ///< Of calls in direct mode.
    bool startRx;                           ///< Reception has to start.
    bool wasBusy;                           ///< Direct mode channel in use.
    bool pttHeld;                           ///< The PTT as the station has it.
    bool following;                         ///< On a traffic channel.
    bool receiving;                         ///< Speech is being received.
    bool txRefused;                         ///< The PTT held was refused.
    bool rejectTone;                        ///< The reject tone plays.
    bool haveMessage;                       ///< A message waits.

    /// Calibration of the receive path, as the radio gave it.
    const struct dqpskCalibration *calibration;

    /// Main carriers of the cells around the one heard.
    std::array<uint32_t, TETRA_MAX_NEIGHBOURS> neighbours;
};

#endif /* OPMODE_TETRA_H */
